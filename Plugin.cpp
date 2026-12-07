#include "Plugin.h"
#include "Dsp.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/base/fstrdefs.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/main/pluginfactory.h"

#include <atomic>
#include <cstring>
#include <initializer_list>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace click {

const FUID processorId(0x2C771D4E, 0x8BD040DC, 0xA2E09F1F, 0x4A5A8B01);
const FUID controllerId(0x362FAFF2, 0xDE94494C, 0xB16403C5, 0xDA330A73);
constexpr std::array<const char*, 3> modeMessages { "ClickTamer.Off", "ClickTamer.2x", "ClickTamer.4x" };
constexpr char curveRateMessage[] = "ClickTamer.CurveSampleRate";
constexpr char clipMeterRequest[] = "ClickTamer.ClipMeterRequest";
constexpr char clipMeterResponse[] = "ClickTamer.ClipMeterResponse";

static bool readState(IBStream* state, Values& values)
{
    if (!state)
        return false;
    IBStreamer stream(state, kLittleEndian);
    int32 version = 0;
    if (!stream.readInt32(version) || version < 1 || version > 6)
        return false;
    values = defaults;
    const unsigned count = version == 1 ? oversampling : version == 2 ? eqMode
        : version < 5 ? emphasisOn : parameterCount;
    for (unsigned i = 0; i < count; ++i) {
        auto& value = values[i];
        if (!stream.readDouble(value) || !std::isfinite(value))
            return false;
        value = std::clamp(value, 0.0, 1.0);
    }
    values[oversampling] = static_cast<unsigned>(modeFor(values[oversampling])) * 0.5;
    if (version < 6) {
        for (const auto& ids : bands)
            values[ids.gain] = normalized(ids.gain, 36.0 * values[ids.gain] - 18.0);
    }
    if (version <= 2 || (version == 3 && values[eqMode] < 0.5))
        migrateQuickShelf(values);
    if (version < 5) {
        // Leave an enabled cut at its saved frequency, even at the old end stop.
        values[hpFreq] = values[hpOn] < 0.5 ? 0.0 : std::max(values[hpFreq], 1e-6);
        values[lpFreq] = values[lpOn] < 0.5 ? 1.0 : std::min(values[lpFreq], 1.0 - 1e-6);
    }
    for (const auto& ids : bands)
        values[ids.type] = static_cast<unsigned>(bandType(values[ids.type])) / 3.0;
    return true;
}

class Processor final : public AudioEffect {
public:
    Processor()
    {
        setControllerClass(controllerId);
        store(defaults);
    }
    static FUnknown* create(void*) { return static_cast<IAudioProcessor*>(new Processor); }

    tresult PLUGIN_API initialize(FUnknown* context) override
    {
        const auto status = AudioEffect::initialize(context);
        if (status != kResultOk)
            return status;
        addAudioInput(STR16("Input"), SpeakerArr::kStereo);
        addAudioOutput(STR16("Output"), SpeakerArr::kStereo);
        return kResultOk;
    }

    tresult PLUGIN_API setBusArrangements(SpeakerArrangement* ins, int32 nIn,
                                         SpeakerArrangement* outs, int32 nOut) override
    {
        if (nIn != 1 || nOut != 1 || ins[0] != outs[0] ||
            (ins[0] != SpeakerArr::kMono && ins[0] != SpeakerArr::kStereo))
            return kResultFalse;
        return AudioEffect::setBusArrangements(ins, nIn, outs, nOut);
    }

    tresult PLUGIN_API canProcessSampleSize(int32 size) override
    {
        return size == kSample32 || size == kSample64 ? kResultTrue : kResultFalse;
    }

    uint32 PLUGIN_API getLatencySamples() override
    {
        return latencyFor(modeFor(parameters[oversampling].load(std::memory_order_relaxed)));
    }

    uint32 PLUGIN_API getTailSamples() override
    {
        const auto values = snapshot();
        const bool bell = values[emphasisOn] >= 0.5 &&
            (bandType(values[aType]) == BandType::bell || bandType(values[bType]) == BandType::bell);
        const double seconds = bell ? 4.0
            : (cutEnabled(hpFreq, values[hpFreq]) || cutEnabled(lpFreq, values[lpFreq])) ? 0.3 : 0.05;
        return getLatencySamples() + static_cast<uint32>(processSetup.sampleRate * seconds);
    }

    tresult PLUGIN_API notify(IMessage* message) override
    {
        if (message && message->getMessageID()) {
            for (unsigned i = 0; i < modeMessages.size(); ++i) {
                if (std::strcmp(message->getMessageID(), modeMessages[i]) == 0) {
                    parameters[oversampling].store(i * 0.5, std::memory_order_relaxed);
                    return kResultOk;
                }
            }
            if (std::strcmp(message->getMessageID(), clipMeterRequest) == 0) {
                if (auto reply = owned(allocateMessage())) {
                    if (auto* attributes = reply->getAttributes()) {
                        reply->setMessageID(clipMeterResponse);
                        attributes->setFloat("Reduction", peakReduction.exchange(0.0f, std::memory_order_relaxed));
                        return sendMessage(reply);
                    }
                }
                return kResultFalse;
            }
        }
        return AudioEffect::notify(message);
    }

    tresult PLUGIN_API setupProcessing(ProcessSetup& setup) override
    {
        if (!std::isfinite(setup.sampleRate) || setup.sampleRate <= 0)
            return kInvalidArgument;
        const auto status = AudioEffect::setupProcessing(setup);
        if (status == kResultOk) {
            engine.prepare(setup.sampleRate);
            engine.reset(snapshot());
            if (auto message = owned(allocateMessage())) {
                message->setMessageID(curveRateMessage);
                if (auto* attributes = message->getAttributes()) {
                    attributes->setFloat("Rate", setup.sampleRate);
                    sendMessage(message);
                }
            }
        }
        return status;
    }

    tresult PLUGIN_API setProcessing(TBool processing) override
    {
        peakReduction.store(0.0f, std::memory_order_relaxed);
        if (processing)
            engine.reset(snapshot());
        return kResultOk;
    }

    tresult PLUGIN_API getState(IBStream* state) override
    {
        if (!state)
            return kInvalidArgument;
        IBStreamer stream(state, kLittleEndian);
        const auto values = snapshot();
        return stream.writeInt32(6) && stream.writeDoubleArray(values.data(), parameterCount)
            ? kResultOk : kResultFalse;
    }

    tresult PLUGIN_API setState(IBStream* state) override
    {
        Values values;
        if (!readState(state, values))
            return kResultFalse;
        store(values);
        return kResultOk;
    }

    tresult PLUGIN_API process(ProcessData& data) override
    {
        auto values = snapshot();
        Automation automation(data.inputParameterChanges);
        if (data.numSamples <= 0 || data.numInputs == 0 || data.numOutputs == 0) {
            automation.apply(data.numSamples, values, parameters);
            return kResultOk;
        }
        automation.apply(0, values, parameters);
        if (modeFor(values[oversampling]) != engine.oversamplingMode())
            engine.reset(values);
        if (data.symbolicSampleSize == kSample64)
            render(data, data.inputs[0].channelBuffers64, data.outputs[0].channelBuffers64, automation, values);
        else
            render(data, data.inputs[0].channelBuffers32, data.outputs[0].channelBuffers32, automation, values);
        return kResultOk;
    }

private:
    using AtomicValues = std::array<std::atomic<double>, parameterCount>;

    struct Point {
        IParamValueQueue* queue = nullptr;
        int32 index = 0, offset = 0;
        ParamValue value = 0.0;

        void next()
        {
            if (index >= queue->getPointCount() || queue->getPoint(index++, offset, value) != kResultOk)
                queue = nullptr;
        }
    };

    struct Automation {
        std::array<Point, parameterCount> points;
        bool pending = false;

        explicit Automation(IParameterChanges* changes)
        {
            if (!changes)
                return;
            for (int32 i = 0; i < changes->getParameterCount(); ++i) {
                auto* queue = changes->getParameterData(i);
                if (queue && queue->getParameterId() < parameterCount && queue->getPointCount() > 0) {
                    const auto id = queue->getParameterId();
                    if (id == emphasis || id == frequency || id == eqMode || id == hpOn || id == lpOn)
                        continue;
                    auto& point = points[id];
                    point.queue = queue;
                    if (id == oversampling)
                        point.index = queue->getPointCount() - 1;
                    point.next();
                    if (id == oversampling)
                        point.offset = 0;
                    pending |= point.queue != nullptr;
                }
            }
        }

        bool apply(int32 sample, Values& values, AtomicValues& shared)
        {
            if (!pending)
                return false;
            bool changed = false;
            pending = false;
            for (unsigned id = 0; id < parameterCount; ++id) {
                auto& point = points[id];
                while (point.queue && point.offset <= sample) {
                    if (std::isfinite(point.value)) {
                        values[id] = id == oversampling
                            ? static_cast<unsigned>(modeFor(point.value)) * 0.5
                            : std::clamp(point.value, 0.0, 1.0);
                        shared[id].store(values[id], std::memory_order_relaxed);
                        changed = true;
                    }
                    point.next();
                }
                pending |= point.queue != nullptr;
            }
            return changed;
        }
    };

    template<class Sample>
    void render(ProcessData& data, Sample** inputs, Sample** outputs, Automation& automation, Values& values)
    {
        const int channels = std::min({2, data.inputs[0].numChannels, data.outputs[0].numChannels});
        const uint64 inputSilence = data.inputs[0].silenceFlags;
        uint64 outputSilence = (uint64{1} << channels) - 1;
        auto target = engine.settingsFor(values);
        for (int i = 0; i < data.numSamples; ++i) {
            if (automation.apply(i, values, parameters))
                target = engine.settingsFor(values);
            engine.advance(target);
            for (int ch = 0; ch < channels; ++ch) {
                const uint64 flag = uint64{1} << ch;
                const double input = inputSilence & flag ? 0.0 : inputs[ch][i];
                const auto sample = static_cast<Sample>(engine.process(ch, input));
                outputs[ch][i] = sample;
                if (sample != Sample{})
                    outputSilence &= ~flag;
            }
        }
        // Publish one peak per block. The editor polls it over the UI-thread
        // connection; the audio callback never allocates or sends a message.
        const auto peak = static_cast<float>(engine.takePeakReduction());
        auto pendingPeak = peakReduction.load(std::memory_order_relaxed);
        while (peak > pendingPeak &&
               !peakReduction.compare_exchange_weak(pendingPeak, peak, std::memory_order_relaxed)) {}
        data.outputs[0].silenceFlags = outputSilence;
    }

    Values snapshot() const
    {
        Values values;
        for (unsigned i = 0; i < parameterCount; ++i)
            values[i] = parameters[i].load(std::memory_order_relaxed);
        return values;
    }

    void store(const Values& values)
    {
        for (unsigned i = 0; i < parameterCount; ++i)
            parameters[i].store(values[i], std::memory_order_relaxed);
    }

    Engine engine;
    AtomicValues parameters;
    std::atomic<float> peakReduction {0.0f};
};

class ControlParameter final : public RangeParameter {
public:
    ControlParameter(const TChar* title, ParamID id, const TChar* unit, double lo, double hi,
                     int32 flags = ParameterInfo::kCanAutomate)
        : RangeParameter(title, id, unit, lo, hi, plain(id, defaults[id]), 0,
                         flags)
    {
        info.defaultNormalizedValue = defaults[id];
        setNormalized(defaults[id]);
        const bool inHz = id == frequency || id == aFreq || id == bFreq || id == hpFreq || id == lpFreq;
        setPrecision(inHz ? 0 : (id == aQ || id == bQ ? 2 : 1));
    }

    ParamValue toPlain(ParamValue value) const override { return plain(info.id, value); }
    ParamValue toNormalized(ParamValue value) const override { return normalized(info.id, value); }

    void toString(ParamValue value, String128 string) const override
    {
        if ((info.id == hpFreq || info.id == lpFreq) && !cutEnabled(info.id, value))
            UString(string, 128).assign(STR16("Off"));
        else
            RangeParameter::toString(value, string);
    }

    bool fromString(const TChar* string, ParamValue& value) const override
    {
        if ((info.id == hpFreq || info.id == lpFreq) && tstrcmp(string, STR16("Off")) == 0) {
            value = defaults[info.id];
            return true;
        }
        return RangeParameter::fromString(string, value);
    }
};

tresult PLUGIN_API Controller::initialize(FUnknown* context)
{
    const auto status = EditController::initialize(context);
    if (status != kResultOk)
        return status;
    constexpr int32 legacyFlags = ParameterInfo::kIsHidden | ParameterInfo::kIsReadOnly;
    parameters.addParameter(new ControlParameter(STR16("Emphasis"), emphasis, STR16("dB"), 0, 18, legacyFlags));
    parameters.addParameter(new ControlParameter(STR16("Threshold"), threshold, STR16("dBFS"), -36, 0));
    parameters.addParameter(new ControlParameter(STR16("Shelf Frequency"), frequency, STR16("Hz"), 1000, 12000, legacyFlags));
    parameters.addParameter(new ControlParameter(STR16("Output"), output, STR16("dB"), -12, 12));
    parameters.addParameter(STR16("Bypass"), nullptr, 1, 0.0,
                            ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass, bypass);
    auto* modes = new StringListParameter(STR16("Oversampling"), oversampling, nullptr, ParameterInfo::kIsList);
    modes->appendString(STR16("Off"));
    modes->appendString(STR16("2x"));
    modes->appendString(STR16("4x"));
    modes->getInfo().defaultNormalizedValue = defaults[oversampling];
    modes->setNormalized(defaults[oversampling]);
    parameters.addParameter(modes);
    auto* shapes = new StringListParameter(STR16("Clip Mode"), shape, nullptr,
                                           ParameterInfo::kCanAutomate | ParameterInfo::kIsList);
    shapes->appendString(STR16("Soft"));
    shapes->appendString(STR16("Hard"));
    parameters.addParameter(shapes);
    const auto addChoice = [this](const TChar* name, Parameter id, std::initializer_list<const TChar*> items) {
        auto* list = new StringListParameter(name, id, nullptr, ParameterInfo::kCanAutomate | ParameterInfo::kIsList);
        for (const auto* item : items)
            list->appendString(item);
        list->getInfo().defaultNormalizedValue = defaults[id];
        list->setNormalized(defaults[id]);
        parameters.addParameter(list);
    };
    parameters.addParameter(STR16("Legacy Mode"), nullptr, 1, defaults[eqMode], legacyFlags, eqMode);
    addChoice(STR16("Band A Type"), aType, {STR16("Off"), STR16("Low Shelf"), STR16("Bell"), STR16("High Shelf")});
    addChoice(STR16("Band B Type"), bType, {STR16("Off"), STR16("Low Shelf"), STR16("Bell"), STR16("High Shelf")});
    parameters.addParameter(new ControlParameter(STR16("Band A Gain"), aGain, STR16("dB"), -bandGainLimitDb, bandGainLimitDb));
    parameters.addParameter(new ControlParameter(STR16("Band B Gain"), bGain, STR16("dB"), -bandGainLimitDb, bandGainLimitDb));
    parameters.addParameter(new ControlParameter(STR16("Band A Frequency"), aFreq, STR16("Hz"), 20, 20000));
    parameters.addParameter(new ControlParameter(STR16("Band B Frequency"), bFreq, STR16("Hz"), 20, 20000));
    parameters.addParameter(new ControlParameter(STR16("Band A Q"), aQ, nullptr, 0.25, 8));
    parameters.addParameter(new ControlParameter(STR16("Band B Q"), bQ, nullptr, 0.25, 8));
    parameters.addParameter(STR16("Legacy High-Pass Switch"), nullptr, 1, defaults[hpOn], legacyFlags, hpOn);
    parameters.addParameter(STR16("Legacy Low-Pass Switch"), nullptr, 1, defaults[lpOn], legacyFlags, lpOn);
    parameters.addParameter(new ControlParameter(STR16("Input High-Pass Frequency"), hpFreq, STR16("Hz"), 20, 2000));
    parameters.addParameter(new ControlParameter(STR16("Output Low-Pass Frequency"), lpFreq, STR16("Hz"), 1000, 20000));
    addChoice(STR16("Emphasis EQ"), emphasisOn, {STR16("Off"), STR16("On")});
    return kResultOk;
}

tresult PLUGIN_API Controller::notify(IMessage* message)
{
    if (message && message->getMessageID() && std::strcmp(message->getMessageID(), clipMeterResponse) == 0) {
        double peak = 0.0;
        if (auto* attributes = message->getAttributes()) {
            if (attributes->getFloat("Reduction", peak) == kResultOk && std::isfinite(peak)) {
                clipReduction.store(static_cast<float>(std::clamp(peak, 0.0, 1.0)), std::memory_order_relaxed);
                return kResultOk;
            }
        }
        return kResultFalse;
    }
    if (message && message->getMessageID() && std::strcmp(message->getMessageID(), curveRateMessage) == 0) {
        double rate = 0.0;
        if (auto* attributes = message->getAttributes()) {
            if (attributes->getFloat("Rate", rate) == kResultOk && std::isfinite(rate) && rate > 0.0)
                sampleRate.store(rate, std::memory_order_relaxed);
        }
        return kResultOk;
    }
    return EditController::notify(message);
}

double Controller::pollClipReduction()
{
    sendMessageID(clipMeterRequest);
    return clipReduction.exchange(0.0f, std::memory_order_relaxed);
}

tresult PLUGIN_API Controller::setComponentState(IBStream* state)
{
    Values values;
    if (!readState(state, values))
        return kResultFalse;
    const bool latencyChanged = getParamNormalized(oversampling) != values[oversampling];
    for (unsigned i = 0; i < parameterCount; ++i)
        EditController::setParamNormalized(i, values[i]);
    if (latencyChanged && componentHandler)
        componentHandler->restartComponent(kLatencyChanged);
    return kResultOk;
}

tresult PLUGIN_API Controller::setParamNormalized(ParamID id, ParamValue value)
{
    if (id != oversampling)
        return EditController::setParamNormalized(id, value);
    if (!std::isfinite(value))
        return kInvalidArgument;
    const auto index = static_cast<unsigned>(modeFor(value));
    const double stepped = index * 0.5;
    const bool changed = getParamNormalized(id) != stepped;
    const auto result = EditController::setParamNormalized(id, stepped);
    if (result == kResultOk && changed) {
        // Update the processor before the host synchronously queries its new latency.
        sendMessageID(modeMessages[index]);
        if (componentHandler)
            componentHandler->restartComponent(kLatencyChanged);
    }
    return result;
}

} // namespace click

BEGIN_FACTORY_DEF("Click Tamer", "", "")
DEF_CLASS2(INLINE_UID_FROM_FUID(click::processorId), PClassInfo::kManyInstances, kVstAudioEffectClass,
           "Click Tamer", Vst::kDistributable, "Fx|Distortion", "0.3.7", kVstVersionString,
           click::Processor::create)
DEF_CLASS2(INLINE_UID_FROM_FUID(click::controllerId), PClassInfo::kManyInstances, kVstComponentControllerClass,
           "Click Tamer Controller", 0, "", "0.3.7", kVstVersionString, click::Controller::create)
END_FACTORY
