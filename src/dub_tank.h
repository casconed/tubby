/*
Copyright (c) 2023 Electrosmith, Corp, Sean Costello, Istvan Varga, Paul Batchelor

Use of this source code is governed by the LGPL V2.1
license that can be found in the LICENSE file or at
https://opensource.org/license/lgpl-2-1/
*/

// DubTank == DaisySP ReverbSc with ONE change: a one-pole high-pass added to
// each delay line's feedback path, right beside the damping low-pass that was
// already there. That gives King Tubby's move properly - the filter shapes the
// tail on every pass, compounding, instead of EQ'ing the output once.
//
// It has to live inside the tank rather than in a loop around it. An outer
// feedback path ADDS gain on top of the tank's own, and the tank's modal peaks
// are already near unity by fb 0.9 - measured, the two together only stay
// stable while fb + regen < ~1.05, so you get a long tail OR a strong filter
// loop, never both. In here, both filters have gain <= 1, so they REPLACE
// feedback rather than adding to it and stability is still governed purely by
// feedback_ exactly as upstream. Size goes to 0.99 and stays clean.
//
// Modified from LGPL source, so this file stays LGPL.

#pragma once
#ifndef DUB_TANK_H
#define DUB_TANK_H

#define DUB_TANK_MAX_SIZE 98936

namespace dub
{
/**Delay line for internal reverb use
*/
typedef struct
{
    int    write_pos;         /**< write position */
    int    buffer_size;       /**< buffer size */
    int    read_pos;          /**< read position */
    int    read_pos_frac;     /**< fractional component of read pos */
    int    read_pos_frac_inc; /**< increment for fractional */
    int    dummy;             /**<  dummy var */
    int    seed_val;          /**< randseed */
    int    rand_line_cnt;     /**< number of random lines */
    float  filter_state;      /**< state (and output) of the damping lowpass */
    float  hp_state;          /**< state of feedback highpass (added) */
    float  fb_out;            /**< feedback tap: filter_state after the highpass.
                                   Upstream fed back filter_state directly; the
                                   highpass has to sit between the two, so the
                                   lowpass keeps its own state untouched. */
    float *buf;               /**< buffer ptr */
} DubTankDl;

/** Stereo Reverb */
class DubTank
{
  public:
    DubTank() {}
    ~DubTank() {}
    /** Initializes the reverb module, and sets the sample_rate at which the Process function will be called.
        Returns 0 if all good, or 1 if it runs out of delay times exceed maximum allowed.
    */
    int Init(float sample_rate);

    /** Process the input through the reverb, and updates values of out1, and out2 with the new processed signal.
    */
    int Process(const float &in1, const float &in2, float *out1, float *out2);

    /** controls the reverb time. reverb tail becomes infinite when set to 1.0
        \param fb - sets reverb time. range: 0.0 to 1.0
    */
    inline void SetFeedback(const float &fb) { feedback_ = fb; }
    /** controls the internal dampening filter's cutoff frequency.
        \param freq - low pass frequency. range: 0.0 to sample_rate / 2
    */
    inline void SetLpFreq(const float &freq) { lpfreq_ = freq; }

    /** controls the feedback high pass. Sweeping this is the dub move: the tail
        thins out a little more on every pass round the tank.
        \param freq - high pass frequency. Set to 0 to bypass.
    */
    inline void SetHpFreq(const float &freq) { hpfreq_ = freq; }

  private:
    void       NextRandomLineseg(DubTankDl *lp, int n);
    int        InitDelayLine(DubTankDl *lp, int n);
    float      feedback_, lpfreq_, hpfreq_;
    float      hp_fact_, prv_hpfreq_;
    float      i_sample_rate_, i_pitch_mod_, i_skip_init_;
    float      sample_rate_;
    float      damp_fact_;
    float      prv_lpfreq_;
    int        init_done_;
    DubTankDl delay_lines_[8];
    float      aux_[DUB_TANK_MAX_SIZE];
};


} // namespace dub
#endif
