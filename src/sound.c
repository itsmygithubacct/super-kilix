/*
 * Procedural audio.  sound.c is the ONLY module that includes pcm_mixer.h and
 * chip_sequencer.h: the chip-sequencer is the deterministic audio *source* (it
 * bakes compact in-source song data into PCM with a libm-free fixed-point chip
 * synth); pcm-mixer is the *transport* (device, thread, voice model).  The whole
 * seam is one function pointer: pcmmix_set_generator(&mixer, chipseq_generator).
 *
 * Audio is OPTIONAL and never fatal.  sound_init() returning false means the
 * game runs silently: every entry point early-returns when not started/disabled,
 * and --sound-test returns 0 with no sink.
 *
 * Every note table below is an ORIGINAL composition realising the motif, key,
 * tempo and instrumentation descriptions in the audio-identity bible.  Nothing
 * is transcribed from any other work; only the synthesis *technique* (duty-pulse
 * leads, an octave-down triangle bass, gapped-noise percussion, table-stepped
 * pitch sweeps) is reused, which is non-copyrightable.
 */
#include "super_kilix.h"

#include "pcm_mixer.h"
#include "chip_sequencer.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SOUND_RATE 44100u

/* ---------------------------------------------------------------- cell DSL */
/* Tracker-screen cell macros (chip-sequencer-spec §3.2): a pattern reads like a
 * tracker grid, cells[row*channels + chan]. */
#define CS__                   { CHIPSEQ_NOTE_NONE, 0, CHIPSEQ_VOL_NONE, CHIPSEQ_FX_NONE, 0 }
#define CS_OFF                 { CHIPSEQ_NOTE_OFF,  0, CHIPSEQ_VOL_NONE, CHIPSEQ_FX_NONE, 0 }
#define CS_CUT                 { CHIPSEQ_NOTE_CUT,  0, CHIPSEQ_VOL_NONE, CHIPSEQ_FX_NONE, 0 }
#define CS_N(pc,oct,i,v)       { CHIPSEQ_NOTE(CHIPSEQ_PC_##pc,oct), (i), (v), CHIPSEQ_FX_NONE, 0 }
#define CS_NF(pc,oct,i,v,fx,p) { CHIPSEQ_NOTE(CHIPSEQ_PC_##pc,oct), (i), (v), CHIPSEQ_FX_##fx, (p) }
#define CS_FX(fx,p)            { CHIPSEQ_NOTE_NONE, 0, CHIPSEQ_VOL_NONE, CHIPSEQ_FX_##fx, (p) }

#define SEQ_ONCE CHIPSEQ_SEQ_NO_LOOP, CHIPSEQ_SEQ_NO_RELEASE

/* =====================================================================
 *  Voice palette — the shared step-tables and instruments (audio-identity §1.1)
 * ===================================================================== */

/* The Shimmer wavetable: a soft glassy 32-nibble hump (0..15).  The one honestly
 * non-stock texture voice, used sparingly for bells/pads. */
static const uint8_t shimmer_wt[CHIPSEQ_WAVETABLE_LEN] = {
    8, 9,11,12,13,14,15,15, 15,14,13,12,11, 9, 8, 7,
    6, 5, 3, 2, 1, 0, 0, 0,  0, 1, 2, 3, 5, 6, 7, 8,
};

/* Volume envelopes (the software-envelope technique: exp-ish decays as data). */
static const int8_t v_lead[]  = { 64,62,58,54,50,48,46,46 };
static const chipseq_seq lead_vol = { v_lead, 8, 7, CHIPSEQ_SEQ_NO_RELEASE };
static const int8_t v_pluck[] = { 64,58,50,42,34,27,20,14,9,5,2,0 };
static const chipseq_seq pluck_vol = { v_pluck, 12, SEQ_ONCE };
static const int8_t v_bass[]  = { 64,54,44,36,30,26,24,24 };
static const chipseq_seq bass_vol = { v_bass, 8, 7, CHIPSEQ_SEQ_NO_RELEASE };
static const int8_t v_bell[]  = { 64,60,52,44,37,30,24,18,13,9,5,2,0 };
static const chipseq_seq bell_vol = { v_bell, 13, SEQ_ONCE };
static const int8_t v_kick[]  = { 64,50,32,16,4,0 };
static const chipseq_seq kick_vol = { v_kick, 6, SEQ_ONCE };
static const int8_t p_kick[]  = { 24,10,2,-4,-8 };
static const chipseq_seq kick_pitch = { p_kick, 5, SEQ_ONCE };
static const int8_t v_snare[] = { 64,44,28,16,8,2,0 };
static const chipseq_seq snare_vol = { v_snare, 7, SEQ_ONCE };
static const int8_t v_hat[]   = { 40,18,6,0 };
static const chipseq_seq hat_vol = { v_hat, 4, SEQ_ONCE };

/* The five-voice authored palette + the Shimmer, shared by the big beds/themes.
 * Cells reference these by index; a song's channel count is just how many are on
 * screen at once. */
enum { MI_LEAD, MI_HARM, MI_BASS, MI_KICK, MI_SNARE, MI_HAT, MI_BELL, MI_COUNT };
static const chipseq_instrument music_insts[] = {
    [MI_LEAD]  = { .name = "lead",  .wave = CHIPSEQ_WAVE_PULSE,    .duty = CHIPSEQ_DUTY_25, .vol_seq = &lead_vol  },
    [MI_HARM]  = { .name = "harm",  .wave = CHIPSEQ_WAVE_PULSE,    .duty = CHIPSEQ_DUTY_12, .vol_seq = &pluck_vol },
    [MI_BASS]  = { .name = "bass",  .wave = CHIPSEQ_WAVE_TRIANGLE, .tri_steps = 32,         .vol_seq = &bass_vol  },
    [MI_KICK]  = { .name = "kick",  .wave = CHIPSEQ_WAVE_NOISE,    .noise_mode = CHIPSEQ_NOISE_LONG,  .vol_seq = &kick_vol,  .pitch_seq = &kick_pitch },
    [MI_SNARE] = { .name = "snare", .wave = CHIPSEQ_WAVE_NOISE,    .noise_mode = CHIPSEQ_NOISE_SHORT, .vol_seq = &snare_vol },
    [MI_HAT]   = { .name = "hat",   .wave = CHIPSEQ_WAVE_NOISE,    .noise_mode = CHIPSEQ_NOISE_LONG,  .vol_seq = &hat_vol },
    [MI_BELL]  = { .name = "bell",  .wave = CHIPSEQ_WAVE_WAVETABLE, .vol_seq = &bell_vol, .wavetable = shimmer_wt },
};
#define MUSIC_INST_COUNT ((uint16_t)(sizeof music_insts / sizeof music_insts[0]))

/* =====================================================================
 *  Title theme — "Vault Reveille"  (D dorian, 132 BPM, a lone salvager's
 *  fanfare).  Motif: the Call Sign — tonic up a fourth up to the fifth
 *  (D -> G -> A) — answered by a stepwise descent, then a lift to the octave.
 *  Channels: lead / harm(a third below) / bass / bell. (audio-identity §3.1)
 * ===================================================================== */
static const chipseq_cell title_p0[] = {
/*  lead              harm             bass             bell            */
    CS_N(D,5,MI_LEAD,56), CS_N(B,4,MI_HARM,36), CS_N(D,3,MI_BASS,54), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(G,5,MI_LEAD,56), CS_N(E,5,MI_HARM,36), CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS_N(C,3,MI_BASS,50), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(A,5,MI_LEAD,58), CS_N(F,5,MI_HARM,36), CS_N(A,3,MI_BASS,50), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(A,5,MI_LEAD,46), CS__,                 CS_N(G,3,MI_BASS,48), CS_N(A,5,MI_BELL,40),
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
};
static const chipseq_cell title_p1[] = {
/*  lead              harm             bass             bell            */
    CS_N(A,5,MI_LEAD,54), CS_N(F,5,MI_HARM,34), CS_N(D,3,MI_BASS,52), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(G,5,MI_LEAD,52), CS_N(E,5,MI_HARM,34), CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(F,5,MI_LEAD,52), CS_N(D,5,MI_HARM,34), CS_N(C,3,MI_BASS,50), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(E,5,MI_LEAD,50), CS_N(C,5,MI_HARM,34), CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,56), CS_N(B,4,MI_HARM,36), CS_N(D,3,MI_BASS,54), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(D,6,MI_LEAD,50), CS__,                 CS_N(D,3,MI_BASS,46), CS_N(D,6,MI_BELL,42),
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,
};
static const chipseq_pattern title_pats[] = { { title_p0, 16 }, { title_p1, 16 } };
static const uint8_t title_order[] = { 0, 1 };
static const chipseq_song song_title = {
    .name = "vault-reveille",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = title_pats, .pattern_count = 2,
    .order = title_order, .order_length = 2,
    .loop_order = 0, .channels = 4,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(132),
};

/* =====================================================================
 *  RUST FLATS bed — "Sunward Run"  (A mixolydian, 150 BPM, swung sixteenths).
 *  Motif: an 8-bar pentatonic hook that leaps up a major sixth (A -> F#) then
 *  walks stepwise down over a I-IV-I-V vamp, call-and-response between Pulse A
 *  and Pulse B, over a full three-piece noise kit. (audio-identity §3.2)
 * ===================================================================== */
static const chipseq_cell rust_p0[] = {
/*  lead               harm              bass              kick              snare             hat              */
    CS_N(A,4,MI_LEAD,56), CS_N(A,3,MI_HARM,40), CS_N(A,2,MI_BASS,56), CS_N(C,2,MI_KICK,60), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(Fs,5,MI_LEAD,56),CS__,                 CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(Cs,5,MI_HARM,34),CS__,                 CS__,                 CS__,                 CS__,
    CS_N(E,5,MI_LEAD,52), CS__,                 CS_N(E,2,MI_BASS,52), CS_N(C,2,MI_KICK,56), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,52), CS_N(A,3,MI_HARM,34), CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(Cs,5,MI_LEAD,52),CS__,                 CS_N(D,2,MI_BASS,52), CS_N(C,2,MI_KICK,60), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(B,4,MI_LEAD,50), CS_N(Fs,3,MI_HARM,34),CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(A,4,MI_LEAD,54), CS__,                 CS_N(E,2,MI_BASS,52), CS_N(C,2,MI_KICK,56), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS_N(Cs,4,MI_HARM,34),CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
};
static const chipseq_cell rust_p1[] = {
/*  lead               harm              bass              kick              snare             hat              */
    CS_N(A,4,MI_LEAD,54), CS__,                 CS_N(A,2,MI_BASS,56), CS_N(C,2,MI_KICK,60), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS_N(A,4,MI_HARM,40), CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS_N(Cs,5,MI_HARM,40),CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(E,5,MI_HARM,40), CS__,                 CS__,                 CS__,                 CS__,
    CS_N(Fs,5,MI_LEAD,54),CS__,                 CS_N(Fs,2,MI_BASS,52),CS_N(C,2,MI_KICK,56), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(E,5,MI_LEAD,52), CS_N(Cs,5,MI_HARM,34),CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,52), CS_N(A,3,MI_HARM,34), CS_N(D,2,MI_BASS,52), CS_N(C,2,MI_KICK,60), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS_N(Cs,5,MI_LEAD,50),CS__,                 CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(E,4,MI_HARM,34), CS__,                 CS__,                 CS__,                 CS__,
    CS_N(A,4,MI_LEAD,54), CS__,                 CS_N(E,2,MI_BASS,52), CS_N(C,2,MI_KICK,56), CS__,                 CS_N(C,6,MI_HAT,34),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
    CS__,                 CS__,                 CS__,                 CS__,                 CS_N(C,4,MI_SNARE,50),CS_N(C,6,MI_HAT,30),
    CS__,                 CS__,                 CS__,                 CS__,                 CS__,                 CS__,
};
static const chipseq_pattern rust_pats[] = { { rust_p0, 16 }, { rust_p1, 16 } };
static const uint8_t rust_order[] = { 0, 1 };
static const chipseq_song song_rust_flats = {
    .name = "sunward-run",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = rust_pats, .pattern_count = 2,
    .order = rust_order, .order_length = 2,
    .loop_order = 0, .channels = 6,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(150),
};

/* =====================================================================
 *  COIL WARRENS bed — "Underhum"  (E natural minor, 112 BPM half-time, sparse and
 *  claustrophobic).  Motif: a descending minor-third pendulum on the triangle
 *  (5->3, 4->2: B->G, A->Fs) over a static E tonic drone, with isolated Pulse-B
 *  blips and a low Shimmer pad — tension without melody. (audio-identity §3.3)
 * ===================================================================== */
static const chipseq_cell coil_p0[] = {
/*  lead                harm               bass                 bell               */
    CS__,                 CS__,                CS_N(E,2,MI_BASS,54), CS_N(E,4,MI_BELL,22),
    CS__,                 CS__,                CS__,                 CS__,
    CS__,                 CS_N(B,4,MI_HARM,30),CS_N(B,2,MI_BASS,44), CS__,
    CS__,                 CS__,                CS__,                 CS__,
    CS__,                 CS__,                CS_N(G,2,MI_BASS,50), CS__,
    CS__,                 CS__,                CS__,                 CS__,
    CS__,                 CS_N(G,4,MI_HARM,28),CS__,                 CS__,
    CS__,                 CS__,                CS__,                 CS__,
    CS__,                 CS__,                CS_N(A,2,MI_BASS,50), CS_N(E,5,MI_BELL,18),
    CS__,                 CS__,                CS__,                 CS__,
    CS__,                 CS_N(Fs,4,MI_HARM,28),CS_N(Fs,2,MI_BASS,44),CS__,
    CS__,                 CS__,                CS__,                 CS__,
    CS_N(E,5,MI_LEAD,40), CS__,                CS_N(E,2,MI_BASS,50), CS__,
    CS__,                 CS__,                CS__,                 CS__,
    CS__,                 CS_N(B,4,MI_HARM,26),CS__,                 CS__,
    CS__,                 CS__,                CS__,                 CS__,
};
static const chipseq_pattern coil_pats[] = { { coil_p0, 16 } };
static const uint8_t coil_order[] = { 0 };
static const chipseq_song song_coil_warrens = {
    .name = "underhum",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = coil_pats, .pattern_count = 1,
    .order = coil_order, .order_length = 1,
    .loop_order = 0, .channels = 4,
    .rows_per_beat = 4, .ticks_per_row = 8, .bpm_q8 = CHIPSEQ_BPM(112),
};

/* =====================================================================
 *  NULL TIDE bed — "Driftsong"  (G major, 100 BPM in a lilting 6/8, buoyant).
 *  Motif: a floating triad arpeggio that rises then falls back like buoyancy
 *  (1-3-5-8-5-3: G-B-D-G-D-B) over I-vi-IV-V, a Shimmer bell on phrase ends.
 *  (audio-identity §3.4)
 * ===================================================================== */
static const chipseq_cell tide_p0[] = {
/*  lead                harm               bass                 bell               */
    CS_N(G,4,MI_LEAD,46), CS__,                CS_N(G,2,MI_BASS,50), CS__,
    CS_N(B,4,MI_LEAD,42), CS__,                CS__,                 CS__,
    CS_N(D,5,MI_LEAD,42), CS_N(G,3,MI_HARM,26),CS__,                 CS__,
    CS_N(G,5,MI_LEAD,46), CS__,                CS_N(E,2,MI_BASS,46), CS_N(G,5,MI_BELL,26),
    CS_N(D,5,MI_LEAD,40), CS__,                CS__,                 CS__,
    CS_N(B,4,MI_LEAD,40), CS_N(E,3,MI_HARM,24),CS__,                 CS__,
    CS_N(C,5,MI_LEAD,42), CS__,                CS_N(C,2,MI_BASS,48), CS__,
    CS_N(E,5,MI_LEAD,42), CS__,                CS__,                 CS_N(E,5,MI_BELL,24),
    CS_N(D,5,MI_LEAD,44), CS_N(A,3,MI_HARM,24),CS_N(D,2,MI_BASS,48), CS__,
    CS_N(B,4,MI_LEAD,40), CS__,                CS__,                 CS__,
    CS_N(A,4,MI_LEAD,40), CS__,                CS__,                 CS__,
    CS_N(D,5,MI_LEAD,44), CS__,                CS_N(D,2,MI_BASS,44), CS_N(D,6,MI_BELL,22),
};
static const chipseq_pattern tide_pats[] = { { tide_p0, 12 } };
static const uint8_t tide_order[] = { 0 };
static const chipseq_song song_null_tide = {
    .name = "driftsong",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = tide_pats, .pattern_count = 1,
    .order = tide_order, .order_length = 1,
    .loop_order = 0, .channels = 4,
    .rows_per_beat = 3, .ticks_per_row = 8, .bpm_q8 = CHIPSEQ_BPM(100),
};

/* =====================================================================
 *  RAIL SPIRES bed — "Skyrail Sprint"  (B major, 160 BPM, springy swung sixteenths).
 *  Motif: an arpeggio that climbs in fourths then skips back down a rail, Pulse A
 *  answered a beat later by its Pulse-B echo over a I-V-vi-IV vamp, a bell pinged
 *  at the top of each phrase like a ledge cleared. (audio-identity §3.5)
 * ===================================================================== */
static const chipseq_cell rail_p0[] = {
/*  lead                harm(echo)         bass                 kick                 hat                */
    CS_N(B,4,MI_LEAD,52), CS__,                CS_N(B,2,MI_BASS,52), CS_N(C,2,MI_KICK,56), CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(B,4,MI_HARM,30),CS__,                 CS__,                 CS__,
    CS_N(E,5,MI_LEAD,50), CS__,                CS__,                 CS__,                 CS_N(C,6,MI_HAT,26),
    CS__,                 CS_N(E,5,MI_HARM,28),CS__,                 CS__,                 CS__,
    CS_N(Fs,5,MI_LEAD,52),CS__,                CS_N(Fs,2,MI_BASS,50),CS_N(C,2,MI_KICK,52), CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(Fs,5,MI_HARM,30),CS__,                CS_N(C,4,MI_SNARE,40),CS__,
    CS_N(B,5,MI_LEAD,54), CS__,                CS__,                 CS__,                 CS_N(C,6,MI_HAT,26),
    CS__,                 CS_N(B,5,MI_HARM,30),CS__,                 CS__,                 CS_N(B,5,MI_BELL,30),
    CS_N(Gs,5,MI_LEAD,50),CS__,                CS_N(Gs,2,MI_BASS,50),CS_N(C,2,MI_KICK,56), CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(Gs,5,MI_HARM,28),CS__,                CS__,                 CS__,
    CS_N(E,5,MI_LEAD,48), CS__,                CS_N(E,2,MI_BASS,48), CS__,                 CS_N(C,6,MI_HAT,26),
    CS__,                 CS_N(E,5,MI_HARM,28),CS__,                 CS_N(C,4,MI_SNARE,40),CS__,
    CS_N(Fs,5,MI_LEAD,50),CS__,                CS_N(Fs,2,MI_BASS,50),CS_N(C,2,MI_KICK,52), CS_N(C,6,MI_HAT,30),
    CS__,                 CS_N(Fs,5,MI_HARM,28),CS__,                CS__,                 CS__,
    CS_N(B,5,MI_LEAD,52), CS__,                CS_N(B,2,MI_BASS,52), CS__,                 CS_N(C,6,MI_HAT,26),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
};
static const chipseq_pattern rail_pats[] = { { rail_p0, 16 } };
static const uint8_t rail_order[] = { 0 };
static const chipseq_song song_rail_spires = {
    .name = "skyrail-sprint",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = rail_pats, .pattern_count = 1,
    .order = rail_order, .order_length = 1,
    .loop_order = 0, .channels = 5,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(160),
};

/* =====================================================================
 *  THE CINDERWORKS bed — "Forgelight"  (F minor with a bluesy b5 ember note,
 *  130 BPM, a hammer-and-bellows groove).  Motif: a call-and-response between an
 *  anvil clang (SHORT-mode snare on the back-beat) and a smoky lead that curls up
 *  to and bends around the b5 (Cb/B) before settling, over a slow i-iv vamp with a
 *  breathing triangle bellows bass. (audio-identity §3.6)
 * ===================================================================== */
static const chipseq_cell cinder_p0[] = {
/*  lead                harm(sparks)       bass(bellows)        snare(anvil)         kick               */
    CS_N(F,4,MI_LEAD,50), CS__,                CS_N(F,2,MI_BASS,54), CS__,                 CS_N(C,2,MI_KICK,54),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
    CS_N(Gs,4,MI_LEAD,46),CS__,                CS__,                 CS_N(C,4,MI_SNARE,52),CS__,
    CS__,                 CS_N(C,5,MI_HARM,28),CS__,                 CS__,                 CS__,
    CS_N(B,4,MI_LEAD,48), CS__,                CS_N(F,2,MI_BASS,44), CS__,                 CS_N(C,2,MI_KICK,50),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
    CS_N(C,5,MI_LEAD,46), CS__,                CS__,                 CS_N(C,4,MI_SNARE,52),CS__,
    CS__,                 CS_N(Gs,4,MI_HARM,26),CS__,                CS__,                 CS__,
    CS_N(C,5,MI_LEAD,48), CS__,                CS_N(As,1,MI_BASS,52),CS__,                 CS_N(C,2,MI_KICK,54),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
    CS_N(B,4,MI_LEAD,44), CS__,                CS__,                 CS_N(C,4,MI_SNARE,52),CS__,
    CS__,                 CS_N(F,5,MI_HARM,26),CS__,                 CS__,                 CS__,
    CS_N(Gs,4,MI_LEAD,46),CS__,                CS_N(As,1,MI_BASS,44),CS__,                 CS_N(C,2,MI_KICK,50),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
    CS_N(F,4,MI_LEAD,50), CS__,                CS_N(F,2,MI_BASS,50), CS_N(C,4,MI_SNARE,52),CS__,
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
};
static const chipseq_pattern cinder_pats[] = { { cinder_p0, 16 } };
static const uint8_t cinder_order[] = { 0 };
static const chipseq_song song_cinderworks = {
    .name = "forgelight",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = cinder_pats, .pattern_count = 1,
    .order = cinder_order, .order_length = 1,
    .loop_order = 0, .channels = 5,
    .rows_per_beat = 4, .ticks_per_row = 7, .bpm_q8 = CHIPSEQ_BPM(130),
};

/* =====================================================================
 *  DROWNED CELLS bed — "Undertow"  (Bb minor, slow 6/8 at 80 BPM, oppressive).
 *  Motif: a sinking minor arpeggio — the inversion of Driftsong's rise — 8-5-3-1
 *  (Bb-F-Db-Bb) pulled a step below the tonic by the current, over a i-bVI-iv vamp
 *  with a cold, front-of-mix Shimmer pressure pad. (audio-identity §3.7)
 * ===================================================================== */
static const chipseq_cell drown_p0[] = {
/*  lead                harm(undertow)     bass                 bell(pad)          */
    CS_N(As,4,MI_LEAD,36),CS__,                CS_N(As,1,MI_BASS,52),CS_N(As,4,MI_BELL,30),
    CS_N(F,4,MI_LEAD,32), CS_N(Cs,4,MI_HARM,22),CS__,                CS__,
    CS_N(Cs,4,MI_LEAD,32),CS__,                CS__,                 CS__,
    CS_N(As,3,MI_LEAD,34),CS_N(F,3,MI_HARM,22),CS_N(Gs,1,MI_BASS,48),CS__,
    CS_N(Gs,3,MI_LEAD,30),CS__,                CS__,                 CS_N(F,4,MI_BELL,26),
    CS__,                 CS_N(Cs,4,MI_HARM,20),CS__,                CS__,
    CS_N(Ds,4,MI_LEAD,32),CS__,                CS_N(Ds,2,MI_BASS,46),CS__,
    CS_N(As,3,MI_LEAD,32),CS_N(Gs,3,MI_HARM,20),CS__,                CS__,
    CS_N(F,3,MI_LEAD,30), CS__,                CS_N(As,1,MI_BASS,50),CS_N(Cs,5,MI_BELL,26),
    CS__,                 CS_N(F,3,MI_HARM,20),CS__,                 CS__,
    CS_N(Gs,3,MI_LEAD,28),CS__,                CS__,                 CS__,
    CS_N(As,3,MI_LEAD,34),CS__,                CS_N(As,1,MI_BASS,44),CS__,
};
static const chipseq_pattern drown_pats[] = { { drown_p0, 12 } };
static const uint8_t drown_order[] = { 0 };
static const chipseq_song song_drowned_cells = {
    .name = "undertow",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = drown_pats, .pattern_count = 1,
    .order = drown_order, .order_length = 1,
    .loop_order = 0, .channels = 4,
    .rows_per_beat = 3, .ticks_per_row = 9, .bpm_q8 = CHIPSEQ_BPM(80),
};

/* =====================================================================
 *  EMBER CONDUITS bed — "Slagworks"  (D phrygian-dominant, 146 BPM, driving with a
 *  heavy back-beat).  Motif: a syncopated riff that circles the phrygian b2 (Eb)
 *  and snaps back to the tonic, punctuated every few bars by a Pulse-B Machine-
 *  Interval stab; a pumping eighth-note bass under a sizzling hat. (audio-identity §3.8)
 * ===================================================================== */
static const chipseq_cell ember_p0[] = {
/*  lead                harm(stab)         bass                 kick                 snare                hat                */
    CS_N(D,5,MI_LEAD,52), CS__,                CS_N(D,2,MI_BASS,54), CS_N(C,2,MI_KICK,56), CS__,                 CS_N(C,6,MI_HAT,32),
    CS_N(Ds,5,MI_LEAD,46),CS__,                CS_N(D,2,MI_BASS,40), CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,48), CS__,                CS_N(D,2,MI_BASS,44), CS__,                 CS_N(C,4,MI_SNARE,48),CS_N(C,6,MI_HAT,28),
    CS_N(A,4,MI_LEAD,44), CS__,                CS_N(D,2,MI_BASS,40), CS__,                 CS__,                 CS__,
    CS_N(Fs,5,MI_LEAD,50),CS_N(Ds,4,MI_HARM,44),CS_N(A,1,MI_BASS,52),CS_N(C,2,MI_KICK,52), CS__,                 CS_N(C,6,MI_HAT,32),
    CS__,                 CS__,                CS_N(A,1,MI_BASS,40), CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,48), CS__,                CS_N(As,1,MI_BASS,48),CS__,                 CS_N(C,4,MI_SNARE,48),CS_N(C,6,MI_HAT,28),
    CS_N(Ds,5,MI_LEAD,44),CS__,                CS_N(As,1,MI_BASS,40),CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,52), CS__,                CS_N(D,2,MI_BASS,54), CS_N(C,2,MI_KICK,56), CS__,                 CS_N(C,6,MI_HAT,32),
    CS_N(F,5,MI_LEAD,44), CS__,                CS_N(D,2,MI_BASS,40), CS__,                 CS__,                 CS__,
    CS_N(Ds,5,MI_LEAD,46),CS_N(Ds,4,MI_HARM,44),CS_N(D,2,MI_BASS,44),CS__,                 CS_N(C,4,MI_SNARE,48),CS_N(C,6,MI_HAT,28),
    CS_N(D,5,MI_LEAD,50), CS__,                CS_N(D,2,MI_BASS,40), CS__,                 CS__,                 CS__,
    CS_N(A,4,MI_LEAD,44), CS__,                CS_N(A,1,MI_BASS,50), CS_N(C,2,MI_KICK,52), CS__,                 CS_N(C,6,MI_HAT,32),
    CS__,                 CS__,                CS_N(A,1,MI_BASS,40), CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,52), CS__,                CS_N(D,2,MI_BASS,52), CS__,                 CS_N(C,4,MI_SNARE,48),CS_N(C,6,MI_HAT,28),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,                 CS__,
};
static const chipseq_pattern ember_pats[] = { { ember_p0, 16 } };
static const uint8_t ember_order[] = { 0 };
static const chipseq_song song_ember_conduits = {
    .name = "slagworks",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = ember_pats, .pattern_count = 1,
    .order = ember_order, .order_length = 1,
    .loop_order = 0, .channels = 6,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(146),
};

/* =====================================================================
 *  THE WARDEN VAULT bed — "Ironworks"  (C minor with a phrygian b2, 140 BPM,
 *  straight sixteenths, mechanical).  Motif: a chromatic four-note descent using
 *  the phrygian b2 (b2-1-7-1: Db-C-B-C) over a held C tonic pedal, a Pulse-B
 *  dissonant stab each pass; relentless eighth-note bass and marching kit.
 *  (audio-identity §3.9)
 * ===================================================================== */
static const chipseq_cell iron_p0[] = {
/*  lead                harm(pedal/stab)   bass                 kick                 snare              */
    CS_N(Cs,5,MI_LEAD,50),CS_N(C,4,MI_HARM,30),CS_N(C,2,MI_BASS,54), CS_N(C,2,MI_KICK,56), CS__,
    CS__,                 CS__,                CS_N(C,2,MI_BASS,40), CS__,                 CS__,
    CS_N(C,5,MI_LEAD,48), CS__,                CS_N(C,2,MI_BASS,44), CS__,                 CS_N(C,4,MI_SNARE,46),
    CS__,                 CS__,                CS_N(C,2,MI_BASS,40), CS__,                 CS__,
    CS_N(B,4,MI_LEAD,48), CS_N(C,4,MI_HARM,28),CS_N(C,2,MI_BASS,50), CS_N(C,2,MI_KICK,52), CS__,
    CS__,                 CS__,                CS_N(C,2,MI_BASS,40), CS__,                 CS__,
    CS_N(C,5,MI_LEAD,50), CS__,                CS_N(C,2,MI_BASS,44), CS__,                 CS_N(C,4,MI_SNARE,46),
    CS__,                 CS_N(Fs,4,MI_HARM,34),CS_N(C,2,MI_BASS,40),CS__,                 CS__,
    CS_N(Cs,5,MI_LEAD,50),CS_N(C,4,MI_HARM,30),CS_N(Gs,1,MI_BASS,54),CS_N(C,2,MI_KICK,56), CS__,
    CS__,                 CS__,                CS_N(Gs,1,MI_BASS,40),CS__,                 CS__,
    CS_N(C,5,MI_LEAD,48), CS__,                CS_N(Gs,1,MI_BASS,44),CS__,                 CS_N(C,4,MI_SNARE,46),
    CS__,                 CS__,                CS_N(Gs,1,MI_BASS,40),CS__,                 CS__,
    CS_N(B,4,MI_LEAD,48), CS_N(C,4,MI_HARM,28),CS_N(As,1,MI_BASS,52),CS_N(C,2,MI_KICK,52), CS__,
    CS__,                 CS__,                CS_N(As,1,MI_BASS,40),CS__,                 CS__,
    CS_N(C,5,MI_LEAD,52), CS_N(Fs,4,MI_HARM,36),CS_N(C,2,MI_BASS,50),CS__,                 CS_N(C,4,MI_SNARE,46),
    CS__,                 CS__,                CS__,                 CS__,                 CS__,
};
static const chipseq_pattern iron_pats[] = { { iron_p0, 16 } };
static const uint8_t iron_order[] = { 0 };
static const chipseq_song song_warden_vault = {
    .name = "ironworks",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = iron_pats, .pattern_count = 1,
    .order = iron_order, .order_length = 1,
    .loop_order = 0, .channels = 5,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(140),
};

/* =====================================================================
 *  Boss theme — "The Warden Machine"  (B minor with a locrian tritone, 152 BPM,
 *  ostinato-driven dread).  Motif: a two-chord tension oscillation (tonic vs the
 *  tritone F) under a rising alarm figure on Pulse A that ratchets up a semitone
 *  each cycle, over a relentless low triangle ostinato. (audio-identity §3.14)
 * ===================================================================== */
static const chipseq_cell boss_p0[] = {
/*  lead                harm(tritone stab)  bass              snare             kick            */
    CS_N(Fs,5,MI_LEAD,54), CS__,                CS_N(B,2,MI_BASS,56), CS__,                 CS_N(C,2,MI_KICK,58),
    CS__,                  CS__,                CS_N(B,2,MI_BASS,44), CS__,                 CS__,
    CS_N(G,5,MI_LEAD,52),  CS_N(F,4,MI_HARM,40),CS_N(B,2,MI_BASS,50), CS_N(C,4,MI_SNARE,46),CS__,
    CS__,                  CS__,                CS_N(B,2,MI_BASS,44), CS__,                 CS__,
    CS_N(Fs,5,MI_LEAD,52), CS__,                CS_N(Cs,3,MI_BASS,50),CS__,                 CS_N(C,2,MI_KICK,56),
    CS__,                  CS__,                CS_N(Cs,3,MI_BASS,44),CS__,                 CS__,
    CS_N(As,5,MI_LEAD,52), CS_N(F,4,MI_HARM,40),CS_N(B,2,MI_BASS,50), CS_N(C,4,MI_SNARE,46),CS__,
    CS__,                  CS__,                CS_N(B,2,MI_BASS,44), CS__,                 CS__,
    CS_N(B,5,MI_LEAD,54),  CS__,                CS_N(B,2,MI_BASS,56), CS__,                 CS_N(C,2,MI_KICK,58),
    CS__,                  CS__,                CS_N(B,2,MI_BASS,44), CS__,                 CS__,
    CS_N(C,6,MI_LEAD,52),  CS_N(F,4,MI_HARM,40),CS_N(D,3,MI_BASS,50), CS_N(C,4,MI_SNARE,46),CS__,
    CS__,                  CS__,                CS_N(D,3,MI_BASS,44), CS__,                 CS__,
    CS_N(B,5,MI_LEAD,52),  CS__,                CS_N(B,2,MI_BASS,50), CS__,                 CS_N(C,2,MI_KICK,56),
    CS__,                  CS__,                CS_N(B,2,MI_BASS,44), CS__,                 CS__,
    CS_N(As,5,MI_LEAD,52), CS_N(F,4,MI_HARM,40),CS_N(Fs,2,MI_BASS,50),CS_N(C,4,MI_SNARE,46),CS__,
    CS__,                  CS__,                CS_N(Fs,2,MI_BASS,44),CS__,                 CS__,
};
static const chipseq_pattern boss_pats[] = { { boss_p0, 16 } };
static const uint8_t boss_order[] = { 0 };
static const chipseq_song song_boss = {
    .name = "the-warden-machine",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = boss_pats, .pattern_count = 1,
    .order = boss_order, .order_length = 1,
    .loop_order = 0, .channels = 5,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(152),
};

/* =====================================================================
 *  Level-clear sting — "Vault Sealed"  (biome tonic resolving to the major, a
 *  rising cadential flourish).  Motif: a quoted fragment of the Call Sign (the
 *  fourth->fifth climb, A -> D -> E) capped by an authentic-cadence resolution
 *  to a major triad stab, with a bell ringing the last chord. (audio-identity §3.12)
 * ===================================================================== */
static const chipseq_cell clear_p0[] = {
/*  lead              harm(3rd below)  bass             bell            */
    CS_N(A,4,MI_LEAD,54), CS_N(Fs,4,MI_HARM,40),CS_N(A,2,MI_BASS,54), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(D,5,MI_LEAD,54), CS_N(B,4,MI_HARM,40), CS_N(D,2,MI_BASS,52), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(E,5,MI_LEAD,56), CS_N(Cs,5,MI_HARM,42),CS_N(E,2,MI_BASS,52), CS__,
    CS__,                 CS__,                 CS__,                 CS__,
    CS_N(A,5,MI_LEAD,60), CS_N(Cs,5,MI_HARM,46),CS_N(A,2,MI_BASS,56), CS_N(A,5,MI_BELL,46),
    CS__,                 CS__,                 CS__,                 CS__,
};
static const chipseq_pattern clear_pats[] = { { clear_p0, 8 } };
static const uint8_t clear_order[] = { 0 };
static const chipseq_song song_clear = {
    .name = "vault-sealed",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = clear_pats, .pattern_count = 1,
    .order = clear_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 4,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(140),
};

/* =====================================================================
 *  Game-over sting — "Salvage Lost"  (parallel minor, slow and sinking).  Motif:
 *  an inversion of the Call Sign — the lead droops chromatically downward while
 *  the triangle settles onto a low tonic with a ritard, a single soft noise thud
 *  closing it; deflation, defeat, but dignified. (audio-identity §3.13)
 * ===================================================================== */
static const chipseq_cell over_p0[] = {
/*  lead               bass              snare           */
    CS_N(A,4,MI_LEAD,52), CS_N(A,2,MI_BASS,50), CS__,
    CS_N(Gs,4,MI_LEAD,48),CS__,                 CS__,
    CS_N(G,4,MI_LEAD,46), CS__,                 CS__,
    CS_N(Fs,4,MI_LEAD,44),CS_N(E,2,MI_BASS,48), CS__,
    CS_N(F,4,MI_LEAD,42), CS__,                 CS__,
    CS_N(E,4,MI_LEAD,40), CS__,                 CS__,
    CS_N(D,4,MI_LEAD,44), CS_N(A,1,MI_BASS,50), CS_N(C,3,MI_SNARE,40),
    CS__,                 CS__,                 CS__,
};
static const chipseq_pattern over_pats[] = { { over_p0, 8 } };
static const uint8_t over_order[] = { 0 };
static const chipseq_song song_gameover = {
    .name = "salvage-lost",
    .instruments = music_insts, .instrument_count = MUSIC_INST_COUNT,
    .patterns = over_pats, .pattern_count = 1,
    .order = over_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 3,
    .rows_per_beat = 2, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(80),
};

static const chipseq_song *const music_table[MUS_COUNT] = {
    [MUS_TITLE]         = &song_title,
    [MUS_RUST_FLATS]    = &song_rust_flats,
    [MUS_COIL_WARRENS]  = &song_coil_warrens,
    [MUS_NULL_TIDE]     = &song_null_tide,
    [MUS_RAIL_SPIRES]   = &song_rail_spires,
    [MUS_CINDERWORKS]   = &song_cinderworks,
    [MUS_DROWNED_CELLS] = &song_drowned_cells,
    [MUS_EMBER_CONDUITS]= &song_ember_conduits,
    [MUS_WARDEN_VAULT]  = &song_warden_vault,
    [MUS_BOSS]          = &song_boss,
    [MUS_CLEAR]         = &song_clear,
    [MUS_GAMEOVER]      = &song_gameover,
};

/* =====================================================================
 *  Sound effects — each a 1/2-channel chip-sequencer song synthesised by
 *  TECHNIQUE (audio-identity §4): voice + envelope step table + optional pitch
 *  sweep + duration.  No samples; all parameter choices are original.
 * ===================================================================== */

/* --- Jump: Pulse A, a fast RISING chirp, duty brightening 25% -> 12.5%. ----- */
static const int8_t sj_vol[]  = { 52,60,58,52,44,36,28,20,12,5,0 };
static const chipseq_seq sj_vol_s = { sj_vol, 11, SEQ_ONCE };
static const int8_t sj_pit[]  = { 0,20,44,70,96,112,112 };          /* glide up ~a fifth then hold */
static const chipseq_seq sj_pit_s = { sj_pit, 7, SEQ_ONCE };
static const int8_t sj_duty[] = { 16,16,12,8 };                     /* 25% -> 12.5% */
static const chipseq_seq sj_duty_s = { sj_duty, 4, SEQ_ONCE };
static const chipseq_instrument sj_inst[] = {
    { .name = "jump", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_25,
      .vol_seq = &sj_vol_s, .pitch_seq = &sj_pit_s, .duty_seq = &sj_duty_s },
};
static const chipseq_cell sj_cells[] = { CS_N(A,4,0,60), CS__, CS__ };
static const chipseq_pattern sj_pats[] = { { sj_cells, 3 } };
static const uint8_t one_order[] = { 0 };
static const chipseq_song song_jump = {
    .name = "sfx-jump", .instruments = sj_inst, .instrument_count = 1,
    .patterns = sj_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 4, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Land: Noise (dull LONG thud) + a low Triangle tick. -------------------- */
static const int8_t sland_nv[] = { 58,38,20,8,2,0 };
static const chipseq_seq sland_nv_s = { sland_nv, 6, SEQ_ONCE };
static const int8_t sland_tv[] = { 62,44,26,12,4,0 };
static const chipseq_seq sland_tv_s = { sland_tv, 6, SEQ_ONCE };
static const chipseq_instrument sland_inst[] = {
    { .name = "thud", .wave = CHIPSEQ_WAVE_NOISE, .noise_mode = CHIPSEQ_NOISE_LONG, .vol_seq = &sland_nv_s },
    { .name = "tick", .wave = CHIPSEQ_WAVE_TRIANGLE, .tri_steps = 32, .vol_seq = &sland_tv_s },
};
static const chipseq_cell sland_cells[] = {
    CS_N(C,3,0,62), CS_N(C,2,1,62),
    CS__,           CS__,
};
static const chipseq_pattern sland_pats[] = { { sland_cells, 2 } };
static const chipseq_song song_land = {
    .name = "sfx-land", .instruments = sland_inst, .instrument_count = 2,
    .patterns = sland_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 2,
    .rows_per_beat = 4, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Stomp: a gapped-tone punch — Pulse B alternating full/zero volume over a
 *     short LONG-mode noise transient, with a mid pitch drop for the squash. --- */
static const int8_t sst_nv[] = { 56,30,12,2,0 };
static const chipseq_seq sst_nv_s = { sst_nv, 5, SEQ_ONCE };
static const int8_t sst_pv[] = { 64,0,60,0,48,0,32,0,16,0 };        /* the gapped tone */
static const chipseq_seq sst_pv_s = { sst_pv, 10, SEQ_ONCE };
static const int8_t sst_pp[] = { 0,0,0,0,-24,-40,-56 };             /* squash pitch drop */
static const chipseq_seq sst_pp_s = { sst_pp, 7, SEQ_ONCE };
static const chipseq_instrument sst_inst[] = {
    { .name = "punch", .wave = CHIPSEQ_WAVE_NOISE, .noise_mode = CHIPSEQ_NOISE_LONG, .vol_seq = &sst_nv_s },
    { .name = "gap",   .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_50, .vol_seq = &sst_pv_s, .pitch_seq = &sst_pp_s },
};
static const chipseq_cell sst_cells[] = {
    CS_N(C,3,0,60), CS_N(C,4,1,56),
    CS__,           CS__,
    CS__,           CS__,
};
static const chipseq_pattern sst_pats[] = { { sst_cells, 3 } };
static const chipseq_song song_stomp = {
    .name = "sfx-stomp", .instruments = sst_inst, .instrument_count = 2,
    .patterns = sst_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 2,
    .rows_per_beat = 4, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Shell-kick: a metallic descending clang (Noise SHORT + a falling pitch)
 *     over a thin Pulse ring that falls with it, so the kick reads in the mix. --- */
static const int8_t ssk_v[] = { 60,42,26,14,6,0 };
static const chipseq_seq ssk_v_s = { ssk_v, 6, SEQ_ONCE };
static const int8_t ssk_p[] = { 0,-16,-34,-54,-74 };
static const chipseq_seq ssk_p_s = { ssk_p, 5, SEQ_ONCE };
static const int8_t ssk_rv[] = { 58,50,40,30,22,14,8,3,0 };
static const chipseq_seq ssk_rv_s = { ssk_rv, 9, SEQ_ONCE };
static const int8_t ssk_rp[] = { 0,-6,-12,-18,-24,-30,-36 };
static const chipseq_seq ssk_rp_s = { ssk_rp, 7, SEQ_ONCE };
static const chipseq_instrument ssk_inst[] = {
    { .name = "clang", .wave = CHIPSEQ_WAVE_NOISE, .noise_mode = CHIPSEQ_NOISE_SHORT,
      .vol_seq = &ssk_v_s, .pitch_seq = &ssk_p_s },
    { .name = "ring", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_12,
      .vol_seq = &ssk_rv_s, .pitch_seq = &ssk_rp_s },
};
static const chipseq_cell ssk_cells[] = {
    CS_N(C,4,0,60), CS_N(E,5,1,56),
    CS__,           CS__,
};
static const chipseq_pattern ssk_pats[] = { { ssk_cells, 2 } };
static const chipseq_song song_shell_kick = {
    .name = "sfx-shell-kick", .instruments = ssk_inst, .instrument_count = 2,
    .patterns = ssk_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 2,
    .rows_per_beat = 4, .ticks_per_row = 5, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Phase-bolt: Pulse B, thin duty, a short DOWNWARD sweep. ---------------- */
static const int8_t spb_v[] = { 52,44,32,20,8,0 };
static const chipseq_seq spb_v_s = { spb_v, 6, SEQ_ONCE };
static const int8_t spb_p[] = { 0,-24,-50,-78,-108 };
static const chipseq_seq spb_p_s = { spb_p, 5, SEQ_ONCE };
static const chipseq_instrument spb_inst[] = {
    { .name = "bolt", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_12,
      .vol_seq = &spb_v_s, .pitch_seq = &spb_p_s },
};
static const chipseq_cell spb_cells[] = { CS_N(A,4,0,54), CS__ };
static const chipseq_pattern spb_pats[] = { { spb_cells, 2 } };
static const chipseq_song song_phase_bolt = {
    .name = "sfx-phase-bolt", .instruments = spb_inst, .instrument_count = 1,
    .patterns = spb_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 4, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Power-up: Pulse A, a table-stepped RISING pentatonic climb. ------------ */
static const int8_t spu_v[] = { 64,60,56,54,54 };
static const chipseq_seq spu_v_s = { spu_v, 5, 4, CHIPSEQ_SEQ_NO_RELEASE };
static const chipseq_instrument spu_inst[] = {
    { .name = "powerup", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_25, .vol_seq = &spu_v_s },
};
static const chipseq_cell spu_cells[] = {
    CS_N(C,5,0,54), CS_N(D,5,0,54), CS_N(E,5,0,54),
    CS_N(G,5,0,56), CS_N(A,5,0,56), CS_N(C,6,0,60),
};
static const chipseq_pattern spu_pats[] = { { spu_cells, 6 } };
static const chipseq_song song_power_up = {
    .name = "sfx-power-up", .instruments = spu_inst, .instrument_count = 1,
    .patterns = spu_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 8, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(150),
};

/* --- Hurt: Pulse B, a STUTTERING descending tone (gapped vol + falling pitch). --- */
static const int8_t shu_v[] = { 56,0,50,0,44,0,36,0,28,0,20,0,12,0,4,0 };
static const chipseq_seq shu_v_s = { shu_v, 16, SEQ_ONCE };
static const int8_t shu_p[] = { 0,-10,-24,-38,-52,-66,-80,-94,-108,-120 };
static const chipseq_seq shu_p_s = { shu_p, 10, SEQ_ONCE };
static const chipseq_instrument shu_inst[] = {
    { .name = "hurt", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_12,
      .vol_seq = &shu_v_s, .pitch_seq = &shu_p_s },
};
static const chipseq_cell shu_cells[] = { CS_N(E,5,0,56), CS__, CS__ };
static const chipseq_pattern shu_pats[] = { { shu_cells, 3 } };
static const chipseq_song song_hurt = {
    .name = "sfx-hurt", .instruments = shu_inst, .instrument_count = 1,
    .patterns = shu_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Pickup: Pulse A, a quick 3-note ascending arpeggio. -------------------- */
static const chipseq_instrument spk_inst[] = {
    { .name = "pickup", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_25, .vol_seq = &pluck_vol },
};
static const chipseq_cell spk_cells[] = { CS_N(C,5,0,54), CS_N(E,5,0,54), CS_N(A,5,0,58) };
static const chipseq_pattern spk_pats[] = { { spk_cells, 3 } };
static const chipseq_song song_pickup = {
    .name = "sfx-pickup", .instruments = spk_inst, .instrument_count = 1,
    .patterns = spk_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 8, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(150),
};

/* --- Extra life: Pulse A, a six-note rising jingle resolving up an octave. --- */
static const int8_t sxl_v[] = { 64,60,54,50,50 };
static const chipseq_seq sxl_v_s = { sxl_v, 5, 4, CHIPSEQ_SEQ_NO_RELEASE };
static const chipseq_instrument sxl_inst[] = {
    { .name = "extra-life", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_50, .vol_seq = &sxl_v_s },
};
static const chipseq_cell sxl_cells[] = {
    CS_N(C,5,0,56), CS_N(E,5,0,56), CS_N(G,5,0,56),
    CS_N(C,6,0,58), CS_N(E,6,0,58), CS_N(G,6,0,60),
};
static const chipseq_pattern sxl_pats[] = { { sxl_cells, 6 } };
static const chipseq_song song_extra_life = {
    .name = "sfx-extra-life", .instruments = sxl_inst, .instrument_count = 1,
    .patterns = sxl_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 8, .ticks_per_row = 4, .bpm_q8 = CHIPSEQ_BPM(140),
};

/* --- Exit-open: Pulse A, a long continuous UPWARD sweep (~1 s), via PORTA_UP. --- */
static const int8_t sxo_v[] = { 36,48,56,60,62,62 };
static const chipseq_seq sxo_v_s = { sxo_v, 6, 5, CHIPSEQ_SEQ_NO_RELEASE };
static const chipseq_instrument sxo_inst[] = {
    { .name = "exit-open", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_25, .vol_seq = &sxo_v_s },
};
static const chipseq_cell sxo_cells[] = {
    CS_NF(C,4,0,58, PORTA_UP,5),
    CS_FX(PORTA_UP,5), CS_FX(PORTA_UP,5), CS_FX(PORTA_UP,5),
    CS_FX(PORTA_UP,5), CS_FX(PORTA_UP,5), CS_FX(PORTA_UP,5), CS_FX(PORTA_UP,5),
};
static const chipseq_pattern sxo_pats[] = { { sxo_cells, 8 } };
static const chipseq_song song_exit_open = {
    .name = "sfx-exit-open", .instruments = sxo_inst, .instrument_count = 1,
    .patterns = sxo_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 4, .ticks_per_row = 8, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Boss-hit: a low two-stage DOWNWARD blast — Pulse B (two-stage pitch) with
 *     a SHORT-mode noise crack on the impact frame. --------------------------- */
static const int8_t sbh_v[]  = { 56,50,44,38,30,22,14,6,0 };
static const chipseq_seq sbh_v_s = { sbh_v, 9, SEQ_ONCE };
static const int8_t sbh_p[]  = { 0,-14,-28,-42,-84,-96,-108,-120 };  /* first sweep, then a lower stage */
static const chipseq_seq sbh_p_s = { sbh_p, 8, SEQ_ONCE };
static const int8_t sbh_nv[] = { 60,26,6,0 };
static const chipseq_seq sbh_nv_s = { sbh_nv, 4, SEQ_ONCE };
static const chipseq_instrument sbh_inst[] = {
    { .name = "blast", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_12,
      .vol_seq = &sbh_v_s, .pitch_seq = &sbh_p_s },
    { .name = "crack", .wave = CHIPSEQ_WAVE_NOISE, .noise_mode = CHIPSEQ_NOISE_SHORT, .vol_seq = &sbh_nv_s },
};
static const chipseq_cell sbh_cells[] = {
    CS_N(A,3,0,58), CS_N(C,4,1,60),
    CS__,           CS__,
    CS__,           CS__,
};
static const chipseq_pattern sbh_pats[] = { { sbh_cells, 3 } };
static const chipseq_song song_boss_hit = {
    .name = "sfx-boss-hit", .instruments = sbh_inst, .instrument_count = 2,
    .patterns = sbh_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 2,
    .rows_per_beat = 4, .ticks_per_row = 5, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* --- Low-charge cue: the fixed-threshold "the front is closing" warning — Pulse A,
 *     two urgent falling beeps (audio-identity §1.3 / world-and-story §6.3). ---- */
static const int8_t slc_v[] = { 56,52,44,0,0,56,52,44,32,0 };   /* two gapped beeps */
static const chipseq_seq slc_v_s = { slc_v, 10, SEQ_ONCE };
static const chipseq_instrument slc_inst[] = {
    { .name = "low-charge", .wave = CHIPSEQ_WAVE_PULSE, .duty = CHIPSEQ_DUTY_25, .vol_seq = &slc_v_s },
};
static const chipseq_cell slc_cells[] = {
    CS_N(A,5,0,56), CS__, CS_N(E,5,0,52), CS__,
};
static const chipseq_pattern slc_pats[] = { { slc_cells, 4 } };
static const chipseq_song song_low_charge = {
    .name = "sfx-low-charge", .instruments = slc_inst, .instrument_count = 1,
    .patterns = slc_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = CHIPSEQ_NO_LOOP, .channels = 1,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(140),
};

/* --- Jet loop (held thruster): a looping LONG-mode hiss + a low Triangle
 *     rumble, revved live by sound_jet -> chipseq_sfx_set. ------------------- */
static const int8_t sjet_nv[] = { 26,30,32,31,30,32 };
static const chipseq_seq sjet_nv_s = { sjet_nv, 6, 0, CHIPSEQ_SEQ_NO_RELEASE };
static const int8_t sjet_tv[] = { 40,44,44,42,44 };
static const chipseq_seq sjet_tv_s = { sjet_tv, 5, 0, CHIPSEQ_SEQ_NO_RELEASE };
static const chipseq_instrument sjet_inst[] = {
    { .name = "hiss",   .wave = CHIPSEQ_WAVE_NOISE, .noise_mode = CHIPSEQ_NOISE_LONG, .vol_seq = &sjet_nv_s },
    { .name = "rumble", .wave = CHIPSEQ_WAVE_TRIANGLE, .tri_steps = 32, .vol_seq = &sjet_tv_s },
};
static const chipseq_cell sjet_cells[] = {
    CS_N(A,5,0,44), CS_N(A,2,1,50),
    CS__,           CS__,
    CS__,           CS__,
    CS__,           CS__,
};
static const chipseq_pattern sjet_pats[] = { { sjet_cells, 4 } };
static const chipseq_song song_jet = {
    .name = "sfx-jet", .instruments = sjet_inst, .instrument_count = 2,
    .patterns = sjet_pats, .pattern_count = 1, .order = one_order, .order_length = 1,
    .loop_order = 0, .channels = 2,
    .rows_per_beat = 4, .ticks_per_row = 6, .bpm_q8 = CHIPSEQ_BPM(120),
};

/* Held-thruster loop gain: JET_BASE_VOL at a crawl, plus JET_REV_VOL at full
 * run speed.  A steady hiss sits well under the music on purpose. */
#define JET_BASE_VOL 0.14f
#define JET_REV_VOL  0.22f

static const chipseq_song *const sfx_table[SFX_COUNT] = {
    [SFX_JUMP]       = &song_jump,
    [SFX_LAND]       = &song_land,
    [SFX_STOMP]      = &song_stomp,
    [SFX_SHELL_KICK] = &song_shell_kick,
    [SFX_PHASE_BOLT] = &song_phase_bolt,
    [SFX_POWER_UP]   = &song_power_up,
    [SFX_HURT]       = &song_hurt,
    [SFX_PICKUP]     = &song_pickup,
    [SFX_EXTRA_LIFE] = &song_extra_life,
    [SFX_EXIT_OPEN]  = &song_exit_open,
    [SFX_BOSS_HIT]   = &song_boss_hit,
    [SFX_LOW_CHARGE] = &song_low_charge,
    [SFX_JET]        = &song_jet,
};

/* =====================================================================
 *  Transport (the pcm-mixer seam + the game-thread control surface)
 * ===================================================================== */

static chipseq seq;
static pcmmix  mixer;
static bool    started;
static bool    enabled = true;
static int     jet_handle = -1;
static int     cur_music = MUS_NONE;

/* Settings volume (G.volume 0..4) -> linear gain: silent, then -16, -10, -5 and
 * 0 dB, so each step is a similar, clearly audible change in loudness.  (The
 * old linear 25/50/75/100% ramp was -12, -6, -2.5 and 0 dB: the top two steps
 * were nearly indistinguishable and the bottom one was a cliff.) */
static const float level_gain[5] = { 0.0f, 0.158f, 0.316f, 0.562f, 1.0f };

static float volume_gain(void)
{
    int level = G.volume < 0 ? 0 : G.volume > 4 ? 4 : G.volume;
    return level_gain[level];
}

/* Per-song trims that bring every song to MUSIC_TARGET_LUFS, integrated
 * loudness per ITU-R BS.1770 as measured offline by --sound-test (which fails
 * if a trimmed song drifts more than MUSIC_TOLERANCE_LU from the target).  A
 * trim can only cut, so the target sits at the quietest bed, Undertow.  The
 * Warden Machine and the clear sting are trimmed to 1 LU over the target, so
 * the fight and the win land a little harder. */
#define MUSIC_TARGET_LUFS   (-19.0)
#define MUSIC_TOLERANCE_LU  1.5
static const float music_trim[MUS_COUNT] = {
    [MUS_TITLE]          = 0.661f,
    [MUS_RUST_FLATS]     = 0.676f,
    [MUS_COIL_WARRENS]   = 1.0f,
    [MUS_NULL_TIDE]      = 0.794f,
    [MUS_RAIL_SPIRES]    = 0.692f,
    [MUS_CINDERWORKS]    = 0.813f,
    [MUS_DROWNED_CELLS]  = 1.0f,
    [MUS_EMBER_CONDUITS] = 0.692f,
    [MUS_WARDEN_VAULT]   = 0.741f,
    [MUS_BOSS]           = 0.684f,
    [MUS_CLEAR]          = 0.668f,
    [MUS_GAMEOVER]       = 0.822f,
};

static float music_gain(int track)
{
    if (track < 0 || track >= MUS_COUNT) return 0.0f;
    return volume_gain() * music_trim[track];
}

/* Start a track and apply its gain.  chipseq_music_play resets the music gain
 * to unity, so the gain is set again right after it (commands apply in order):
 * without this, every track change ignored the volume setting, 0% included. */
static void music_start(chipseq *s, int track, bool loop)
{
    (void)chipseq_music_play(s, music_table[track], loop, NULL, 0);
    (void)chipseq_music_set_volume(s, music_gain(track));
}

/* Ratio-pitch (the sound_play API's units) -> chip-sequencer semitone transpose.
 * Runs on the game thread only (never the render path), so libm is fine here. */
static int pitch_semitones(float pitch)
{
    if (pitch <= 0.0f || pitch == 1.0f) return 0;
    return (int)lrintf(12.0f * log2f(pitch));
}

bool sound_init(void)
{
    if (started) return true;

    chipseq_options copts;
    chipseq_options_init(&copts);
    copts.sample_rate = SOUND_RATE;      /* MUST equal the mixer rate */
    copts.sfx_duck = 0.68f;              /* duck the live music while any SFX sounds (§1.4) */
    if (!chipseq_init(&seq, &copts)) return false;

    pcmmix_options mopts;
    pcmmix_options_init(&mopts);
    mopts.sample_rate = SOUND_RATE;
    if (!pcmmix_start(&mixer, &mopts)) {   /* no sink survived the probe: silent fallback */
        chipseq_shutdown(&seq);
        return false;
    }

    pcmmix_set_generator(&mixer, chipseq_generator, &seq);   /* the whole seam */
    started = true;
    sound_volume();
    cur_music = MUS_NONE;
    jet_handle = -1;
    chipseq_set_enabled(&seq, enabled);
    pcmmix_set_enabled(&mixer, enabled);
    return true;
}

void sound_shutdown(void)
{
    if (started) {
        pcmmix_stop(&mixer);       /* join the mixer thread FIRST (generator can no longer run) */
        chipseq_shutdown(&seq);    /* then reset the source */
    }
    started = false;
    jet_handle = -1;
    cur_music = MUS_NONE;
}

void sound_set_enabled(bool on)
{
    enabled = on;
    if (!started) return;
    if (!on && jet_handle > 0) { chipseq_sfx_stop(&seq, jet_handle); jet_handle = -1; }
    chipseq_set_enabled(&seq, on);
    pcmmix_set_enabled(&mixer, on);
}

bool sound_is_enabled(void)
{
    return enabled;
}

void sound_volume(void)
{
    if (started && cur_music >= 0) chipseq_music_set_volume(&seq, music_gain(cur_music));
}

void sound_play(int id, float volume, float pitch)
{
    if (!started || !enabled) return;
    if (id < 0 || id >= SFX_COUNT || id == SFX_JET) return;   /* JET is loop-only (via sound_jet) */
    (void)chipseq_sfx_play(&seq, sfx_table[id], clampf(volume, 0.0f, 1.0f) * volume_gain(),
                           pitch_semitones(pitch), false);
}

void sound_jet(bool active, float intensity)
{
    if (!started || !enabled) return;
    if (!active) {
        if (jet_handle > 0) chipseq_sfx_stop(&seq, jet_handle);
        jet_handle = -1;
        return;
    }
    float vol = JET_BASE_VOL + clampf(intensity, 0.0f, 1.0f) * JET_REV_VOL;
    vol *= volume_gain();
    int transpose = (int)(clampf(intensity, 0.0f, 1.0f) * 5.0f);   /* revving raises the hiss */
    if (jet_handle > 0 && chipseq_sfx_active(&seq, jet_handle)) {
        chipseq_sfx_set(&seq, jet_handle, vol, transpose);
        return;
    }
    jet_handle = chipseq_sfx_play(&seq, &song_jet, vol, transpose, true);
}

void sound_music(int track)
{
    if (!started || !enabled) return;
    if (track == cur_music) return;                 /* dedup: safe to drive every frame */
    cur_music = track;
    if (track < 0 || track >= MUS_COUNT) { chipseq_music_stop(&seq, 8); return; }
    /* Beds, the title fanfare, and the boss theme loop; the one-shot stings (clear /
     * game-over) ring out once and stop. */
    bool loop = (track != MUS_CLEAR && track != MUS_GAMEOVER);
    music_start(&seq, track, loop);
}

/* =====================================================================
 *  Loudness checks (offline only: --sound-test; never the render path)
 *
 *  ITU-R BS.1770 K-weighting (a high-shelf pre-filter and an RLB high-pass,
 *  designed for SOUND_RATE), then mean-square energy over sliding windows.
 *  "Integrated" is the gated 400 ms block measure used for the songs;
 *  "short peak" is the loudest 100 ms window, used for the brief effects.
 * ===================================================================== */

typedef struct { double b0, b1, b2, a1, a2, z1, z2; } biquad;

static double biquad_run(biquad *q, double x)
{
    double y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

static void kweight_init(biquad k[2], double fs)
{
    const double pi = 3.14159265358979323846;
    double A = pow(10.0, 4.0 / 40.0), w0 = 2.0 * pi * 1500.0 / fs;
    double al = sin(w0) / (2.0 * (1.0 / sqrt(2.0))), c = cos(w0), r = sqrt(A);
    double a0 = (A + 1) - (A - 1) * c + 2 * r * al;
    k[0] = (biquad){ A * ((A + 1) + (A - 1) * c + 2 * r * al) / a0,
                     -2 * A * ((A - 1) + (A + 1) * c) / a0,
                     A * ((A + 1) + (A - 1) * c - 2 * r * al) / a0,
                     2 * ((A - 1) - (A + 1) * c) / a0,
                     ((A + 1) - (A - 1) * c - 2 * r * al) / a0, 0, 0 };
    w0 = 2.0 * pi * 38.0 / fs;
    al = sin(w0) / (2.0 * 0.5);
    c = cos(w0);
    a0 = 1 + al;
    k[1] = (biquad){ (1 + c) / 2 / a0, -(1 + c) / a0, (1 + c) / 2 / a0,
                     -2 * c / a0, (1 - al) / a0, 0, 0 };
}

static double lufs_of(double mean_square)
{
    return -0.691 + 10.0 * log10(mean_square + 1e-12);
}

typedef struct { double integrated, short_peak; } loudness;

/* Measures a mono s16 buffer.  Returns false only on allocation failure. */
static bool measure_loudness(const int16_t *pcm, size_t n, loudness *out)
{
    const size_t block = SOUND_RATE * 4 / 10, step = SOUND_RATE / 10;   /* 400 ms / 100 ms */
    const size_t win = SOUND_RATE / 10, hop = SOUND_RATE / 100;         /* 100 ms / 10 ms */
    size_t len = n < block ? block : n;                                 /* zero-pad short sounds */
    double *sum = malloc((len + 1) * sizeof *sum);                      /* prefix sums of y^2 */
    if (!sum) return false;
    biquad k[2];
    kweight_init(k, SOUND_RATE);
    sum[0] = 0.0;
    for (size_t i = 0; i < len; i++) {
        double x = i < n ? pcm[i] / 32768.0 : 0.0;
        double y = biquad_run(&k[1], biquad_run(&k[0], x));
        sum[i + 1] = sum[i] + y * y;
    }
    double peak = 0.0;
    for (size_t i = 0; i + win <= len; i += hop) {
        double ms = (sum[i + win] - sum[i]) / (double)win;
        if (ms > peak) peak = ms;
    }
    /* Gated integration: absolute gate -70 LUFS, then relative gate -10 LU. */
    double gated = 0.0, kept = 0.0;
    for (int pass = 0; pass < 2; pass++) {
        double gate = pass == 0 ? -70.0 : lufs_of(kept > 0 ? gated / kept : 0.0) - 10.0;
        double total = 0.0, count = 0.0;
        for (size_t i = 0; i + block <= len; i += step) {
            double ms = (sum[i + block] - sum[i]) / (double)block;
            if (lufs_of(ms) > gate) { total += ms; count += 1.0; }
        }
        gated = total;
        kept = count;
    }
    free(sum);
    out->integrated = lufs_of(kept > 0 ? gated / kept : 0.0);
    out->short_peak = lufs_of(peak);
    return true;
}

static double gain_db(double gain)
{
    return gain > 0.0 ? 20.0 * log10(gain) : -INFINITY;
}

/* One-shot effects, at full effect volume, must land in this short-peak band:
 * loud enough to read over the ducked music, never louder than the stings. */
#define SFX_FLOOR_LUFS   (-24.0)
#define SFX_CEILING_LUFS (-12.0)
/* The held-thruster loop at full revs sits lower, under the music. */
#define JET_FLOOR_LUFS   (-30.0)

/* Bounces every song and effect offline, prints their loudness (songs at each
 * volume level), and checks the mix rules above.  verbose=false checks only. */
static bool loudness_selfcheck(bool verbose)
{
    chipseq_options opt;
    chipseq_options_init(&opt);
    opt.sample_rate = SOUND_RATE;
    char err[128];
    bool ok = true;

    for (int lv = 1; lv < 5; lv++)       /* each step 4..7 dB, rising */
        if (!(level_gain[lv] > level_gain[lv - 1]) ||
            (lv > 1 && (gain_db(level_gain[lv]) - gain_db(level_gain[lv - 1]) < 4.0 ||
                        gain_db(level_gain[lv]) - gain_db(level_gain[lv - 1]) > 7.0))) {
            fprintf(stderr, "sound-test: volume step %d is uneven\n", lv);
            ok = false;
        }

    if (verbose)
        printf("loudness: songs (integrated LUFS, trimmed; target %.1f) at volume 100/75/50/25%%\n",
               MUSIC_TARGET_LUFS);
    for (int i = 0; i < MUS_COUNT; i++) {
        bool sting = (i == MUS_CLEAR || i == MUS_GAMEOVER);
        size_t n = 0;
        int16_t *pcm = chipseq_render_song(music_table[i], &opt,
                                           sting ? 0 : (uint64_t)SOUND_RATE * 20, &n, err, sizeof err);
        loudness l;
        if (!pcm || !measure_loudness(pcm, n, &l)) { chipseq_pcm_free(pcm); return false; }
        chipseq_pcm_free(pcm);
        double trimmed = l.integrated + gain_db(music_trim[i]);
        bool in = fabs(trimmed - MUSIC_TARGET_LUFS) <= MUSIC_TOLERANCE_LU;
        if (verbose)
            printf("  %-20s raw %6.1f  trim %5.2f  %6.1f %6.1f %6.1f %6.1f%s\n",
                   music_table[i]->name, l.integrated, (double)music_trim[i], trimmed,
                   trimmed + gain_db(level_gain[3]), trimmed + gain_db(level_gain[2]),
                   trimmed + gain_db(level_gain[1]), in ? "" : "  OUT OF RANGE");
        if (!in) {
            fprintf(stderr, "sound-test: %s is %.1f LUFS, target %.1f +/- %.1f\n",
                    music_table[i]->name, trimmed, MUSIC_TARGET_LUFS, MUSIC_TOLERANCE_LU);
            ok = false;
        }
    }

    if (verbose) printf("loudness: effects (loudest 100 ms, LUFS, at full effect volume)\n");
    for (int i = 0; i < SFX_COUNT; i++) {
        bool jet = (i == SFX_JET);
        size_t n = 0;
        int16_t *pcm = chipseq_render_song(sfx_table[i], &opt,
                                           jet ? (uint64_t)SOUND_RATE : 0, &n, err, sizeof err);
        loudness l;
        if (!pcm || !measure_loudness(pcm, n, &l)) { chipseq_pcm_free(pcm); return false; }
        chipseq_pcm_free(pcm);
        double level = l.short_peak + (jet ? gain_db(JET_BASE_VOL + JET_REV_VOL) : 0.0);
        double floor = jet ? JET_FLOOR_LUFS : SFX_FLOOR_LUFS;
        bool in = level >= floor && level <= SFX_CEILING_LUFS;
        if (verbose)
            printf("  %-20s %6.1f%s%s\n", sfx_table[i]->name, level,
                   jet ? "  (loop at full revs)" : "", in ? "" : "  OUT OF RANGE");
        if (!in) {
            fprintf(stderr, "sound-test: %s is %.1f LUFS, allowed %.1f..%.1f\n",
                    sfx_table[i]->name, level, floor, SFX_CEILING_LUFS);
            ok = false;
        }
    }
    return ok;
}

/* The volume setting survives a track change: start a track at 50%, start a
 * second one, and its output must stay at the 50% gain, not jump to unity. */
static bool volume_survives_track_change(void)
{
    chipseq_options opt;
    chipseq_options_init(&opt);
    opt.sample_rate = SOUND_RATE;
    const size_t frames = SOUND_RATE * 2;
    int16_t *buf = malloc(frames * sizeof *buf);
    if (!buf) return false;
    double energy[2] = { 0.0, 0.0 };
    int saved = G.volume;
    for (int pass = 0; pass < 2; pass++) {
        chipseq s;
        if (!chipseq_init(&s, &opt)) { free(buf); G.volume = saved; return false; }
        G.volume = pass == 0 ? 4 : 2;
        music_start(&s, MUS_TITLE, true);
        chipseq_render_s16(&s, buf, SOUND_RATE / 4);
        music_start(&s, MUS_BOSS, true);              /* the track change under test */
        chipseq_render_s16(&s, buf, frames);
        for (size_t i = 0; i < frames; i++) energy[pass] += (double)buf[i] * buf[i];
        chipseq_shutdown(&s);
    }
    G.volume = saved;
    free(buf);
    double ratio_db = 10.0 * log10((energy[1] + 1.0) / (energy[0] + 1.0));
    bool ok = fabs(ratio_db - gain_db(level_gain[2])) < 0.5;
    if (!ok)
        fprintf(stderr, "sound-test: after a track change 50%% volume is %.1f dB, want %.1f\n",
                ratio_db, gain_db(level_gain[2]));
    return ok;
}

/* Offline byte-determinism + validation gate (no sink needed).  Validates every
 * SFX and music song, then renders a fixed span of the RUST FLATS bed twice
 * through the offline bounce path and asserts the two are byte-identical.
 * Then checks the mix: volume steps, song trims, effect levels, and that the
 * volume setting survives a track change. */
bool sound_render_selfcheck(bool verbose)
{
    char err[128];
    for (int i = 0; i < SFX_COUNT; i++)
        if (!chipseq_song_validate(sfx_table[i], err, sizeof err)) return false;
    for (int i = 0; i < MUS_COUNT; i++)
        if (!chipseq_song_validate(music_table[i], err, sizeof err)) return false;

    chipseq_options opt;
    chipseq_options_init(&opt);
    opt.sample_rate = SOUND_RATE;
    const uint64_t span = 8192;                     /* a fixed span of the looping bed */
    size_t n0 = 0, n1 = 0;
    int16_t *a = chipseq_render_song(&song_rust_flats, &opt, span, &n0, err, sizeof err);
    int16_t *b = chipseq_render_song(&song_rust_flats, &opt, span, &n1, err, sizeof err);
    bool ok = a && b && n0 == n1 && n0 > 0 &&
              memcmp(a, b, n0 * sizeof *a) == 0;
    chipseq_pcm_free(a);
    chipseq_pcm_free(b);
    if (!ok) return false;
    bool mix_ok = loudness_selfcheck(verbose);
    bool volume_ok = volume_survives_track_change();
    return mix_ok && volume_ok;
}

/* A short blocking gap so a human running --sound-test with a live sink hears
 * each cue separately.  Only ever reached when a sink is present (started). */
static void nap(long ms)
{
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

void sound_selftest_play(void)
{
    if (!started) return;                           /* no sink: nothing to play */
    for (int m = 0; m < MUS_COUNT; m++) { sound_music(m); nap(900); }
    sound_music(MUS_NONE);
    nap(300);
    for (int s = 0; s < SFX_COUNT; s++) {
        if (s == SFX_JET) {
            sound_jet(true, 0.7f); nap(500); sound_jet(false, 0.0f);
        } else {
            sound_play(s, 0.85f, 1.0f);
        }
        nap(400);
    }
}
