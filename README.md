# daisy_reverb — dub chamber for Daisy Pod

Ambient/dub reverb: long tank, filter swept **inside** the feedback, freeze and throw
on the buttons. Built to sit on a send — tape loop out → Pod in → dub chamber → mixer.

## Layout

    src/dub_tank.h/.cpp    DaisySP ReverbSc + a high-pass in each delay line's feedback (LGPL)
    src/dub_chamber.h      the instrument. Hardware-free, header-only
    pod/DubChamber.cpp     Daisy Pod harness — all the I/O lives here
    test/                  native self-check + wav dump

## Build

    make test      # native, asserts only
    make audio     # native, also writes build/*.wav to listen to
    cd pod && make # firmware (needs libDaisy + DaisySP built in ../DaisyExamples)

## Flashing

Needs `dfu-util` (`brew install dfu-util`). USB goes to the **Seed's** micro-USB, not
the Pod. Hold BOOT, tap RESET, release BOOT — it enumerates as `0483:df11`. Then:

    cd pod && make program-dfu

Tap RESET to boot into the app.

Two errors on a *successful* flash, both cosmetic — don't chase them:

- `Invalid DFU suffix signature` — a raw `.bin` has no DFU suffix and isn't meant to.
- `Error during download get_status` / `make: *** Error 74`, **after**
  `File downloaded successfully` — the STM32 resets on the `:leave` request before it
  can answer dfu-util's status query. The write already finished.

If dfu-util finds no device at all, you're genuinely not in DFU mode — the
tap-RESET-while-holding-BOOT timing is fussy. Check with `dfu-util -l`.

## Controls

| | |
|---|---|
| Pot 1 | size / reverb time |
| Pot 2 | tail filter — CCW murky, centre open, CW thin and resonant |
| Encoder | wet/dry. **Press** toggles shimmer (+12 in the feedback) |
| Button 1 | tap = freeze, **hold 1s** = toggle spring dispersion |
| Button 2 | throw (momentary) |
| LED 1 | blue frozen, red throwing |
| LED 2 | green shimmer, amber spring, white both |

A slow internal LFO (0.07 Hz) drifts the cutoff so the sweep never sits still.

## Why the tank is vendored

The filter has to be **inside** the feedback, and there's no way to get it there from
outside. An outer loop around `ReverbSc` *adds* gain on top of the tank's own, and the
tank's modal peaks are already near unity by fb 0.9 — measured, the two together only
stay stable while `fb + regen < ~1.05`. So you get a long tail **or** a strong filter
loop, never both. That version self-oscillated at the resonant corner and sat railed
at the clip ceiling, which sounds exactly like a healthy infinite tail until you look
at the numbers.

`ReverbSc` already has a one-pole damping LP in each delay line's feedback. `DubTank`
adds a high-pass beside it. Both have gain ≤ 1, so they *replace* feedback rather than
adding to it — stability is still governed purely by `feedback_`, and size goes to 0.99
clean. Resonance stays outside on the wet path, because a resonant peak has gain > 1
and that's the one thing you can't put in a feedback loop.

The one genuine outer loop left is shimmer, and it's budgeted accordingly — see
`kShimMix` / `kShimFbCap`.

## Tuning

Everything tweakable is a named constant at the top of `src/dub_chamber.h`. That's the
calibration surface. `kRes` and `kHpMax` are the two that most change the character of
the pot 2 sweep. Re-run `make test` after; several of these have measured stability
ceilings and the tests know where they are.

## Memory

Tank is ~390KB and lives in SRAM (85% used with libDaisy). The shimmer grain buffers
are 128KB and are `DSY_SDRAM_BSS` in `pod/DubChamber.cpp` — they do not fit in SRAM.

## Not done

- **Spring is fake.** 8 dispersive allpasses, no tank model — gets the smear, not the
  crash. Real dispersion wants chirp allpasses and a nonlinearity.
- **Shimmer caps size at 0.80.** It's an outer loop; escaping that needs a pitch
  shifter per delay line inside the tank, at 8× the RAM.
- **No pre-delay.** Encoder is on wet/dry. If you'd rather glue it to the beat, a
  multi-second pre-delay line needs `DSY_SDRAM_BSS` too.

CPU headroom is fine — runs clean on hardware with tank, resonant SVF and shifter all
live. Not measured as a number, just no dropouts. If that changes after you add
something, turn shimmer off first, then raise `kCtrlDiv`.
