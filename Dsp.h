#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace click {

enum Parameter : unsigned {
    emphasis, threshold, frequency, output, bypass, oversampling, shape,
    eqMode, aType, aGain, aFreq, aQ, bType, bGain, bFreq, bQ,
    hpOn, hpFreq, lpOn, lpFreq, emphasisOn, parameterCount
};
constexpr double pi = 3.14159265358979323846;
constexpr double bandGainLimitDb = 24.0;
inline double fromLog(double n, double lo, double hi) { return lo * std::pow(hi / lo, n); }
inline double toLog(double x, double lo, double hi) { return std::log(std::max(lo, x) / lo) / std::log(hi / lo); }
inline const std::array<double, parameterCount> defaults {
    6.0 / 18.0, 27.0 / 36.0, 0.5041489057958163, 0.5, 0.0, 1.0, 0.0,
    1.0, 1.0 / 3.0, 0.5, toLog(250, 20, 20000), toLog(1, 0.25, 8),
    1.0, 0.5, toLog(3500, 20, 20000), toLog(1, 0.25, 8),
    0.0, 0.0, 0.0, 1.0, 1.0
};

inline bool cutEnabled(unsigned id, double value)
{
    return id == hpFreq ? value > 0.0 : value < 1.0;
}

enum class Oversampling : unsigned { off, x2, x4 };

inline Oversampling modeFor(double value)
{
    return static_cast<Oversampling>(std::lround(2.0 * std::clamp(value, 0.0, 1.0)));
}

inline unsigned latencyFor(Oversampling mode)
{
    switch (mode) {
        case Oversampling::off: return 0;
        case Oversampling::x2:  return 20;
        case Oversampling::x4:  return 40;
    }
    return 0;
}

inline double plain(unsigned id, double normalized)
{
    switch (id) {
        case emphasis:  return normalized * 18.0;
        case threshold: return normalized * 36.0 - 36.0;
        case frequency: return 1000.0 * std::pow(12.0, normalized);
        case output:    return normalized * 24.0 - 12.0;
        case aGain: case bGain: return (2.0 * normalized - 1.0) * bandGainLimitDb;
        case aFreq: case bFreq: return fromLog(normalized, 20, 20000);
        case aQ: case bQ:       return fromLog(normalized, 0.25, 8);
        case hpFreq:            return fromLog(normalized, 20, 2000);
        case lpFreq:            return fromLog(normalized, 1000, 20000);
        default:        return normalized >= 0.5 ? 1.0 : 0.0;
    }
}

inline double normalized(unsigned id, double value)
{
    switch (id) {
        case emphasis:  return value / 18.0;
        case threshold: return (value + 36.0) / 36.0;
        case frequency: return std::log(std::max(1000.0, value) / 1000.0) / std::log(12.0);
        case output:    return (value + 12.0) / 24.0;
        case aGain: case bGain: return (value / bandGainLimitDb + 1.0) * 0.5;
        case aFreq: case bFreq: return toLog(value, 20, 20000);
        case aQ: case bQ:       return toLog(value, 0.25, 8);
        case hpFreq:            return toLog(value, 20, 2000);
        case lpFreq:            return toLog(value, 1000, 20000);
        default:        return value >= 0.5 ? 1.0 : 0.0;
    }
}

struct Shelf {
    double b0 = 1.0, b1 = 0.0, a1 = 0.0;
};

inline double gain(double db) { return std::pow(10.0, db / 20.0); }

inline Shelf makeShelf(double rate, double hz, double boost)
{
    const double g = gain(boost);
    const double k = std::sqrt(g) * std::tan(pi * hz / rate);
    return { (g + k) / (1.0 + k), (k - g) / (1.0 + k), (k - 1.0) / (1.0 + k) };
}

enum class BandType : unsigned { off, lowShelf, bell, highShelf };

struct BandParameters { Parameter type, gain, frequency, q; };
constexpr std::array<BandParameters, 2> bands {{{aType, aGain, aFreq, aQ}, {bType, bGain, bFreq, bQ}}};
inline BandType bandType(double value) { return static_cast<BandType>(std::lround(3.0 * value)); }

struct Biquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;

    Biquad inverse() const
    {
        const double scale = 1.0 / b0;
        return {scale, a1 * scale, a2 * scale, b1 * scale, b2 * scale};
    }
};

inline Biquad shelfSection(double rate, double hz, double db, bool low)
{
    const Shelf shelf = makeShelf(rate, hz, low ? -db : db);
    const double scale = low ? gain(db) : 1.0;
    return {shelf.b0 * scale, shelf.b1 * scale, 0.0, shelf.a1, 0.0};
}

inline Biquad bellSection(double rate, double hz, double db, double q)
{
    // Robert Bristow-Johnson's Audio EQ Cookbook peaking section.
    const double omega = 2.0 * pi * hz / rate;
    const double A = std::sqrt(gain(db));
    const double alpha = std::sin(omega) / (2.0 * q);
    const double scale = 1.0 / (1.0 + alpha / A);
    const double mid = -2.0 * std::cos(omega) * scale;
    return {(1.0 + alpha * A) * scale, mid, (1.0 - alpha * A) * scale,
            mid, (1.0 - alpha / A) * scale};
}

inline double responseDb(const Biquad& section, double rate, double hz)
{
    const double u = 2.0 * pi * hz / rate;
    const double c1 = std::cos(u), c2 = std::cos(2.0 * u);
    const double s1 = std::sin(u), s2 = std::sin(2.0 * u);
    const double num = std::hypot(section.b0 + section.b1 * c1 + section.b2 * c2,
                                 section.b1 * s1 + section.b2 * s2);
    const double den = std::hypot(1.0 + section.a1 * c1 + section.a2 * c2,
                                 section.a1 * s1 + section.a2 * s2);
    return 20.0 * std::log10(std::max(num / den, 1e-12));
}

using Values = std::array<double, parameterCount>;

inline void migrateQuickShelf(Values& values)
{
    values[eqMode] = defaults[eqMode];
    values[aType] = defaults[aType];
    values[aGain] = defaults[aGain];
    values[aFreq] = defaults[aFreq];
    values[aQ] = defaults[aQ];
    values[bType] = defaults[bType];
    values[bGain] = normalized(bGain, plain(emphasis, values[emphasis]));
    values[bFreq] = normalized(bFreq, plain(frequency, values[frequency]));
    values[bQ] = defaults[bQ];
}

struct EmphasisFilters {
    std::array<Biquad, 2> sections;
    double rate;
};

inline EmphasisFilters emphasisFilters(double rate, Oversampling mode, const Values& values)
{
    const double internalRate = rate * (1 << static_cast<unsigned>(mode));
    const double maxHz = 0.45 * rate;
    EmphasisFilters filters {{}, internalRate};
    if (values[emphasisOn] < 0.5)
        return filters;
    for (unsigned i = 0; i < bands.size(); ++i) {
        const auto ids = bands[i];
        const auto type = bandType(values[ids.type]);
        const double hz = std::min(plain(ids.frequency, values[ids.frequency]), maxHz);
        const double db = plain(ids.gain, values[ids.gain]);
        if (type == BandType::bell)
            filters.sections[i] = bellSection(internalRate, hz, db, plain(ids.q, values[ids.q]));
        else if (type != BandType::off)
            filters.sections[i] = shelfSection(internalRate, hz, db, type == BandType::lowShelf);
    }
    return filters;
}

inline Biquad cutSection(double rate, double hz, bool highPass)
{
    // Two-pole Butterworth, with a -3 dB corner.
    const double k = std::tan(pi * std::min(hz, 0.45 * rate) / rate);
    const double scale = 1.0 / (1.0 + std::sqrt(2.0) * k + k * k);
    const double b0 = highPass ? scale : k * k * scale;
    return {b0, (highPass ? -2.0 : 2.0) * b0, b0, 2.0 * (k * k - 1.0) * scale,
            (1.0 - std::sqrt(2.0) * k + k * k) * scale};
}

inline std::array<Biquad, 2> cutFilters(double rate, const Values& values)
{
    return {cutSection(rate, plain(hpFreq, values[hpFreq]), true),
            cutSection(rate, plain(lpFreq, values[lpFreq]), false)};
}

struct FilterState {
    double s1 = 0.0, s2 = 0.0;

    double process(double sample, const Biquad& coeffs)
    {
        const double value = coeffs.b0 * sample + s1;
        s1 = coeffs.b1 * sample - coeffs.a1 * value + s2;
        s2 = coeffs.b2 * sample - coeffs.a2 * value;
        return value;
    }

    void clearSmall()
    {
        if (std::abs(s1) < 1e-25) s1 = 0.0;
        if (std::abs(s2) < 1e-25) s2 = 0.0;
    }
};

inline double softClip(double sample, double limit)
{
    const double magnitude = std::abs(sample);
    const double kneeStart = 0.75 * limit;
    if (magnitude <= kneeStart)
        return sample;
    const double excess = std::min(magnitude - kneeStart, 0.5 * limit);
    return std::copysign(kneeStart + excess * (1.0 - excess / limit), sample);
}

inline double hardClip(double sample, double limit)
{
    return std::clamp(sample, -limit, limit);
}

struct Settings {
    std::array<Biquad, 2> pre, inverse, cuts;
    double limit = 1.0, trim = 1.0, dry = 0.0, hard = 0.0;
    double highPass = 0.0, lowPass = 0.0;
};

struct ClipFilter {
    std::array<FilterState, 2> preState, postState;

    double correction(double sample, const Settings& settings, double& peakReduction)
    {
        const double first = preState[0].process(sample, settings.pre[0]);
        const double pre = preState[1].process(first, settings.pre[1]);
        const double soft = softClip(pre, settings.limit);
        const double clipped = soft + settings.hard * (hardClip(pre, settings.limit) - soft);
        const double delta = clipped - pre;
        // Measure only what the clipper removes, at its internal sample rate.
        if (delta != 0.0 && settings.dry < 1.0 && std::abs(pre) > 0.0)
            peakReduction = std::max(peakReduction, (1.0 - settings.dry) * std::abs(delta / pre));
        // H^-1(clip(Hx)) = x + H^-1(clip(Hx) - Hx).
        const double post = postState[1].process(delta, settings.inverse[1]);
        return postState[0].process(post, settings.inverse[0]);
    }

    void clearSmallStates()
    {
        for (auto& filter : preState) filter.clearSmall();
        for (auto& filter : postState) filter.clearSmall();
    }
};

inline double applyCut(FilterState& state, double sample, const Biquad& filter, double amount)
{
    const double filtered = state.process(sample, filter);
    state.clearSmall();
    return sample + amount * (filtered - sample);
}

struct OutputStage {
    FilterState lowPass;

    double process(double dry, double wet, const Settings& settings)
    {
        const double output = applyCut(lowPass, wet, settings.cuts[1], settings.lowPass) * settings.trim;
        return dry + (1.0 - settings.dry) * (output - dry);
    }
};

struct NativeChannel {
    FilterState highPass;
    ClipFilter clip;
    OutputStage outputStage;

    double process(double sample, const Settings& settings, double& peakReduction)
    {
        const double filtered = applyCut(highPass, sample, settings.cuts[0], settings.highPass);
        const double correction = clip.correction(filtered, settings, peakReduction);
        clip.clearSmallStates();
        return outputStage.process(sample, filtered + correction, settings);
    }
};

inline void updateInverse(Settings& settings)
{
    for (unsigned i = 0; i < bands.size(); ++i)
        settings.inverse[i] = settings.pre[i].inverse();
}

template<int ratio, int latency>
struct OversampledChannel {
    static constexpr int taps = latency * ratio + 1;
    std::array<double, (taps + ratio - 1) / ratio> input {};
    std::array<double, taps * 2> residual {};
    struct DelayedSample { double dry, filtered; };
    std::array<DelayedSample, latency> delay {};
    int residualHead = 0, delayHead = 0;
    FilterState highPass;
    ClipFilter clip;
    OutputStage outputStage;

    double process(double sample, const Settings& settings, const std::array<double, taps>& fir,
                   double& peakReduction)
    {
        const double filtered = applyCut(highPass, sample, settings.cuts[0], settings.highPass);
        const auto delayed = delay[delayHead];
        delay[delayHead] = {sample, filtered};
        delayHead = (delayHead + 1) % latency;
        std::copy_backward(input.begin(), input.end() - 1, input.end());
        input[0] = filtered;

        double correction = 0.0;
        for (int phase = 0; phase < ratio; ++phase) {
            double upsampled = 0.0;
            for (int tap = phase; tap < taps; tap += ratio)
                upsampled += input[tap / ratio] * fir[tap];
            upsampled *= ratio;

            const double post = clip.correction(upsampled, settings, peakReduction);

            residualHead = (residualHead + taps - 1) % taps;
            residual[residualHead] = residual[residualHead + taps] = post;
            if (phase == 0) {
                for (int tap = 0; tap < taps; ++tap)
                    correction += residual[residualHead + tap] * fir[tap];
            }
        }

        clip.clearSmallStates();
        return outputStage.process(delayed.dry, delayed.filtered + correction, settings);
    }
};

template<int ratio, size_t taps>
void designFir(std::array<double, taps>& fir)
{
    constexpr double cutoff = 0.45 / ratio;
    const int last = static_cast<int>(taps) - 1;
    double sum = 0.0;
    for (int i = 0; i <= last; ++i) {
        const int x = i - last / 2;
        const double sinc = x == 0 ? 2.0 * cutoff : std::sin(2.0 * pi * cutoff * x) / (pi * x);
        const double angle = 2.0 * pi * i / last;
        const double window = 0.42 - 0.5 * std::cos(angle) + 0.08 * std::cos(2.0 * angle);
        fir[i] = sinc * window;
        sum += fir[i];
    }
    for (auto& value : fir)
        value /= sum;
}

class Engine {
public:
    void prepare(double newRate)
    {
        rate = newRate;
        smoothing = 1.0 - std::exp(-1.0 / (0.006 * rate));
        designFir<2>(fir2);
        designFir<4>(fir4);
    }

    void reset(const Values& values)
    {
        mode = modeFor(values[oversampling]);
        switch (mode) {
            case Oversampling::off: native = {}; break;
            case Oversampling::x2:  channels2 = {}; break;
            case Oversampling::x4:  channels4 = {}; break;
        }
        current = settingsFor(values);
        peakReduction = 0.0;
    }

    Oversampling oversamplingMode() const { return mode; }

    Settings settingsFor(const Values& values) const
    {
        Settings settings;
        settings.pre = emphasisFilters(rate, mode, values).sections;
        updateInverse(settings);
        settings.cuts = cutFilters(rate, values);
        settings.limit = gain(plain(threshold, values[threshold]));
        settings.trim = gain(plain(output, values[output]));
        settings.dry = plain(bypass, values[bypass]);
        settings.hard = plain(shape, values[shape]);
        settings.highPass = cutEnabled(hpFreq, values[hpFreq]);
        settings.lowPass = cutEnabled(lpFreq, values[lpFreq]);
        return settings;
    }

    void advance(const Settings& target)
    {
        for (unsigned i = 0; i < bands.size(); ++i) {
            approach(current.pre[i], target.pre[i]);
            approach(current.cuts[i], target.cuts[i]);
        }
        updateInverse(current);
        approach(current.limit, target.limit);
        approach(current.trim, target.trim);
        approach(current.dry, target.dry);
        approach(current.hard, target.hard);
        approach(current.highPass, target.highPass);
        approach(current.lowPass, target.lowPass);
    }

    double process(int channel, double input)
    {
        switch (mode) {
            case Oversampling::x2: return channels2[channel].process(input, current, fir2, peakReduction);
            case Oversampling::x4: return channels4[channel].process(input, current, fir4, peakReduction);
            default: return native[channel].process(input, current, peakReduction);
        }
    }

    double takePeakReduction()
    {
        const double peak = peakReduction;
        peakReduction = 0.0;
        return peak;
    }

private:
    void approach(double& value, double target)
    {
        const double difference = target - value;
        value = std::abs(difference) < 1e-8 ? target : value + smoothing * difference;
    }
    void approach(Biquad& value, const Biquad& target)
    {
        const Biquad difference {target.b0 - value.b0, target.b1 - value.b1, target.b2 - value.b2,
                                 target.a1 - value.a1, target.a2 - value.a2};
        // Move the section as a whole. Snapping one pole or zero coefficient
        // early can destabilize a very low-frequency filter near DC.
        if (std::max({std::abs(difference.b0), std::abs(difference.b1), std::abs(difference.b2),
                      std::abs(difference.a1), std::abs(difference.a2)}) < 1e-10) {
            value = target;
            return;
        }
        value.b0 += smoothing * difference.b0;
        value.b1 += smoothing * difference.b1;
        value.b2 += smoothing * difference.b2;
        value.a1 += smoothing * difference.a1;
        value.a2 += smoothing * difference.a2;
    }
    double rate = 48000.0, smoothing = 0.0, peakReduction = 0.0;
    Settings current;
    Oversampling mode = Oversampling::x4;
    using Channel2 = OversampledChannel<2, 20>;
    using Channel4 = OversampledChannel<4, 40>;
    std::array<NativeChannel, 2> native;
    std::array<Channel2, 2> channels2;
    std::array<Channel4, 2> channels4;
    std::array<double, Channel2::taps> fir2 {};
    std::array<double, Channel4::taps> fir4 {};
};

} // namespace click
