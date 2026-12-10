// Head-to-head benchmark of two VoiceMixer trees (same API): CPU per mode,
// high-frequency response, alias rejection on pitch-up. Built once per tree.
#include "audio/voice_mixer.h"
#include "formats/ps_adpcm.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace gt3r;
using Mode = VoiceMixer::Interpolation;
constexpr double kPi = 3.14159265358979323846;

// A looping PS-ADPCM sine: `cycles` whole periods over `frames` 28-sample frames.
std::shared_ptr<const Bytes> sine(int frames, double cycles, double amp = 0.5) {
    std::vector<s16> pcm(size_t(frames) * 28);
    for (size_t i = 0; i < pcm.size(); ++i)
        pcm[i] = s16(std::lround(amp * 32767 * std::sin(2 * kPi * cycles * double(i) / double(pcm.size()))));
    auto flags = [](size_t f, size_t n) -> u8 { return f == 0 ? 0x06 : f + 1 == n ? 0x03 : 0x00; };
    return std::make_shared<const Bytes>(ps_adpcm_encode(pcm.data(), pcm.size(), flags));
}

// Game pitch for a hardware rate ratio (hw = game * 0xEB3 >> 12, 0x1000 = 1.0).
u16 game_pitch(double ratio) { return u16(std::min(65535.0, std::ceil(ratio * 4096.0 * 4096.0 / 0xEB3))); }

// RMS (left) of one voice over 0.5 s after 0.1 s of settling.
double render_rms(Mode mode, std::shared_ptr<const Bytes> data, u16 pitch) {
    VoiceMixer m;
    m.set_master_volume(1.0f);
    m.set_interpolation(mode);
    VoiceParams p;
    p.data = std::move(data);
    p.pitch = pitch;
    p.vol_r = 0;
    m.key_on(p);
    std::vector<s16> out(2 * 28800);
    m.mix(out.data(), 28800);
    double e = 0;
    for (int n = 4800; n < 28800; ++n) e += double(out[2 * n]) * out[2 * n];
    return std::sqrt(e / 24000);
}

double db(double a, double ref) { return 20 * std::log10(std::max(a, 1e-9) / ref); }

const char* name(Mode m) { return m == Mode::Gaussian ? "gaussian" : m == Mode::Cubic ? "cubic" : "sinc"; }

int main(int argc, char** argv) {
    const char* tree = argc > 1 ? argv[1] : "?";
    const Mode modes[] = {Mode::Gaussian, Mode::Cubic, Mode::Sinc};
    constexpr int kFrames = 400; // 11200 samples per loop
    const double n = kFrames * 28.0;

    std::printf("### %s\n\n", tree);

    // 1. Frequency response at the game's usual pitch (44.1 kHz sample to 48 kHz out), vs 1 kHz.
    std::printf("**Frequency response** (44.1 kHz sample at pitch 1.0, dB vs 1 kHz)\n\n| mode | 8 kHz | 12 kHz | 15 kHz | 18 kHz | 20 kHz |\n|---|---:|---:|---:|---:|---:|\n");
    const double freqs[] = {8000, 12000, 15000, 18000, 20000};
    for (Mode m : modes) {
        auto cyc = [&](double hz) { return std::round(hz / 44100.0 * n); };
        const double ref = render_rms(m, sine(kFrames, cyc(1000)), 0x1000);
        std::printf("| %s |", name(m));
        for (double f : freqs) std::printf(" %+.2f |", db(render_rms(m, sine(kFrames, cyc(f)), 0x1000), ref));
        std::printf("\n");
    }

    // 2. Alias on pitch-up: a tone that lands above 24 kHz after pitching (all output is alias),
    //    vs the same tone pitched to land in band; and a legit tone near the top of the band.
    std::printf("\n**Pitch-up** (dB vs an in-band tone of the same level; alias: lower is better, top of band: closer to 0 is better)\n\n| mode | alias at 2x | alias at 4x | 19 kHz at 2x | 19 kHz at 4x |\n|---|---:|---:|---:|---:|\n");
    for (Mode m : modes) {
        std::printf("| %s |", name(m));
        double alias[2], top[2];
        int k = 0;
        for (double r : {2.0, 4.0}) {
            const u16 pitch = game_pitch(r);
            const double hw = double(u32(pitch) * 0xEB3 >> 12) / 4096.0; // exact ratio after the hardware step
            auto cyc = [&](double out_hz) { return std::round(out_hz / (48000.0 * hw) * n); };
            const double ref = render_rms(m, sine(kFrames, cyc(6000)), pitch);
            alias[k] = db(render_rms(m, sine(kFrames, cyc(38400)), pitch), ref); // folds to ~9.6 kHz
            top[k] = db(render_rms(m, sine(kFrames, cyc(19000)), pitch), ref);
            ++k;
        }
        std::printf(" %.1f | %.1f | %+.2f | %+.2f |\n", alias[0], alias[1], top[0], top[1]);
    }

    // 3. CPU: 64 sounding voices at mixed pitches, 10 s of audio, best of 3.
    std::printf("\n**CPU** (64 voices at pitches 0.5x to 3x, best of 3)\n\n| mode | ms per second of audio | ns per voice-sample |\n|---|---:|---:|\n");
    const auto data = sine(kFrames, 37);
    for (Mode m : modes) {
        double best = 1e30;
        for (int rep = 0; rep < 3; ++rep) {
            VoiceMixer mx;
            mx.set_voice_limit(64);
            mx.set_interpolation(m);
            for (int v = 0; v < 64; ++v) {
                VoiceParams p;
                p.data = data;
                p.pitch = game_pitch(0.5 + 2.5 * v / 63.0);
                p.vol_l = p.vol_r = 0x0400;
                mx.key_on(p);
            }
            std::vector<s16> out(2 * 1024);
            const int blocks = 48000 * 10 / 1024;
            const auto t0 = std::chrono::steady_clock::now();
            for (int b = 0; b < blocks; ++b) mx.mix(out.data(), 1024);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (mx.active_voices() != 64) std::printf("(only %d voices sounding)\n", mx.active_voices());
            best = std::min(best, ms / 10);
        }
        std::printf("| %s | %.1f | %.1f |\n", name(m), best, best * 1e6 / (48000.0 * 64));
    }
    std::printf("\n");
}
