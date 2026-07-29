// Daisy Pod harness for dub::DubChamber. All hardware lives here; the DSP is
// in ../src/dub_chamber.h and builds natively for the test target.
//
// Pot 1     size / reverb time
// Pot 2     tail filter cutoff  (CCW murky LP <- centre open -> CW thin resonant HP)
// Encoder   wet/dry             (press = shimmer +12 toggle)
// Button 1  freeze (tap toggles) / hold 1s toggles spring dispersion
// Button 2  throw  (momentary)
// LED 1     blue frozen, red throwing
// LED 2     green shimmer, amber spring, white both

#include "daisy_pod.h"
#include "dub_chamber.h"

using namespace daisy;

static DaisyPod pod;
static dub::DubChamber chamber;

// 128KB of grain buffers: won't fit in SRAM next to the tank's ~390KB.
// With this in SDRAM the build lands at SRAM 85%, SDRAM 0.2%.
static DSY_SDRAM_BSS daisysp::PitchShifter shimmer;

static constexpr float kHoldMs      = 1000.0f;
static constexpr float kEncoderStep = 0.02f;

static bool freeze     = false;
static bool spring     = false;
static bool shimmer_on = false;
static bool consumed   = false; // btn1 hold already fired; don't also toggle freeze

static void Controls()
{
    pod.ProcessAllControls();

    chamber.SetSize(pod.GetKnobValue(DaisyPod::KNOB_1));
    chamber.SetCutoff(pod.GetKnobValue(DaisyPod::KNOB_2));

    if(int32_t inc = pod.encoder.Increment())
        chamber.SetMix(chamber.Mix() + inc * kEncoderStep);

    if(pod.encoder.RisingEdge())
    {
        shimmer_on = !shimmer_on;
        chamber.SetShimmer(shimmer_on);
    }

    // Button 1: hold for spring, tap for freeze.
    if(pod.button1.Pressed() && pod.button1.TimeHeldMs() > kHoldMs && !consumed)
    {
        spring   = !spring;
        consumed = true;
        chamber.SetSpring(spring);
    }
    if(pod.button1.FallingEdge())
    {
        if(!consumed)
        {
            freeze = !freeze;
            chamber.SetFreeze(freeze);
        }
        consumed = false;
    }

    chamber.SetThrow(pod.button2.Pressed());

    pod.led1.Set(pod.button2.Pressed() ? 1.0f : 0.0f, 0.0f, freeze ? 1.0f : 0.0f);
    pod.led2.Set(spring ? 1.0f : 0.0f,
                 (shimmer_on || spring) ? (shimmer_on ? 1.0f : 0.45f) : 0.0f,
                 (shimmer_on && spring) ? 1.0f : 0.0f);
    pod.UpdateLeds();
}

static void AudioCallback(AudioHandle::InputBuffer  in,
                          AudioHandle::OutputBuffer out,
                          size_t                    size)
{
    Controls();
    for(size_t i = 0; i < size; i++)
        chamber.Process(in[0][i], in[1][i], &out[0][i], &out[1][i]);
}

int main(void)
{
    pod.Init();
    pod.SetAudioBlockSize(4);
    chamber.Init(pod.AudioSampleRate(), &shimmer);

    pod.StartAdc();
    pod.StartAudio(AudioCallback);

    while(1) {}
}
