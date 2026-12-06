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
    settings[bGain] = normalized(bGain, boost);
    settings[bFreq] = normalized(bFreq, 3500);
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

static double filteredTone(Values values, double hz, double amplitude = 0.01)
{
    constexpr double rate = 48000;
    Engine engine;
    engine.prepare(rate);
    engine.reset(values);
    double sine = 0.0, cosine = 0.0;
    for (int i = 0; i < 24000; ++i) {
        const double angle = 2.0 * pi * hz * i / rate;
        const double out = engine.process(0, amplitude * std::sin(angle));
        require(std::isfinite(out), "The filter output is finite");
        if (i >= 12000) {
            sine += out * std::sin(angle);
            cosine += out * std::cos(angle);
        }
    }
    return 2.0 * std::hypot(sine, cosine) / (12000 * amplitude);
}

static void checkFilterOrder()
{
    constexpr double rate = 48000.0;
    auto values = defaults;
    values[shape] = 1.0;
    values[threshold] = normalized(threshold, -12);
    values[hpFreq] = normalized(hpFreq, 150);
    values[lpFreq] = normalized(lpFreq, 4000);
    values[bGain] = normalized(bGain, 9);
    const auto cuts = cutFilters(rate, values);
    for (const double mode : {0.0, 0.5, 1.0}) {
        values[oversampling] = mode;
        auto clipOnly = values;
        clipOnly[hpFreq] = defaults[hpFreq];
        clipOnly[lpFreq] = defaults[lpFreq];
        auto bypassed = values;
        bypassed[bypass] = 1.0;
        Engine actual, clip, dry;
        for (auto* engine : {&actual, &clip, &dry}) engine->prepare(rate);
        actual.reset(values);
        clip.reset(clipOnly);
        dry.reset(bypassed);
        FilterState inputCut, outputCut;
        std::array<double, 8192> input {};
        const auto latency = latencyFor(modeFor(mode));
        for (unsigned i = 0; i < input.size(); ++i) {
            input[i] = 0.6 * std::sin(2 * pi * 80 * i / rate) + 0.34 * std::sin(2 * pi * 7000 * i / rate);
            const double emphInput = inputCut.process(input[i], cuts[0]);
            const double expected = outputCut.process(clip.process(0, emphInput), cuts[1]);
            require(std::abs(actual.process(0, input[i]) - expected) < 1e-10,
                    "HP feeds the clipper and LP filters its output in each oversampling mode");
            require(dry.process(0, input[i]) == (i < latency ? 0.0 : input[i - latency]),
                    "Bypass remains an unfiltered, latency-aligned copy");
        }
    }
}

static void checkClipMeter()
{
    Engine engine;
    engine.prepare(48000);
    for (const double mode : {0.0, 0.5, 1.0}) {
        auto values = defaults;
        values[oversampling] = mode;
        values[shape] = 1.0;
        values[threshold] = normalized(threshold, -6);
        values[output] = 1.0;
        values[lpFreq] = 0.0;
        engine.reset(values);
        for (int i = 0; i < 256; ++i)
            engine.process(0, 0.1);
        require(engine.takePeakReduction() == 0.0, "Output filtering and gain do not register as clipping");
        for (int i = 0; i < 256; ++i)
            engine.process(1, 1.0);
        require(engine.takePeakReduction() > 0.0, "The onset of a clipped signal registers on the meter");
        for (int i = 0; i < 128; ++i)
            engine.process(1, 1.0);
        const double peak = engine.takePeakReduction();
        const double db = -20.0 * std::log10(1.0 - peak);
        require(std::abs(db - 6.0) < 0.02, "Meter follows the steady-state internal level on the right channel");
        require(engine.takePeakReduction() == 0.0, "Reading the meter clears the previous block peak");
        values[bypass] = 1.0;
        engine.reset(values);
        for (int i = 0; i < 256; ++i)
            engine.process(1, 1.0);
        require(engine.takePeakReduction() == 0.0, "Bypass idles the clip meter");
    }
}

int main()
{
    require(softClip(0.75, 1.0) == 0.75, "The linear region ends at the start of the knee");
    require(softClip(1.25, 1.0) == 1.0 && softClip(-10.0, 1.0) == -1.0, "Both clip polarities saturate");
    require(std::abs(softClip(1.0, 1.0) - 0.9375) < 1e-14, "The midpoint lies on the soft knee");
    require(hardClip(0.99, 1.0) == 0.99 && hardClip(-2.0, 1.0) == -1.0, "Hard clip has a sharp ceiling");
    require(bandType(defaults[aType]) == BandType::lowShelf && bandType(defaults[bType]) == BandType::highShelf,
            "The two shelves face opposite ends of the spectrum by default");
    const auto flat = emphasisFilters(48000, Oversampling::x4, defaults);
    for (auto filter : flat.sections)
        for (const double hz : {20.0, 250.0, 3500.0, 20000.0})
            require(std::abs(responseDb(filter, flat.rate, hz)) < 1e-10, "Each default emphasis band is flat");

    auto settings = defaults;
    settings[bGain] = 1.0;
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
    hardSettings[shape] = 1.0;
    engine.reset(hardSettings);
    const double ceiling = gain(plain(threshold, hardSettings[threshold]));
    require(std::abs(engine.process(0, 0.9) - ceiling) < 1e-14, "Hard clip in Off mode clamps the very first sample");
    require(std::abs(engine.process(0, -0.9) + ceiling) < 1e-14, "Hard clip clamps the opposite polarity");

    auto advanced = defaults;
    advanced[eqMode] = 1.0;
    advanced[aType] = 2.0 / 3.0;
    advanced[aGain] = normalized(aGain, 15.0);
    advanced[aFreq] = normalized(aFreq, 7000);
    advanced[bType] = 1.0 / 3.0;
    advanced[bGain] = normalized(bGain, -12.0);
    advanced[bFreq] = normalized(bFreq, 200);
    for (const auto mode : {Oversampling::off, Oversampling::x2, Oversampling::x4}) {
        const auto filters = emphasisFilters(48000, mode, advanced);
        require(std::abs(responseDb(filters.sections[0], filters.rate, 7000) - 15.0) < 1e-10,
                "Bell reaches its gain at its center frequency");
        for (const double hz : {20.0, 200.0, 1000.0, 7000.0, 20000.0})
            for (const auto& section : filters.sections)
                require(std::abs(responseDb(section, filters.rate, hz) +
                                 responseDb(section.inverse(), filters.rate, hz)) < 1e-8,
                        "The de-emphasis is the inverse of every active section");
        advanced[oversampling] = static_cast<unsigned>(mode) * 0.5;
        engine.reset(advanced);
        const auto latency = latencyFor(mode);
        for (unsigned i = 0; i < 128; ++i)
            require(engine.process(0, i == 0 ? 0.001 : 0.0) == (i == latency ? 0.001 : 0.0),
                    "Two-band mode is transparent below the clip knee");
    }
    require(filteredTone(advanced, 7000, 0.25) < 0.6,
            "Boosting the bell makes an otherwise linear high tone hit the clipper");
    auto emphasisOff = advanced;
    emphasisOff[emphasisOn] = 0.0;
    require(std::abs(filteredTone(emphasisOff, 7000, 0.25) - 1.0) < 1e-10,
            "Turning emphasis off skips both EQ stages at their stored settings");
    require(std::abs(filteredTone(advanced, 80, 0.25) - 1.0) < 1e-10,
            "The low shelf can keep an equal-level bass tone below the knee");
    // Both cuts shape the linear response below the knee, and bypass skips them.
    advanced[oversampling] = 0.0;
    advanced[hpFreq] = normalized(hpFreq, 100);
    advanced[lpFreq] = normalized(lpFreq, 4000);
    require(filteredTone(advanced, 20) < 0.05 && filteredTone(advanced, 16000) < 0.05,
            "The independent cuts remove signal at both ends");
    require(filteredTone(advanced, 500) > 0.99, "The output cuts leave the midband intact");
    advanced[emphasisOn] = 0.0;
    require(filteredTone(advanced, 20) < 0.05 && filteredTone(advanced, 16000) < 0.05,
            "Both cut filters stay active with emphasis off");
    advanced[bypass] = 1.0;
    require(std::abs(filteredTone(advanced, 20) - 1.0) < 1e-10, "Bypass skips the output cuts");
    checkFilterOrder();
    checkClipMeter();

    auto sweep = defaults;
    sweep[eqMode] = 1.0;
    sweep[aType] = 2.0 / 3.0;
    sweep[aFreq] = normalized(aFreq, 20);
    sweep[aQ] = 1.0;
    sweep[aGain] = 1.0;
    engine.prepare(192000);
    engine.reset(sweep);
    auto target = engine.settingsFor(sweep);
    for (int i = 0; i < 60000; ++i) {
        if (i % 1000 == 0) {
            sweep[aGain] = i % 2000 ? 0.0 : 1.0;
            sweep[hpFreq] = i % 2000 ? 0.0 : 1.0;
            sweep[emphasisOn] = i % 4000 ? 1.0 : 0.0;
            target = engine.settingsFor(sweep);
        }
        engine.advance(target);
        const double out = engine.process(0, 0.22 * std::sin(2 * pi * 20.0 * i / 192000.0));
        require(std::isfinite(out) && std::abs(out) < 16.0, "Extreme low-frequency automation remains bounded");
    }
    engine.prepare(48000);
    engine.reset(defaults);
    auto targetValues = defaults;
    targetValues[bGain] = 1.0;
    targetValues[threshold] = 0.0;
    targetValues[output] = 1.0;
    target = engine.settingsFor(targetValues);
    for (int i = 0; i < 18000; ++i) {
        engine.advance(target);
        const double out = engine.process(0, 0.01);
        require(std::isfinite(out), "Smoothed parameter changes produce finite output");
        if (i == 17999)
            require(std::abs(out - 0.01 * gain(12)) < 1e-10, "Output trim reaches its target");
    }
}
