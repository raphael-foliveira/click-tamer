#include "Plugin.h"
#include "Dsp.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstmessage.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/main/pluginfactory.h"

#include <atomic>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace click {

const FUID processorId(0x2C771D4E, 0x8BD040DC, 0xA2E09F1F, 0x4A5A8B01);
const FUID controllerId(0x362FAFF2, 0xDE94494C, 0xB16403C5, 0xDA330A73);
using Values = std::array<double, parameterCount>;
constexpr std::array<const char*, 3> modeMessages { "ClickTamer.Off", "ClickTamer.2x", "ClickTamer.4x" };

static bool readState(IBStream* state, Values& values)
{
    if (!state)
        return false;
    IBStreamer stream(state, kLittleEndian);
    int32 version = 0;
    if (!stream.readInt32(version) || (version != 1 && version != 2))
        return false;
    values = defaults;
    const unsigned count = version == 1 ? oversampling : parameterCount;
    for (unsigned i = 0; i < count; ++i) {
        auto& value = values[i];
        if (!stream.readDouble(value) || !std::isfinite(value))
            return false;
        value = std::clamp(value, 0.0, 1.0);
    }
    values[oversampling] = static_cast<unsigned>(modeFor(values[oversampling])) * 0.5;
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
        return getLatencySamples() + static_cast<uint32>(processSetup.sampleRate * 0.05);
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
        }
        return status;
    }

    tresult PLUGIN_API setProcessing(TBool processing) override
    {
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
        return stream.writeInt32(2) && stream.writeDoubleArray(values.data(), parameterCount)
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
};

class ControlParameter final : public RangeParameter {
public:
    ControlParameter(const TChar* title, ParamID id, const TChar* unit, double lo, double hi)
        : RangeParameter(title, id, unit, lo, hi, plain(id, defaults[id]), 0,
                         ParameterInfo::kCanAutomate)
    {
        info.defaultNormalizedValue = defaults[id];
        setNormalized(defaults[id]);
        setPrecision(id == frequency ? 0 : 1);
    }

    ParamValue toPlain(ParamValue value) const override { return plain(info.id, value); }
    ParamValue toNormalized(ParamValue value) const override { return normalized(info.id, value); }
};

tresult PLUGIN_API Controller::initialize(FUnknown* context)
{
    const auto status = EditController::initialize(context);
    if (status != kResultOk)
        return status;
    parameters.addParameter(new ControlParameter(STR16("Emphasis"), emphasis, STR16("dB"), 0, 18));
    parameters.addParameter(new ControlParameter(STR16("Threshold"), threshold, STR16("dBFS"), -36, 0));
    parameters.addParameter(new ControlParameter(STR16("Shelf Frequency"), frequency, STR16("Hz"), 1000, 12000));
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
    return kResultOk;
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
           "Click Tamer", Vst::kDistributable, "Fx|Distortion", "0.2.0", kVstVersionString,
           click::Processor::create)
DEF_CLASS2(INLINE_UID_FROM_FUID(click::controllerId), PClassInfo::kManyInstances, kVstComponentControllerClass,
           "Click Tamer Controller", 0, "", "0.2.0", kVstVersionString, click::Controller::create)
END_FACTORY
