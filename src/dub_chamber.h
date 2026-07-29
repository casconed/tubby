#pragma once
// Dub chamber.
//
// A DubTank (ReverbSc with a high-pass added to each delay line's feedback,
// see dub_tank.h) plus a resonant SVF on the wet output.
//
// Division of labour, and it matters:
//   - the tank's one-pole LP+HP live INSIDE the feedback, so they compound -
//     the tail loses a bit more top or bottom on every pass. That's the King
//     Tubby gesture, and because both have gain <= 1 they can only take energy
//     out of the loop, so size still goes to 0.99 without howling.
//   - the SVF sits OUTSIDE, on the way to the output. That's where the
//     resonance lives, because a resonant peak has gain > 1 and putting one in
//     a feedback path is how you get a howl instead of a reverb.
// Same knob drives both, so a sweep gets the resonant bite AND the compounding.
//
// Hardware-free on purpose: pod/DubChamber.cpp is the Daisy harness,
// test/test_dub_chamber.cpp runs this exact code natively.

#include "dub_tank.h"

#include "Effects/pitchshifter.h"
#include "Filters/svf.h"
#include "Utility/dsp.h"
#include <cmath>

namespace dub
{
// --- Tuning. All taste, nothing derived. This is the calibration surface;
// --- expect to move these once you hear it on real hardware.
constexpr float kSizeMin   = 0.60f;    // pot1 CCW  - small dark room
constexpr float kSizeMax   = 0.99f;    // pot1 CW   - near-infinite wash
constexpr float kFreezeFb  = 0.9999f;  // sealed tank
constexpr float kThrowFb   = 0.995f;
constexpr float kThrowGain = 2.5f;     // send boost while held
constexpr float kRes       = 0.60f;    // SVF resonance. Safe to push - it is
                                       // outside the feedback path.
constexpr float kDrive     = 0.5f;     // SVF nonlinear damping, tames the peak
constexpr float kWetGain   = 1.0f;     // makeup on the tail before it saturates
constexpr float kLpMin     = 180.0f;   // pot2 CCW  - murky
constexpr float kLpMax     = 14000.0f; // pot2 mid  - open
constexpr float kHpMin     = 20.0f;
constexpr float kHpMax     = 2200.0f;  // pot2 CW   - thin resonant midrange
constexpr float kSlewHz    = 4.0f;     // param ramp; also the freeze/throw ramp speed
constexpr float kLfoHz     = 0.07f;    // seasick drift
constexpr float kLfoDepth  = 0.05f;    // +/- fraction of the cutoff knob
// Shimmer recirculates an octave-up copy, which is a genuine outer loop and
// runs away hard: measured, anything past ~0.12 mix / 0.80 cap rails into a
// stuck drone that never decays. Damping the shifted path doesn't help (tried
// 700Hz-2kHz, no measurable difference - the runaway is in the low-mids, where
// any such filter is transparent). So it's just budgeted: shimmer trades size
// for stability. Escaping that needs a shifter per delay line inside the tank,
// which is 8x the 128KB of grain buffers.
constexpr float kShimMix   = 0.12f;    // octave-up fed back into the tank
constexpr float kShimFbCap = 0.80f;    // cap the tank while shimmer runs
constexpr float kSpringC   = 0.62f;    // allpass dispersion coefficient
constexpr int   kSpringN   = 8;        // allpass stages
constexpr int   kCtrlDiv   = 32;       // control-rate divider (~1.5kHz @ 48k)

/** Cascade of 1st-order allpasses. Smears transients into the "boing" a real
 *  tank has, without any of the buffers a real tank model would need.
 *  y[n] = -c*x[n] + x[n-1] + c*y[n-1] */
struct Dispersion
{
    void Reset()
    {
        for(int i = 0; i < kSpringN; ++i)
            x1_[i] = y1_[i] = 0.0f;
    }

    float Process(float x, float c)
    {
        for(int i = 0; i < kSpringN; ++i)
        {
            const float y = -c * x + x1_[i] + c * y1_[i];
            x1_[i]        = x;
            y1_[i]        = y;
            x             = y;
        }
        return x;
    }

    float x1_[kSpringN] = {};
    float y1_[kSpringN] = {};
};

class DubChamber
{
  public:
    /** \param shimmer optional +12 shifter for the feedback path. Pass nullptr
     *         to build without it; on Daisy it must live in DSY_SDRAM_BSS
     *         (128KB of grain buffers won't fit in SRAM next to the tank's
     *         ~390KB - measured, SRAM is already at 85%). */
    void Init(float sample_rate, daisysp::PitchShifter* shimmer = nullptr)
    {
        sr_    = sample_rate;
        shift_ = shimmer;

        tank_.Init(sr_);
        svf_l_.Init(sr_);
        svf_r_.Init(sr_);
        svf_l_.SetRes(kRes);
        svf_r_.SetRes(kRes);
        svf_l_.SetDrive(kDrive);
        svf_r_.SetDrive(kDrive);
        disp_l_.Reset();
        disp_r_.Reset();

        if(shift_)
        {
            shift_->Init(sr_);
            shift_->SetTransposition(12.0f);
            shift_->SetFun(0.15f); // a little flutter so the shimmer isn't sterile
        }

        const float ctrl_rate = sr_ / kCtrlDiv;
        slew_    = 1.0f - expf(-2.0f * PI_F * kSlewHz / ctrl_rate);
        lfo_inc_ = kLfoHz / ctrl_rate;

        size_   = 0.5f;
        cutoff_ = 0.5f;
        mix_    = 0.4f;
        freeze_ = throw_ = shimmer_on_ = spring_ = false;

        fb_        = daisysp::fmap(size_, kSizeMin, kSizeMax);
        in_gain_   = 1.0f;
        knob_      = cutoff_;
        lfo_phase_ = 0.0f;
        wet_l_ = wet_r_ = 0.0f;
        ctrl_  = 0;
        UpdateControl();
    }

    /** One stereo frame. Call at sample rate. */
    void Process(float in_l, float in_r, float* out_l, float* out_r)
    {
        if(++ctrl_ >= kCtrlDiv)
        {
            ctrl_ = 0;
            UpdateControl();
        }

        float send_l = in_l * in_gain_, send_r = in_r * in_gain_;
        if(spring_)
        {
            send_l = disp_l_.Process(send_l, kSpringC);
            send_r = disp_r_.Process(send_r, kSpringC);
        }

        // Shimmer is the one genuine outer loop here, hence the feedback cap in
        // UpdateControl and the SoftClip: pitch shifting can't go in the tank's
        // feedback without a per-line shifter, which is 8x the RAM.
        if(shimmer_on_)
        {
            float mono = (wet_l_ + wet_r_) * 0.5f;
            float up = daisysp::SoftClip(shift_->Process(mono) * kShimMix);
            send_l += up;
            send_r += up;
        }

        tank_.Process(send_l, send_r, &wet_l_, &wet_r_);

        // The money knob's resonant half. One SVF, one knob: LP below centre
        // (murky), HP above (thin resonant midrange). Both ends are transparent
        // at centre, so the handover is inaudible.
        svf_l_.Process(wet_l_);
        svf_r_.Process(wet_r_);
        const float tail_l
            = daisysp::SoftClip((hp_ ? svf_l_.High() : svf_l_.Low()) * kWetGain);
        const float tail_r
            = daisysp::SoftClip((hp_ ? svf_r_.High() : svf_r_.Low()) * kWetGain);

        *out_l = in_l * dry_g_ + tail_l * wet_g_;
        *out_r = in_r * dry_g_ + tail_r * wet_g_;
    }

    void SetSize(float v) { size_ = daisysp::fclamp(v, 0.0f, 1.0f); }
    void SetCutoff(float v) { cutoff_ = daisysp::fclamp(v, 0.0f, 1.0f); }
    void SetMix(float v) { mix_ = daisysp::fclamp(v, 0.0f, 1.0f); }
    void SetFreeze(bool on) { freeze_ = on; }
    void SetThrow(bool on) { throw_ = on; }
    void SetSpring(bool on) { spring_ = on; }
    void SetShimmer(bool on) { shimmer_on_ = on && shift_ != nullptr; }

    float Mix() const { return mix_; }
    bool  Freeze() const { return freeze_; }
    bool  Spring() const { return spring_; }
    bool  Shimmer() const { return shimmer_on_; }
    bool  ShimmerAvailable() const { return shift_ != nullptr; }

  private:
    void UpdateControl()
    {
        lfo_phase_ += lfo_inc_;
        if(lfo_phase_ >= 1.0f)
            lfo_phase_ -= 1.0f;
        const float lfo = sinf(TWOPI_F * lfo_phase_);

        float fb_target = daisysp::fmap(size_, kSizeMin, kSizeMax);
        float in_target = 1.0f;
        if(shimmer_on_)
            fb_target = fminf(fb_target, kShimFbCap);
        if(throw_)
        {
            fb_target = fmaxf(fb_target, kThrowFb);
            in_target = kThrowGain;
        }
        if(freeze_) // freeze wins: seal the tank
        {
            fb_target = kFreezeFb;
            in_target = 0.0f;
        }
        daisysp::fonepole(fb_, fb_target, slew_);
        daisysp::fonepole(in_gain_, in_target, slew_);
        tank_.SetFeedback(fb_);

        // Smooth the knob before mapping, otherwise a fast hand sweep zippers.
        daisysp::fonepole(knob_, cutoff_, slew_);
        const float k = daisysp::fclamp(knob_ + lfo * kLfoDepth, 0.0f, 1.0f);
        hp_           = k >= 0.5f;

        // Below centre the LP closes down and the HP is bypassed; above centre
        // the LP opens up and the HP takes over. Both go to the tank (they
        // compound) and to the SVF (it adds the resonance).
        float freq;
        if(hp_)
        {
            freq = daisysp::fmap(
                (k - 0.5f) * 2.0f, kHpMin, kHpMax, daisysp::Mapping::LOG);
            tank_.SetLpFreq(kLpMax);
            tank_.SetHpFreq(freq);
        }
        else
        {
            freq = daisysp::fmap(
                k * 2.0f, kLpMin, kLpMax, daisysp::Mapping::LOG);
            tank_.SetLpFreq(freq);
            tank_.SetHpFreq(0.0f); // bypass
        }
        svf_l_.SetFreq(freq);
        svf_r_.SetFreq(freq);

        // Equal power: wet and dry are uncorrelated, linear would dip 3dB mid-travel.
        wet_g_ = sinf(mix_ * HALFPI_F);
        dry_g_ = cosf(mix_ * HALFPI_F);
    }

    DubTank                tank_;
    daisysp::Svf           svf_l_, svf_r_;
    daisysp::PitchShifter* shift_ = nullptr;
    Dispersion             disp_l_, disp_r_;

    float sr_ = 48000.0f, slew_ = 0.0f, lfo_inc_ = 0.0f, lfo_phase_ = 0.0f;
    float size_ = 0.5f, cutoff_ = 0.5f, mix_ = 0.4f;
    float fb_ = 0.0f, in_gain_ = 1.0f, knob_ = 0.5f;
    float wet_g_ = 0.0f, dry_g_ = 1.0f;
    float wet_l_ = 0.0f, wet_r_ = 0.0f;
    int   ctrl_ = 0;
    bool  hp_ = false, freeze_ = false, throw_ = false;
    bool  shimmer_on_ = false, spring_ = false;
};

} // namespace dub
