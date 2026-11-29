#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace click {

enum Parameter : unsigned { emphasis, threshold, frequency, output, bypass, oversampling, shape, parameterCount };
constexpr double pi = 3.14159265358979323846;
constexpr std::array<double, parameterCount> defaults { 6.0 / 18.0, 27.0 / 36.0,
    0.5041489057958163, 0.5, 0.0, 1.0, 0.0 };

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
    Shelf shelf;
    double limit = 1.0, trim = 1.0, dry = 0.0, hard = 0.0;
};

struct ClipFilter {
    double preState = 0.0, postState = 0.0;

    double correction(double sample, const Settings& settings, double invB0)
    {
        const Shelf& shelf = settings.shelf;
        const double pre = shelf.b0 * sample + preState;
        preState = shelf.b1 * sample - shelf.a1 * pre;
        const double soft = softClip(pre, settings.limit);
        const double clipped = soft + settings.hard * (hardClip(pre, settings.limit) - soft);
        const double delta = clipped - pre;
        // H^-1(clip(Hx)) = x + H^-1(clip(Hx) - Hx).
        const double post = invB0 * delta + postState;
        postState = (shelf.a1 * invB0) * delta - (shelf.b1 * invB0) * post;
        return post;
    }

    void clearSmallStates()
    {
        if (std::abs(preState) < 1e-25)
            preState = 0.0;
        if (std::abs(postState) < 1e-25)
            postState = 0.0;
    }
};

inline double mix(double dry, double correction, const Settings& settings)
{
    const double wet = (dry + correction) * settings.trim;
    return dry + (1.0 - settings.dry) * (wet - dry);
}

template<int ratio, int latency>
struct OversampledChannel {
    static constexpr int taps = latency * ratio + 1;
    std::array<double, (taps + ratio - 1) / ratio> input {};
    std::array<double, taps * 2> residual {};
    std::array<double, latency> delay {};
    int residualHead = 0, delayHead = 0;
    ClipFilter clip;

    double process(double sample, const Settings& settings, const std::array<double, taps>& fir)
    {
        const double invB0 = 1.0 / settings.shelf.b0;
        const double delayed = delay[delayHead];
        delay[delayHead] = sample;
        delayHead = (delayHead + 1) % latency;
        std::copy_backward(input.begin(), input.end() - 1, input.end());
        input[0] = sample;

        double correction = 0.0;
        for (int phase = 0; phase < ratio; ++phase) {
            double upsampled = 0.0;
            for (int tap = phase; tap < taps; tap += ratio)
                upsampled += input[tap / ratio] * fir[tap];
            upsampled *= ratio;

            const double post = clip.correction(upsampled, settings, invB0);

            residualHead = (residualHead + taps - 1) % taps;
            residual[residualHead] = residual[residualHead + taps] = post;
            if (phase == 0) {
                for (int tap = 0; tap < taps; ++tap)
                    correction += residual[residualHead + tap] * fir[tap];
            }
        }

        clip.clearSmallStates();
        return mix(delayed, correction, settings);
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

    void reset(const std::array<double, parameterCount>& values)
    {
        mode = modeFor(values[oversampling]);
        switch (mode) {
            case Oversampling::off: native = {}; break;
            case Oversampling::x2:  channels2 = {}; break;
            case Oversampling::x4:  channels4 = {}; break;
        }
        current = settingsFor(values);
    }

    Oversampling oversamplingMode() const { return mode; }

    Settings settingsFor(const std::array<double, parameterCount>& values) const
    {
        const double hz = std::min(plain(frequency, values[frequency]), 0.45 * rate);
        const int factor = 1 << static_cast<unsigned>(mode);
        return { makeShelf(rate * factor, hz, plain(emphasis, values[emphasis])),
            gain(plain(threshold, values[threshold])), gain(plain(output, values[output])),
            plain(bypass, values[bypass]), plain(shape, values[shape]) };
    }

    void advance(const Settings& target)
    {
        approach(current.shelf.b0, target.shelf.b0);
        approach(current.shelf.b1, target.shelf.b1);
        approach(current.shelf.a1, target.shelf.a1);
        approach(current.limit, target.limit);
        approach(current.trim, target.trim);
        approach(current.dry, target.dry);
        approach(current.hard, target.hard);
    }

    double process(int channel, double input)
    {
        switch (mode) {
            case Oversampling::x2: return channels2[channel].process(input, current, fir2);
            case Oversampling::x4: return channels4[channel].process(input, current, fir4);
            default:
                const double correction = native[channel].correction(input, current, 1.0 / current.shelf.b0);
                native[channel].clearSmallStates();
                return mix(input, correction, current);
        }
    }

private:
    void approach(double& value, double target)
    {
        const double difference = target - value;
        value = std::abs(difference) < 1e-8 ? target : value + smoothing * difference;
    }
    double rate = 48000.0, smoothing = 0.0;
    Settings current;
    Oversampling mode = Oversampling::x4;
    using Channel2 = OversampledChannel<2, 20>;
    using Channel4 = OversampledChannel<4, 40>;
    std::array<ClipFilter, 2> native;
    std::array<Channel2, 2> channels2;
    std::array<Channel4, 2> channels4;
    std::array<double, Channel2::taps> fir2 {};
    std::array<double, Channel4::taps> fir4 {};
};

} // namespace click
