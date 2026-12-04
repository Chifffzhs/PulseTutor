#ifndef PT_ROUND_H
#define PT_ROUND_H

#include "pt_inputs.h"

enum {
    PT_COUNT_IN_BEATS = 4,
    PT_SLOTS = 8,
    PT_LED_MS = 45,
    PT_HIT_WINDOW_MS = 120,
    PT_ON_TIME_MS = 25,
    PT_TAP_MAX_CONFIRM_MS = 18,
    PT_BASELINE_SAMPLES = 20,
};

typedef enum {
    PT_IDLE,
    PT_COUNT_IN,
    PT_PLAY,
    PT_SCORE
} PtPhase;

typedef enum {
    PT_EMPTY,
    PT_ON,
    PT_EARLY,
    PT_LATE,
    PT_MISS,
    PT_MOTION
} PtHit;

typedef struct {
    uint32_t id;
    uint16_t bpm;
    uint16_t extras;
    int16_t offset_ms[PT_SLOTS];
    uint8_t hit[PT_SLOTS];
} PtAttempt;

typedef struct {
    PtPhase phase;
    PtAttempt attempt;
    uint32_t first_cue_ms;
    uint32_t led_deadline_ms;
#if PT_RUNTIME == 5
    uint32_t cue_ms[PT_COUNT_IN_BEATS + PT_SLOTS];
#endif
    uint8_t next_cue;
    bool led;
    PtAccel history[PT_BASELINE_SAMPLES];
    PtAccel base;
    uint8_t history_tail;
    uint8_t history_count;
    int8_t prior_motion_slot;
    uint8_t motion_mask;
} PtRound;

typedef struct {
    uint8_t next_cue;
    bool cue_changed;
    uint32_t planned_ms;
    bool led_changed;
    bool finished;
} PtRoundTick;

bool pt_round_start(PtRound *round, uint32_t id, uint16_t bpm, uint32_t now);
void pt_round_abort(PtRound *round);
uint32_t pt_cue_time(const PtRound *round, unsigned cue);
PtRoundTick pt_round_tick(PtRound *round, uint32_t now);
void pt_round_tap(PtRound *round, uint32_t stamp);
void pt_round_accel(PtRound *round, PtAccel filtered, uint32_t now);
const char *pt_phase_name(PtPhase phase);
const char *pt_hit_name(PtHit kind);

#endif
