#include "pt_round.h"

static bool reached(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;
}

bool pt_round_start(PtRound *round, uint32_t id, uint16_t bpm, uint32_t now)
{
    if (round->phase != PT_IDLE || bpm < 60U || bpm > 150U || id == 0U) {
        return false;
    }
    *round = (PtRound){
        .phase = PT_COUNT_IN,
        .attempt = {.id = id, .bpm = bpm},
        .first_cue_ms = now + 150U,
        .prior_motion_slot = -1,
    };
#if PT_RUNTIME == 5
    const uint32_t step = 60000U / bpm;
    const uint32_t remainder = 60000U % bpm;
    uint32_t time = round->first_cue_ms;
    uint32_t fraction = bpm / 2U;
    for (unsigned cue = 0; cue < PT_COUNT_IN_BEATS + PT_SLOTS; ++cue) {
        round->cue_ms[cue] = time;
        time += step;
        fraction += remainder;
        if (fraction >= bpm) {
            fraction -= bpm;
            ++time;
        }
    }
#endif
    return true;
}

void pt_round_abort(PtRound *round)
{
    round->phase = PT_IDLE;
    round->led = false;
}

uint32_t pt_cue_time(const PtRound *round, unsigned cue)
{
#if PT_RUNTIME == 5
    if (cue < PT_COUNT_IN_BEATS + PT_SLOTS) {
        return round->cue_ms[cue];
    }
#endif
    return round->first_cue_ms + (60000U * cue + round->attempt.bpm / 2U) / round->attempt.bpm;
}

static int slot_at(const PtRound *round, uint32_t stamp, int16_t *offset)
{
    for (unsigned i = 0; i < PT_SLOTS; ++i) {
        int32_t delta = (int32_t)(stamp - pt_cue_time(round, i + PT_COUNT_IN_BEATS));
        if (delta >= -PT_HIT_WINDOW_MS && delta <= PT_HIT_WINDOW_MS) {
            *offset = (int16_t)delta;
            return (int)i;
        }
    }
    return -1;
}

static void freeze_baseline(PtRound *round)
{
    int32_t x = 0, y = 0, z = 0;
    for (uint8_t i = 0; i < round->history_count; ++i) {
        x += round->history[i].x;
        y += round->history[i].y;
        z += round->history[i].z;
    }
    uint8_t count = round->history_count;
    if (count != 0U) {
        round->base = (PtAccel){(int16_t)(x / count), (int16_t)(y / count), (int16_t)(z / count)};
    }
}

PtRoundTick pt_round_tick(PtRound *round, uint32_t now)
{
    PtRoundTick tick = {0};
    if (round->phase == PT_IDLE || round->phase == PT_SCORE) {
        return tick;
    }
    if (round->phase == PT_COUNT_IN
        && reached(now, pt_cue_time(round, PT_COUNT_IN_BEATS) - PT_HIT_WINDOW_MS)) {
        freeze_baseline(round);
        round->phase = PT_PLAY;
    }

    bool previous_led = round->led;
    if (round->next_cue < PT_COUNT_IN_BEATS + PT_SLOTS) {
        uint32_t planned = pt_cue_time(round, round->next_cue);
        if (reached(now, planned)) {
            tick.planned_ms = planned;
            tick.next_cue = round->next_cue++;
            tick.cue_changed = true;
            round->led_deadline_ms = planned + PT_LED_MS;
            round->led = !reached(now, round->led_deadline_ms);
        }
    }
    if (round->led && reached(now, round->led_deadline_ms)) {
        round->led = false;
    }
    tick.led_changed = previous_led != round->led;

    uint32_t finish = pt_cue_time(round, PT_COUNT_IN_BEATS + PT_SLOTS - 1U)
                       + PT_HIT_WINDOW_MS + PT_TAP_MAX_CONFIRM_MS;
    if (reached(now, finish)) {
        for (unsigned i = 0; i < PT_SLOTS; ++i) {
            if (round->motion_mask & (1U << i)) {
                round->attempt.hit[i] = PT_MOTION;
            } else if (round->attempt.hit[i] == PT_EMPTY) {
                round->attempt.hit[i] = PT_MISS;
            }
        }
        round->phase = PT_SCORE;
        tick.finished = true;
    }
    return tick;
}

void pt_round_tap(PtRound *round, uint32_t stamp)
{
    if (round->phase != PT_PLAY) {
        return;
    }
    int16_t offset;
    int slot = slot_at(round, stamp, &offset);
    if (slot < 0 || round->attempt.hit[slot] != PT_EMPTY) {
        if (round->attempt.extras != UINT16_MAX) {
            ++round->attempt.extras;
        }
        return;
    }
    PtHit kind = PT_ON;
    if (offset < -PT_ON_TIME_MS) {
        kind = PT_EARLY;
    } else if (offset > PT_ON_TIME_MS) {
        kind = PT_LATE;
    }
    round->attempt.hit[slot] = (uint8_t)kind;
    round->attempt.offset_ms[slot] = offset;
}

void pt_round_accel(PtRound *round, PtAccel filtered, uint32_t now)
{
    if (round->phase == PT_COUNT_IN) {
        round->history[round->history_tail] = filtered;
        round->history_tail = (round->history_tail + 1U) % PT_BASELINE_SAMPLES;
        if (round->history_count < PT_BASELINE_SAMPLES) {
            ++round->history_count;
        }
        return;
    }
    if (round->phase != PT_PLAY) {
        return;
    }

    int16_t offset;
    int slot = slot_at(round, now, &offset);
    if (slot < 0 || !pt_accel_deviates(filtered, round->base)) {
        round->prior_motion_slot = -1;
    } else {
        if (round->prior_motion_slot == slot) {
            round->motion_mask |= (uint8_t)(1U << slot);
        }
        round->prior_motion_slot = (int8_t)slot;
    }
}

const char *pt_phase_name(PtPhase phase)
{
    switch (phase) {
    case PT_IDLE: return "IDLE";
    case PT_COUNT_IN: return "COUNT_IN";
    case PT_PLAY: return "PLAY";
    case PT_SCORE: return "SCORE";
    }
    return "UNKNOWN";
}

const char *pt_hit_name(PtHit kind)
{
    switch (kind) {
    case PT_ON: return "ON";
    case PT_EARLY: return "EARLY";
    case PT_LATE: return "LATE";
    case PT_MISS: return "MISS";
    case PT_MOTION: return "MOTION";
    case PT_EMPTY: break;
    }
    return "EMPTY";
}
