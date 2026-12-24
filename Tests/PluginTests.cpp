#include "HostChecks.h"
#include "SuiteChecks.h"
#include <cmath>
#include <iostream>
#include <stdexcept>
static void require(bool b, const char *s) {
    if (!b)
        throw std::runtime_error(s);
}
static void set(WallProcessor &p, const char *id, float value) {
    auto *v = p.parameters.getParameter(id);
    require(v != nullptr, id);
    v->setValueNotifyingHost(v->convertTo0to1(value));
}

static void checkMidiCcMapping() {
    WallProcessor processor;
    checks::neutral(processor);
    set(processor, "input_gain", 0.0f);
    juce::MemoryBlock state;
    processor.getStateInformation(state);
    auto xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    auto* mapping = xml->createNewChildElement("MidiCcMappings")->createNewChildElement("Mapping");
    mapping->setAttribute("id", "input_gain");
    mapping->setAttribute("cc", 35);
    juce::AudioProcessor::copyXmlToBinary(*xml, state);
    processor.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    processor.prepareToPlay(48000, 256);
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    for (int block = 0; block < 40; ++block) {
        for (int channel = 0; channel < 2; ++channel)
            for (int sample = 0; sample < 256; ++sample)
                audio.setSample(channel, sample, 0.05f);
        if (block == 0) midi.addEvent(juce::MidiMessage::controllerEvent(1, 35, 127), 64);
        processor.processBlock(audio, midi);
        midi.clear();
    }
    require(audio.getMagnitude(0, 0, 256) > 0.15f, "MIDI CC changes the limiter input gain");
    require(std::abs(processor.parameters.getRawParameterValue("input_gain")->load()) < 0.0001f,
            "MIDI CC leaves the host limiter parameter unchanged");
    processor.getStateInformation(state);
    xml = juce::AudioProcessor::getXmlFromBinary(state.getData(), static_cast<int>(state.getSize()));
    require(xml->getChildByName("MidiCcMappings") != nullptr, "limiter project state saves MIDI assignments");
    require(processor.acceptsMidi(), "limiter advertises MIDI input");
}

static void checkLinearPhaseHighPass() {
    using analog_master::core::FilterSlope;
    using analog_master::core::FilterType;
    using analog_master::core::MultiPoleFilter;
    constexpr std::array<FilterSlope, 5> slopes{FilterSlope::Slope12dB, FilterSlope::Slope24dB,
                                                FilterSlope::Slope48dB, FilterSlope::Slope72dB,
                                                FilterSlope::Slope96dB};
    const auto measureGainDb = [](MultiPoleFilter &filter, double sr, double freqHz) {
        filter.reset();
        const int lat = filter.latencySamples();
        const int settle = lat + static_cast<int>(std::ceil(sr * 0.20));
        const int periodSamples = static_cast<int>(std::round(sr / freqHz)) * 4;
        const int window = std::max(periodSamples, static_cast<int>(sr * 0.15));
        const int total = settle + window;
        const double omega = 2.0 * std::numbers::pi * freqHz / sr;
        double re = 0.0;
        double im = 0.0;
        for (int i = 0; i < total; ++i) {
            const float x = static_cast<float>(std::sin(omega * static_cast<double>(i)));
            const float y = filter.processSample(0, x);
            if (i >= settle) {
                re += static_cast<double>(y) * std::cos(omega * static_cast<double>(i));
                im += static_cast<double>(y) * std::sin(omega * static_cast<double>(i));
            }
        }
        const double amp = 2.0 * std::hypot(re, im) / static_cast<double>(window);
        return 20.0 * std::log10(std::max(amp, 1e-12));
    };

    for (double sr : {32000.0, 44100.0, 48000.0, 96000.0, 192000.0}) {
        MultiPoleFilter impulseFilter{FilterType::HighPass};
        impulseFilter.setLinearPhaseSubCut(true);
        impulseFilter.setCutoff(20.0);
        impulseFilter.setSlope(FilterSlope::Slope72dB);
        impulseFilter.prepare(sr);
        const int lat = impulseFilter.latencySamples();
        require(lat > 0, "linear-phase HP latency missing");
        int peakIdx = 0;
        float peakVal = 0.0f;
        for (int i = 0; i < lat * 2; ++i) {
            const float y = std::abs(impulseFilter.processSample(0, i == 0 ? 1.0f : 0.0f));
            if (y > peakVal) {
                peakVal = y;
                peakIdx = i;
            }
        }
        require(peakIdx == lat, "linear-phase HP impulse peak misaligned from latencySamples");

        impulseFilter.reset();
        float dcTail = 0.0f;
        const int dcLen = lat * 2 + static_cast<int>(sr * 0.25);
        for (int i = 0; i < dcLen; ++i) {
            const float y = impulseFilter.processSample(0, 1.0f);
            if (i >= dcLen - 256)
                dcTail = std::max(dcTail, std::abs(y));
        }
        require(dcTail < 1e-5f, "linear-phase HP does not attenuate DC");

        for (double fc : {20.0, 30.0, 100.0, 200.0}) {
            double prevSubDb = 100.0;
            for (size_t si = 0; si < slopes.size(); ++si) {
                MultiPoleFilter f{FilterType::HighPass};
                f.setLinearPhaseSubCut(true);
                f.setCutoff(fc);
                f.setSlope(slopes[si]);
                f.prepare(sr);
                const double atFc = measureGainDb(f, sr, fc);
                require(std::abs(atFc + 3.01) <= 0.5, "linear-phase HP cutoff deviates from -3 dB");
                if (si >= 1) {
                    const double at2Fc = measureGainDb(f, sr, 2.0 * fc);
                    require(at2Fc >= -0.5 && at2Fc <= 0.2, "linear-phase HP passband droop at 2x cutoff");
                }
                const double atHalf = measureGainDb(f, sr, 0.5 * fc);
                require(atHalf < prevSubDb, "linear-phase HP slopes are not monotonic at 0.5x cutoff");
                prevSubDb = atHalf;
            }
        }
    }

    // Check aliasing fold-back near decRate (1500 Hz at 48 kHz).
    const auto measureAliasDb = [](double fc, double inHz, double aliasHz) {
        MultiPoleFilter f{FilterType::HighPass};
        f.setLinearPhaseSubCut(true);
        f.setCutoff(fc);
        f.setSlope(FilterSlope::Slope96dB);
        f.prepare(48000.0);
        const int settle = f.latencySamples() + 4800;
        constexpr int window = 24000;
        const double wIn = 2.0 * std::numbers::pi * inHz / 48000.0;
        const double wAl = 2.0 * std::numbers::pi * aliasHz / 48000.0;
        double re = 0.0;
        double im = 0.0;
        for (int i = 0; i < settle + window; ++i) {
            const float y = f.processSample(0, static_cast<float>(std::sin(wIn * i)));
            if (i >= settle) {
                re += static_cast<double>(y) * std::cos(wAl * i);
                im += static_cast<double>(y) * std::sin(wAl * i);
            }
        }
        const double amp = 2.0 * std::hypot(re, im) / static_cast<double>(window);
        return 20.0 * std::log10(std::max(amp, 1e-12));
    };
    require(measureAliasDb(200.0, 1300.0, 200.0) < -70.0, "1300 Hz aliases to 200 Hz");
    require(measureAliasDb(200.0, 1400.0, 100.0) < -70.0, "1400 Hz aliases to 100 Hz");
    require(measureAliasDb(20.0, 1480.0, 20.0) < -70.0, "1480 Hz aliases to 20 Hz");
    std::cout << "PASS linear-phase HP response, slopes, DC, impulse alignment, and aliasing\n";
}

static void checkTruePeakGuardZeroReserve() {
    constexpr double sr = 48000.0;
    {
        wall::TruePeakGuard guard;
        guard.prepare(sr);
        float minGain = 1.0f;
        for (int i = 0; i < 256; ++i) {
            float l = i == 0 ? 1.0f : 0.0f;
            float r = l;
            guard.process(l, r, 1.0f, true);
            if (i == wall::TruePeakGuard::delaySamples)
                minGain = std::abs(l);
        }
        require(minGain >= 0.99998f, "TruePeakGuard falsely ducks a single 0 dBFS impulse");
    }
    for (double ratio : {0.25, 0.45}) {
        wall::TruePeakGuard guard;
        guard.prepare(sr);
        constexpr int total = 4096;
        constexpr int ramp = 256;
        std::vector<float> out(total, 0.0f);
        float tailPeak = 0.0f;
        for (int i = 0; i < total; ++i) {
            const double env = i < ramp ? 0.5 * (1.0 - std::cos(std::numbers::pi * i / ramp)) : 1.0;
            float l = static_cast<float>(env * std::sin(2.0 * std::numbers::pi * ratio * i));
            float r = l;
            guard.process(l, r, 1.0f, true);
            out[static_cast<size_t>(i)] = l;
            if (i >= 2048)
                tailPeak = std::max(tailPeak, std::abs(l));
        }
        require(tailPeak >= 0.9999f, "TruePeakGuard falsely ducks a legal 0 dBTP sine");
        require(checks::reconstructedPeak(std::vector<float>(out.begin() + 2048, out.end())) <= 1.0005f,
                "TruePeakGuard output exceeds 0 dBTP");
    }
    std::cout << "PASS TruePeakGuard avoids wrap-around phantom overshoot\n";
}

static void checkDriveWidthTiltGlide() {
    double worst = 0.0;
    for (const char *id : {"input_gain", "stereo_width", "tone_tilt"}) {
        std::vector<float> out[2];
        for (int changed = 0; changed < 2; ++changed) {
            WallProcessor p;
            checks::neutral(p);
            p.prepareToPlay(48000, 512);
            juce::MidiBuffer midi;
            for (int block = 0; block < 40; ++block) {
                // Change the value after audio fills the 7155-sample latency, or it only scales the silent start.
                if (changed == 1 && block == 16)
                    p.parameters.getParameter(id)->setValueNotifyingHost(1.0f);
                juce::AudioBuffer<float> b(2, 512);
                for (int i = 0; i < 512; ++i) {
                    const double t = (block * 512 + i) / 48000.0;
                    b.setSample(0, i, float(.05 * std::sin(2.0 * std::numbers::pi * 1000.0 * t)));
                    b.setSample(1, i, float(.05 * std::sin(2.0 * std::numbers::pi * 1500.0 * t + .3)));
                }
                p.processBlock(b, midi);
                out[changed].insert(out[changed].end(), b.getReadPointer(0), b.getReadPointer(0) + 512);
            }
        }
        const auto diffRms = [&out](int start, int length) {
            double sum = 0.0;
            for (int i = start; i < start + length; ++i)
                sum += std::pow(double(out[1].at(size_t(i)) - out[0].at(size_t(i))), 2.0);
            return std::sqrt(sum / length);
        };
        // These controls follow the linear-phase high-pass, so the change reaches the output sooner than one full latency.
        int onset = 0;
        while (std::abs(out[1].at(size_t(onset)) - out[0].at(size_t(onset))) < 1e-6f)
            ++onset;
        const double ratio = diffRms(onset, 96) / diffRms(onset + 2400, 2400);
        std::cout << id << " change lands at sample " << onset << ", onset ratio " << ratio << "\n";
        worst = std::max(worst, ratio);
    }
    require(worst < 0.3, "Input drive, width and tilt glide to a new value instead of stepping");
    std::cout << "PASS input drive, width and tilt glide\n";
}

static void check24BitDitherPrecision() {
    for (double sr : {44100.0, 48000.0}) {
        WallProcessor proc;
        WallProcessor refProc;
        checks::neutral(proc);
        checks::neutral(refProc);
        set(proc, "dither", 1.0f);
        set(refProc, "dither", 0.0f);
        proc.prepareToPlay(sr, 256);
        refProc.prepareToPlay(sr, 256);
        const int lat = proc.getLatencySamples();
        constexpr int fftLen = 16384;
        const int skip = lat + 1024;
        const int total = skip + fftLen;
        std::vector<float> in(static_cast<size_t>(total), 0.0f);
        for (int i = 0; i < total; ++i)
            in[static_cast<size_t>(i)] = static_cast<float>(0.89 * std::sin(2.0 * std::numbers::pi * 997.0 * i / sr));
        const auto out = checks::render(proc, in, 256);
        const auto refOut = checks::render(refProc, in, 256);
        constexpr double scale = 8388608.0;
        std::vector<double> err(fftLen, 0.0);
        double sumSq = 0.0;
        for (int i = 0; i < fftLen; ++i) {
            const double e = (static_cast<double>(out[static_cast<size_t>(skip + i)])
                            - static_cast<double>(refOut[static_cast<size_t>(skip + i)])) * scale;
            err[static_cast<size_t>(i)] = e;
            sumSq += e * e;
        }
        const double rmsLsb = std::sqrt(sumSq / static_cast<double>(fftLen));
        // Measure 1-4.5 kHz noise floor using a Hann-windowed DFT (spacing ~2.7-2.9 Hz).
        double bandPower = 0.0;
        int bins = 0;
        const int binLo = static_cast<int>(std::ceil(1000.0 * fftLen / sr));
        const int binHi = static_cast<int>(std::floor(4500.0 * fftLen / sr));
        for (int b = binLo; b <= binHi; b += 8) {
            double re = 0.0;
            double im = 0.0;
            const double w = 2.0 * std::numbers::pi * static_cast<double>(b) / static_cast<double>(fftLen);
            for (int n = 0; n < fftLen; ++n) {
                const double win = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * n / fftLen);
                const double v = err[static_cast<size_t>(n)] * win;
                re += v * std::cos(w * n);
                im += v * std::sin(w * n);
            }
            const double norm = static_cast<double>(fftLen) * 0.5;
            bandPower += (re * re + im * im) / (norm * norm);
            ++bins;
        }
        const double meanBinDb = 10.0 * std::log10(std::max(bandPower / std::max(bins, 1), 1e-20));
        require(rmsLsb < 2.15 && meanBinDb < -60.5, "24-bit LWV dither loses sub-LSB precision above -6 dBFS");
    }
    std::cout << "PASS 24-bit LWV dither double-precision feedback\n";
}

int main(int argc, char **argv) {
    juce::ScopedJuceInitialiser_GUI gui;
    try {
        checkMidiCcMapping();
        checkLinearPhaseHighPass();
        checkTruePeakGuardZeroReserve();
        check24BitDitherPrecision();
        checkDriveWidthTiltGlide();
        checks::latencyAndTargets();
        checks::suiteBehavior();
        checks::typedValues();
        checks::presetLabels();
        checks::slotHistories();
        checks::confirmations();
        checks::meters();
        checks::monitoringMeters();
        checks::routing();
        checks::quality();
        WallProcessor p;
        set(p, "highpass_on", 0);
        set(p, "lowpass_on", 0);
        set(p, "oversampling", 0);
        set(p, "true_peak", 0);
        p.prepareToPlay(48000, 256);
        require(p.getLatencySamples() > 0, "lookahead latency missing");
        const int fixedLatency = p.getLatencySamples();
        set(p, "lookahead_ms", 0.0f);
        require(p.getLatencySamples() == fixedLatency, "lookahead automation keeps host latency fixed");
        set(p, "lookahead_ms", 10.0f);
        require(std::abs(p.parameters.getRawParameterValue("lookahead_ms")->load() - 10.0f) < .02f,
                "lookahead parameter supports 10 ms range");
        require(p.getLatencySamples() == fixedLatency, "10 ms lookahead keeps host latency fixed");
        set(p, "lookahead_ms", 5.0f);

        // Verify linear-phase pre-limiter HPF avoids phase-rotation peak overshoot on 55 Hz square bass.
        {
            WallProcessor linHp;
            checks::neutral(linHp);
            set(linHp, "highpass_on", 1);
            set(linHp, "highpass_hz", 30.0f);
            set(linHp, "highpass_slope", 3.0f);
            linHp.prepareToPlay(48000, 256);
            const int hpLatency = linHp.getLatencySamples();
            std::vector<float> sq(static_cast<size_t>(2 * hpLatency + 8000), 0.0f);
            float maxIn = 0.0f;
            int idx = 0;
            while (idx < static_cast<int>(sq.size())) {
                float sum = 0.0f;
                int harm = 1;
                while (harm <= 23) {
                    sum += std::sin(float(2.0 * 3.141592653589793 * 55.0 * harm * idx / 48000.0)) / float(harm);
                    harm += 2;
                }
                sq[static_cast<size_t>(idx)] = sum;
                maxIn = std::max(maxIn, std::abs(sum));
                ++idx;
            }
            std::ranges::for_each(sq, [maxIn](float &v) { v *= .70f / maxIn; });
            const auto filteredSq = checks::render(linHp, sq, 256);
            float maxOut = 0.0f;
            size_t tailIdx = static_cast<size_t>(2 * hpLatency);
            while (tailIdx < filteredSq.size()) {
                maxOut = std::max(maxOut, std::abs(filteredSq[tailIdx]));
                ++tailIdx;
            }
            require(maxOut < .72f, "pre-limiter HPF phase rotation causes crest overshoot");
        }

        // Verify TruePeakGuard wastes 0 dB ceiling reserve at 0.0 dBTP.
        {
            require(std::abs(wall::TruePeakGuard::reserveDb) < 1e-6f, "true-peak guard still reserves static headroom");
            WallProcessor tpExact;
            checks::neutral(tpExact);
            set(tpExact, "true_peak", 1);
            set(tpExact, "ceiling", 0.0f);
            tpExact.prepareToPlay(48000, 256);
            const auto loudOut = checks::render(tpExact, checks::tone(16000, 48000, 1000, .992f), 256);
            require(checks::rmsTail(loudOut) > .695, "true-peak guard wastes ceiling loudness");
        }

        // Verify F-weighted psychoacoustic noise-shaped dither pushes quantization energy above 15 kHz.
        {
            WallProcessor shapedDither;
            checks::neutral(shapedDither);
            set(shapedDither, "dither", 2.0f);
            shapedDither.prepareToPlay(48000, 256);
            const auto ditherOut = checks::render(shapedDither, std::vector<float>(16384, 0.0f), 256);
            double earBand = 0.0, ultrasonicBand = 0.0;
            int bin = 1;
            while (bin < 64) {
                const double freqMid = 2000.0 + 35.0 * bin;
                const double freqHi = 16500.0 + 95.0 * bin;
                double reM = 0.0, imM = 0.0, reH = 0.0, imH = 0.0;
                size_t nIdx = 8192;
                while (nIdx < 12288) {
                    const double sampleVal = ditherOut[nIdx];
                    const double phM = 2.0 * 3.141592653589793 * freqMid * double(nIdx) / 48000.0;
                    const double phH = 2.0 * 3.141592653589793 * freqHi * double(nIdx) / 48000.0;
                    reM += sampleVal * std::cos(phM);
                    imM += sampleVal * std::sin(phM);
                    reH += sampleVal * std::cos(phH);
                    imH += sampleVal * std::sin(phH);
                    ++nIdx;
                }
                earBand += reM * reM + imM * imM;
                ultrasonicBand += reH * reH + imH * imH;
                ++bin;
            }
            require(ultrasonicBand > 8.0 * earBand, "dither is flat TPDF rather than psychoacoustically noise-shaped");
        }

        // Verify matched-phase oversampling crossfade avoids high-frequency comb cancellation.
        {
            WallProcessor xfade;
            checks::neutral(xfade);
            set(xfade, "oversampling", 0.0f);
            xfade.prepareToPlay(48000, 256);
            const auto hfTone = checks::tone(24000, 48000, 14000, .1f);
            std::vector<float> firstHalf(hfTone.begin(), hfTone.begin() + 10000);
            std::vector<float> secondHalf(hfTone.begin() + 10000, hfTone.end());
            checks::render(xfade, firstHalf, 256);
            set(xfade, "oversampling", 3.0f);
            const auto faded = checks::render(xfade, secondHalf, 256);
            double minWindowRms = 1.0;
            size_t winStart = 0;
            while (winStart + 256 <= faded.size()) {
                double e = 0.0;
                size_t k = 0;
                while (k < 256) {
                    e += double(faded[winStart + k]) * faded[winStart + k];
                    ++k;
                }
                minWindowRms = std::min(minWindowRms, std::sqrt(e / 256.0));
                winStart += 128;
            }
            require(minWindowRms > .063, "oversampling crossfade phase mismatch causes HF comb dip");
        }
        juce::AudioBuffer<float> b(2, 256);
        juce::MidiBuffer midi;
        for (int j = 0; j < 100; j++) {
            for (int i = 0; i < 256; i++) {
                b.setSample(0, i, 2.f * std::sin(float(j * 256 + i) * .15f));
                b.setSample(1, i, .5f * b.getSample(0, i));
            }
            p.processBlock(b, midi);
            for (int c = 0; c < 2; c++)
                for (int i = 0; i < 256; i++)
                    require(std::isfinite(b.getSample(c, i)) && std::abs(b.getSample(c, i)) <= .892f,
                            "output exceeds ceiling");
        }
        set(p, "threshold", -13);
        set(p, "highpass_hz", 37);
        set(p, "lowpass_slope", 4);
        set(p, "mode", 3);
        set(p, "lookahead_ms", 2.5f);
        set(p, "release_link", 62.0f);
        set(p, "input_gain", 3.5f);
        set(p, "stereo_width", 125.0f);
        set(p, "tone_tilt", 2.0f);
        {
            WallProcessor toggled, toggledRestored;
            set(toggled, "delta", 1);
            juce::MemoryBlock toggledState;
            toggled.getStateInformation(toggledState);
            toggledRestored.parameters.getParameter("delta")->setValueNotifyingHost(.6f);
            toggledRestored.setStateInformation(toggledState.getData(), int(toggledState.getSize()));
            require(toggledRestored.parameters.getParameter("delta")->getValue() == 1.f, "state restore leaves a raw host bool");
        }
        juce::MemoryBlock state;
        p.getStateInformation(state);
        WallProcessor restored;
        restored.setStateInformation(state.getData(), int(state.getSize()));
        for (auto *param : p.getParameters()) {
            auto *identified = dynamic_cast<juce::AudioProcessorParameterWithID *>(param);
            require(identified &&
                        std::abs(param->getValue() -
                                 restored.parameters.getParameter(identified->paramID)->getValue()) < 1e-6f,
                    "state recall mismatch");
        }
        require(std::abs(restored.parameters.getRawParameterValue("lookahead_ms")->load() - 2.5f) < .02f,
                "lookahead state recall");
        require(std::abs(restored.parameters.getRawParameterValue("release_link")->load() - 62.0f) < .02f,
                "release link state recall");
        require(std::abs(restored.parameters.getRawParameterValue("input_gain")->load() - 3.5f) < .02f,
                "input gain state recall");
        require(std::abs(restored.parameters.getRawParameterValue("stereo_width")->load() - 125.0f) < .02f,
                "stereo width state recall");
        require(std::abs(restored.parameters.getRawParameterValue("tone_tilt")->load() - 2.0f) < .02f,
                "tone tilt state recall");
        auto legacy = p.parameters.copyState();
        for (int i = legacy.getNumChildren() - 1; i >= 0; --i) {
            auto child = legacy.getChild(i);
            const auto id = child.getProperty("id").toString();
            if (id == "lookahead_ms" || id == "release_link" || id == "input_gain" || id == "stereo_width" || id == "tone_tilt")
                legacy.removeChild(i, nullptr);
        }
        juce::MemoryBlock oldState;
        if (auto xml = legacy.createXml())
            p.copyXmlToBinary(*xml, oldState);
        else
            throw std::runtime_error("legacy state serialization");
        WallProcessor migrated;
        migrated.setStateInformation(oldState.getData(), int(oldState.getSize()));
        require(std::abs(migrated.parameters.getRawParameterValue("lookahead_ms")->load() - 5.0f) < .02f,
                "legacy state uses full lookahead");
        require(std::abs(migrated.parameters.getRawParameterValue("release_link")->load()) < .02f,
                "legacy state keeps independent release envelopes");
        require(std::abs(migrated.parameters.getRawParameterValue("input_gain")->load()) < .02f,
                "legacy state defaults input gain to 0 dB");
        require(std::abs(migrated.parameters.getRawParameterValue("stereo_width")->load() - 100.0f) < .02f,
                "legacy state defaults stereo width to 100%");
        require(std::abs(migrated.parameters.getRawParameterValue("tone_tilt")->load()) < .02f,
                "legacy state defaults tone tilt to 0 dB");
        auto editor = std::unique_ptr<juce::AudioProcessorEditor>(p.createEditor());
        require(editor->getWidth() >= 1000, "editor size");
        struct Host : juce::AudioPlayHead {
            PositionInfo position;
            juce::Optional<PositionInfo> getPosition() const override { return position; }
        } host;
        p.setPlayHead(&host);
        juce::AudioBuffer<float> clockAudio(2, 256);
        juce::MidiBuffer clockMidi;
        clockAudio.clear();
        host.position.setIsPlaying(true);
        host.position.setBpm(140.0);
        host.position.setPpqPosition(-1.75);
        p.processBlock(clockAudio, clockMidi);
        require(std::abs(p.artworkPhase() - 0.25f) < 0.0001f, "SVG follows a negative host position");
        const auto onbeat = editor->createComponentSnapshot(juce::Rectangle<int>(17, 8, 58, 58));
        host.position.setPpqPosition(22.875);
        p.processBlock(clockAudio, clockMidi);
        require(std::abs(p.artworkPhase() - 0.875f) < 0.0001f, "SVG follows a host seek");
        const auto offbeat = editor->createComponentSnapshot(juce::Rectangle<int>(17, 8, 58, 58));
        int changed = 0;
        for (int y = 0; y < onbeat.getHeight(); ++y)
            for (int x = 0; x < onbeat.getWidth(); ++x)
                if (onbeat.getPixelAt(x, y) != offbeat.getPixelAt(x, y)) ++changed;
        require(changed > 30, "Native SVG pixels move with beat phase");
        host.position.setIsPlaying(false);
        host.position.setPpqPosition(0);
        p.processBlock(clockAudio, clockMidi);
        require(std::abs(p.artworkPhase() - 0.875f) < 0.0001f, "SVG holds phase when the host stops");
        p.setPlayHead(nullptr);
        p.processBlock(clockAudio, clockMidi);
        p.processBlock(clockAudio, clockMidi);
        require(p.artworkPhase() > 0.875f, "SVG advances on audio time without host transport");
        checks::layout(*editor);
        checks::accessibility(*editor);
        checks::tooltips(p, *editor);
        checks::inactiveControls(p, *editor);
        checks::controls(p, *editor);
        checks::editorSuite(p, *editor);
        auto *presetsBox = dynamic_cast<juce::ComboBox *>(checks::find(*editor, "presets"));
        require(presetsBox != nullptr && presetsBox->getNumItems() == 48, "expected 48 factory presets");
        require(presetsBox->getRootMenu()->getNumItems() == 7, "expected 7 dance-style preset submenus");
        p.applyPreset(1);
        require(std::abs(p.parameters.getRawParameterValue("lookahead_ms")->load() - 5.0f) < .02f,
                "preset restores default lookahead");
        require(std::abs(p.parameters.getRawParameterValue("release_link")->load() - 100.0f) < .02f,
                "preset restores default release link");
        {
            WallProcessor defaults;
            const auto userPresetBlock = defaults.captureParameters();
            WallProcessor lockProc;
            std::vector<std::pair<juce::String, float>> expectedValues;
            for (auto *param : lockProc.getParameters()) {
                auto *ranged = dynamic_cast<juce::RangedAudioParameter *>(param);
                require(ranged != nullptr, "expected RangedAudioParameter");
                require(!lockProc.isParamLocked(ranged->paramID), "parameter starts unlocked");
                const float targetNorm = ranged->getDefaultValue() < 0.5f ? 1.0f : 0.0f;
                ranged->setValueNotifyingHost(targetNorm);
                const float lockedNorm = ranged->getValue();
                lockProc.setParamLocked(ranged->paramID, true);
                require(lockProc.isParamLocked(ranged->paramID), "parameter did not lock");
                expectedValues.emplace_back(ranged->paramID, lockedNorm);
            }
            require(lockProc.anyParamLocked(), "anyParamLocked should be true");
            juce::MemoryBlock lockState;
            lockProc.getStateInformation(lockState);
            WallProcessor recalledLock;
            recalledLock.setStateInformation(lockState.getData(), int(lockState.getSize()));
            recalledLock.setCurrentProgram(1);
            recalledLock.setCurrentProgram(2);
            recalledLock.loadParameterState(userPresetBlock, "UserLockTest");
            for (const auto &[id, expectedNorm] : expectedValues) {
                require(recalledLock.isParamLocked(id), "parameter lock did not survive state recall");
                auto *ranged = dynamic_cast<juce::RangedAudioParameter *>(recalledLock.parameters.getParameter(id));
                require(ranged != nullptr && std::abs(ranged->getValue() - expectedNorm) < 1e-4f,
                        "locked parameter was overwritten by preset load");
            }
            recalledLock.unlockAllParams();
            require(!recalledLock.anyParamLocked(), "unlockAllParams did not clear all locks");
            for (const auto &[id, _] : expectedValues)
                require(!recalledLock.isParamLocked(id), "parameter remained locked after unlockAllParams");
        }
        juce::File output =
            juce::File::getCurrentWorkingDirectory().getChildFile(argc > 1 ? argv[1] : "docs/screenshots");
        output.createDirectory();
        // The checks above load a factory preset and move parameters. The published
        // preview is a separate editor on the factory default patch at the default size.
        WallProcessor preview;
        preview.prepareToPlay(48000, 256);
        auto previewEditor = std::unique_ptr<juce::AudioProcessorEditor>(preview.createEditor());
        require(previewEditor->getWidth() == WallProcessor::defaultEditorWidth, "preview width");
        require(previewEditor->getHeight() == WallProcessor::defaultEditorHeight, "preview height");
        require(preview.getCurrentProgram() == 0, "preview program");
        require(std::abs(preview.parameters.getRawParameterValue("threshold")->load()) < .02f, "preview threshold");
        require(std::abs(preview.parameters.getRawParameterValue("ceiling")->load() + 1.f) < .02f, "preview ceiling");
        require(std::abs(preview.parameters.getRawParameterValue("mode")->load()) < .02f, "preview mode");
        require(std::lround(preview.parameters.getRawParameterValue("oversampling")->load()) == 2, "preview oversampling");
        for (int tick = 0; tick < 240; ++tick) {
            auto signal =
                checks::tone(1600, 48000, 997, .2f + .6f * float(.5 + .5 * std::sin(double(tick) * .08)));
            checks::render(preview, signal, 256);
            juce::Thread::sleep(34);
            juce::Timer::callPendingTimersSynchronously();
        }
        auto img = previewEditor->createComponentSnapshot(previewEditor->getLocalBounds());
        require(img.getWidth() == WallProcessor::defaultEditorWidth &&
                    img.getHeight() == WallProcessor::defaultEditorHeight,
                "preview snapshot size");
        juce::MemoryOutputStream png;
        juce::PNGImageFormat().writeImageToStream(img, png);
        require(output.getChildFile("openWallLimiter.png").replaceWithData(png.getData(), png.getDataSize()),
                "screenshot write failed");
        std::cout << "PASS ceiling, host parameters, state recall, native editor screenshot\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
