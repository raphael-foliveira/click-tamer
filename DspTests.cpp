#include "Dsp.h"
#include <cstdlib>
#include <iostream>

using namespace click;

static void require(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

static double fundamental(double hz, double amplitude, double boost)
{
    constexpr double rate = 48000;
    constexpr int count = 4800;
    auto settings = defaults;
    settings[emphasis] = normalized(emphasis, boost);
    settings[frequency] = normalized(frequency, 3500);
    settings[threshold] = normalized(threshold, -8);
    Engine engine;
    engine.prepare(rate);
    engine.reset(settings);
    double sine = 0, cosine = 0;
    for (int i = 0; i < count + 2400; ++i) {
        const double angle = 2 * pi * hz * i / rate;
        const double out = engine.process(0, amplitude * std::sin(angle));
        if (i >= 2400) {
            sine += out * std::sin(angle);
            cosine += out * std::cos(angle);
        }
    }
    return 2 * std::hypot(sine, cosine) / count;
}

int main()
{
    require(softClip(0.75, 1.0) == 0.75, "The linear region ends at the start of the knee");
    require(softClip(1.25, 1.0) == 1.0 && softClip(-10.0, 1.0) == -1.0, "Both clip polarities saturate");
    require(std::abs(softClip(1.0, 1.0) - 0.9375) < 1e-14, "The midpoint lies on the soft knee");
    require(hardClip(0.99, 1.0) == 0.99 && hardClip(-2.0, 1.0) == -1.0, "Hard clip has a sharp ceiling");

    auto settings = defaults;
    settings[emphasis] = 1.0;
    for (double rate : {44100.0, 48000.0, 96000.0, 192000.0}) {
        for (double factor : {0.0, 0.5, 1.0}) {
            settings[oversampling] = factor;
            const int latency = static_cast<int>(latencyFor(modeFor(factor)));
            for (double bypassValue : {0.0, 1.0}) {
                settings[bypass] = bypassValue;
                Engine engine;
                engine.prepare(rate);
                engine.reset(settings);
                for (int i = 0; i < 256; ++i) {
                    const double amplitude = bypassValue == 0.0 ? 0.001 : 0.9;
                    const double x = i == 0 ? amplitude : 0.0;
                    const double expected = i == latency ? amplitude : 0.0;
                    require(engine.process(0, x) == expected, "Below-knee and bypass impulses match the reported delay");
                    require(engine.process(1, 0.0) == 0.0, "Channels remain independent");
                }
            }
        }
    }

    const double lowDry = fundamental(80, 0.25, 0);
    const double lowEmphasized = fundamental(80, 0.25, 12);
    const double highDry = fundamental(7000, 0.25, 0);
    const double highEmphasized = fundamental(7000, 0.25, 12);
    std::cout << "80 Hz attenuation: " << 20 * std::log10(lowEmphasized / lowDry)
              << " dB; 7 kHz attenuation: " << 20 * std::log10(highEmphasized / highDry) << " dB" << std::endl;
    require(std::abs(lowDry - lowEmphasized) < 1e-10, "The 80 Hz body remains linear at this level");
    require(highEmphasized < 0.75 * highDry, "The emphasis knocks down the 7 kHz fundamental");

    Engine engine;
    engine.prepare(48000);
    auto hardSettings = defaults;
    hardSettings[oversampling] = 0.0;
    hardSettings[emphasis] = 0.0;
    hardSettings[shape] = 1.0;
    engine.reset(hardSettings);
    const double ceiling = gain(plain(threshold, hardSettings[threshold]));
    require(std::abs(engine.process(0, 0.9) - ceiling) < 1e-14, "Hard clip in Off mode clamps the very first sample");
    require(std::abs(engine.process(0, -0.9) + ceiling) < 1e-14, "Hard clip clamps the opposite polarity");
    engine.reset(defaults);
    auto targetValues = defaults;
    targetValues[emphasis] = 1.0;
    targetValues[threshold] = 0.0;
    targetValues[output] = 1.0;
    const auto target = engine.settingsFor(targetValues);
    for (int i = 0; i < 18000; ++i) {
        engine.advance(target);
        const double out = engine.process(0, 0.01);
        require(std::isfinite(out), "Smoothed parameter changes produce finite output");
        if (i == 17999)
            require(std::abs(out - 0.01 * gain(12)) < 1e-10, "Output trim reaches its target");
    }
}
