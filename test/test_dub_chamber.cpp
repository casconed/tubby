// Native self-check for dub::DubChamber. Same DSP the Pod runs.
//   make test     asserts, no output files
//   make audio    also writes build/*.wav so you can actually listen
//
// The asserts only catch "the loop blew up" / "the knob does nothing" class
// bugs. Taste is your job, that's what the wavs are for.

#include "dub_chamber.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static constexpr float kSr = 48000.0f;

// Deterministic noise so runs are comparable.
static uint32_t rng_state = 0x1234567u;
static float    Noise()
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return (float)(int32_t)rng_state / 2147483648.0f;
}

struct Stereo
{
    std::vector<float> l, r;
    size_t             size() const { return l.size(); }
};

/** Run `sec` seconds through the chamber. src == nullptr means silence. */
static void Run(dub::DubChamber& c, float sec, Stereo* dst, bool noise)
{
    const size_t n = (size_t)(sec * kSr);
    for(size_t i = 0; i < n; i++)
    {
        float in = noise ? Noise() * 0.3f : 0.0f;
        float ol, orr;
        c.Process(in, in, &ol, &orr);
        if(dst)
        {
            dst->l.push_back(ol);
            dst->r.push_back(orr);
        }
    }
}

static bool Finite(const Stereo& s)
{
    for(size_t i = 0; i < s.size(); i++)
        if(!std::isfinite(s.l[i]) || !std::isfinite(s.r[i]))
            return false;
    return true;
}

static float Peak(const Stereo& s)
{
    float p = 0.0f;
    for(size_t i = 0; i < s.size(); i++)
        p = fmaxf(p, fmaxf(fabsf(s.l[i]), fabsf(s.r[i])));
    return p;
}

static float Rms(const Stereo& s, size_t from, size_t to)
{
    double acc = 0.0;
    for(size_t i = from; i < to && i < s.size(); i++)
        acc += (double)s.l[i] * s.l[i];
    return sqrtf((float)(acc / (double)(to - from)));
}

/** Brightness proxy: energy of the first difference over total energy.
 *  Rises monotonically with spectral centroid, which is all we need. */
static float Brightness(const Stereo& s)
{
    double d = 0.0, e = 1e-12;
    for(size_t i = 1; i < s.size(); i++)
    {
        const double diff = s.l[i] - s.l[i - 1];
        d += diff * diff;
        e += (double)s.l[i] * s.l[i];
    }
    return (float)(d / e);
}

static void WriteWav(const std::string& path, const Stereo& s)
{
    FILE* f = fopen(path.c_str(), "wb");
    if(!f)
    {
        printf("  (could not write %s)\n", path.c_str());
        return;
    }
    const uint32_t frames = (uint32_t)s.size();
    const uint32_t data   = frames * 4;
    const uint32_t rate   = (uint32_t)kSr;
    const uint32_t byte_rate = rate * 4;
    auto u32 = [&](uint32_t v) { fwrite(&v, 4, 1, f); };
    auto u16 = [&](uint16_t v) { fwrite(&v, 2, 1, f); };
    fwrite("RIFF", 1, 4, f);
    u32(36 + data);
    fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(2);
    u32(rate);
    u32(byte_rate);
    u16(4);
    u16(16);
    fwrite("data", 1, 4, f);
    u32(data);
    for(uint32_t i = 0; i < frames; i++)
    {
        u16((uint16_t)(int16_t)(daisysp::fclamp(s.l[i], -1.0f, 1.0f) * 32767.0f));
        u16((uint16_t)(int16_t)(daisysp::fclamp(s.r[i], -1.0f, 1.0f) * 32767.0f));
    }
    fclose(f);
    printf("  wrote %s (%.1fs)\n", path.c_str(), frames / kSr);
}

// Heap, not static: the tank alone is ~390KB and blows a default 8MB stack
// fast once you have several chambers alive.
static dub::DubChamber* MakeChamber(daisysp::PitchShifter** shifter_out)
{
    auto* shifter = new daisysp::PitchShifter();
    auto* c       = new dub::DubChamber();
    c->Init(kSr, shifter);
    if(shifter_out)
        *shifter_out = shifter;
    return c;
}

int main(int argc, char** argv)
{
    const bool dump = argc > 1 && strcmp(argv[1], "--wav") == 0;
    const std::string dir = "build/";

    // 1. Max size is a near-infinite wash: rings for ages without GROWING.
    // The no-growth check is the important one. Without it a self-oscillating
    // loop reads as a healthy infinite tail, which is how the outer-loop
    // version of this passed while it was quietly railing.
    {
        auto* c = MakeChamber(nullptr);
        c->SetSize(1.0f);
        c->SetMix(1.0f);
        c->SetCutoff(0.5f);
        Stereo s;
        Run(*c, 2.0f, &s, true);
        const size_t mark = s.size();
        Run(*c, 6.0f, &s, false);
        assert(Finite(s));
        const float peak       = Peak(s);
        const float at_release = Rms(s, mark, mark + 4800);
        const float at_end     = Rms(s, s.size() - 4800, s.size());
        assert(peak < 1.0f);    // never reaches the clip ceiling
        assert(at_end > 1e-4f); // still washing 6s later
        assert(at_end < at_release * 1.05f); // ...and not building
        printf("ok  max size washes without growing (peak %.2f, 6s x%.3f)\n",
               peak,
               at_end / at_release);
        if(dump)
            WriteWav(dir + "tail.wav", s);
        delete c;
    }

    // 2. Mid size actually decays, so the size knob means something.
    {
        auto* c = MakeChamber(nullptr);
        c->SetSize(0.35f);
        c->SetMix(1.0f);
        c->SetCutoff(0.5f);
        Stereo s;
        Run(*c, 2.0f, &s, true);
        const size_t mark = s.size();
        Run(*c, 4.0f, &s, false);
        const float at_release = Rms(s, mark, mark + 4800);
        const float at_end     = Rms(s, s.size() - 4800, s.size());
        assert(Finite(s));
        assert(at_end < at_release * 0.1f);
        printf("ok  mid size decays (4s x%.4f)\n", at_end / at_release);
        delete c;
    }

    // 3. The tank filter COMPOUNDS: with the knob dark, the tail keeps getting
    // duller as it decays, because the one-pole LP is inside the feedback and
    // applies once per pass. This is the whole reason for the vendored tank -
    // an output-only filter would hold brightness flat and still pass test 5.
    {
        auto* c = MakeChamber(nullptr);
        c->SetSize(0.75f);
        c->SetMix(1.0f);
        c->SetCutoff(0.15f); // dark end
        Stereo s;
        Run(*c, 1.5f, nullptr, true);
        Run(*c, 2.5f, &s, false); // measure the decaying tail only
        assert(Finite(s));
        Stereo early, late;
        const size_t w = (size_t)(0.3f * kSr);
        early.l.assign(s.l.begin() + (size_t)(0.1f * kSr),
                       s.l.begin() + (size_t)(0.1f * kSr) + w);
        early.r = early.l;
        late.l.assign(s.l.begin() + (size_t)(1.6f * kSr),
                      s.l.begin() + (size_t)(1.6f * kSr) + w);
        late.r = late.l;
        const float be = Brightness(early), bl = Brightness(late);
        assert(bl < be * 0.9f);
        printf("ok  tail filter compounds (bright %.4f -> %.4f)\n", be, bl);
        if(dump)
            WriteWav(dir + "compound.wav", s);
        delete c;
    }

    // 4. Throw survives the loop-gain spike without railing.
    {
        auto* c = MakeChamber(nullptr);
        c->SetSize(0.8f);
        c->SetMix(1.0f);
        c->SetCutoff(0.5f);
        Stereo s;
        Run(*c, 1.0f, &s, true);
        c->SetThrow(true);
        Run(*c, 1.0f, &s, true);
        c->SetThrow(false);
        Run(*c, 5.0f, &s, false);
        assert(Finite(s));
        assert(Peak(s) <= 1.0f);
        printf("ok  throw bounded (peak %.2f)\n", Peak(s));
        if(dump)
            WriteWav(dir + "throw.wav", s);
        delete c;
    }

    // 5. Freeze holds: 5s later the tail is still there, and hasn't grown.
    {
        auto* c = MakeChamber(nullptr);
        c->SetSize(0.7f);
        c->SetMix(1.0f);
        c->SetCutoff(0.5f);
        Stereo s;
        Run(*c, 2.0f, &s, true);
        c->SetFreeze(true);
        Run(*c, 0.5f, &s, false); // let the ramp settle
        const size_t mark = s.size();
        Run(*c, 5.0f, &s, false);
        const float before = Rms(s, mark - 4800, mark);
        const float after  = Rms(s, s.size() - 4800, s.size());
        assert(Finite(s));
        assert(before > 1e-5f);
        const float ratio = after / before;
        assert(ratio > 0.25f && ratio < 4.0f);
        printf("ok  freeze holds over 5s (level x%.2f)\n", ratio);
        if(dump)
            WriteWav(dir + "freeze.wav", s);
        delete c;
    }

    // 6. The money knob actually moves: dark end is duller than thin end.
    {
        float bright[2];
        for(int k = 0; k < 2; k++)
        {
            auto* c = MakeChamber(nullptr);
            c->SetSize(0.7f);
            c->SetMix(1.0f);
            c->SetCutoff(k == 0 ? 0.0f : 1.0f);
            Stereo s;
            Run(*c, 1.0f, nullptr, true); // settle, don't measure
            Run(*c, 2.0f, &s, true);
            assert(Finite(s));
            bright[k] = Brightness(s);
            if(dump)
                WriteWav(dir + (k == 0 ? "filter_dark.wav" : "filter_thin.wav"), s);
            delete c;
        }
        assert(bright[0] < bright[1] * 0.5f);
        printf("ok  tail filter sweeps (dark %.4f < thin %.4f)\n",
               bright[0],
               bright[1]);
    }

    // 7. Mix at 0 is a clean dry passthrough.
    {
        auto* c = MakeChamber(nullptr);
        c->SetMix(0.0f);
        Run(*c, 0.01f, nullptr, false); // params are control-rate; let one block land
        float worst = 0.0f;
        for(int i = 0; i < 4800; i++)
        {
            const float in = Noise() * 0.5f;
            float       ol, orr;
            c->Process(in, in, &ol, &orr);
            worst = fmaxf(worst, fabsf(ol - in));
        }
        assert(worst < 1e-4f);
        printf("ok  mix=0 is unity dry (err %.2e)\n", worst);
        delete c;
    }

    // 8. Shimmer and spring stay stable when everything is on at once.
    {
        daisysp::PitchShifter* sh = nullptr;
        auto*                  c  = MakeChamber(&sh);
        c->SetSize(1.0f);
        c->SetMix(1.0f);
        c->SetCutoff(0.35f);
        c->SetSpring(true);
        c->SetShimmer(true);
        assert(c->Shimmer()); // shifter was supplied, so it must engage
        Stereo s;
        Run(*c, 2.0f, &s, true);
        c->SetThrow(true);
        Run(*c, 1.0f, &s, true);
        c->SetThrow(false);
        const size_t mark = s.size();
        Run(*c, 8.0f, &s, false);
        assert(Finite(s));
        assert(Peak(s) <= 1.02f); // SoftClip ceiling, plus fp slop on the dry gain
        // Shimmer is a real outer loop, so prove it winds down rather than
        // settling into a permanent octave-up drone.
        const float at_release = Rms(s, mark, mark + 4800);
        const float at_end     = Rms(s, s.size() - 4800, s.size());
        assert(at_end < at_release * 0.5f);
        printf("ok  shimmer+spring+throw decays (peak %.2f, 8s x%.3f)\n",
               Peak(s),
               at_end / at_release);
        if(dump)
            WriteWav(dir + "shimmer_spring.wav", s);
        delete c;
        delete sh;
    }

    // 9. No shifter supplied => shimmer silently unavailable, never a null deref.
    {
        auto* c = new dub::DubChamber();
        c->Init(kSr, nullptr);
        c->SetMix(1.0f);
        c->SetShimmer(true);
        assert(!c->Shimmer() && !c->ShimmerAvailable());
        Stereo s;
        Run(*c, 0.5f, &s, true);
        assert(Finite(s));
        printf("ok  no-shifter build is safe\n");
        delete c;
    }

    printf("all good\n");
    return 0;
}
