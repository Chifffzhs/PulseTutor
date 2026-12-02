#include <assert.h>
#include <stdio.h>

#include "pt_round.h"

static void prepare(PtRound *round, uint32_t now, uint16_t bpm)
{
    assert(pt_round_start(round, 1, bpm, now));
    for (uint32_t i = 0; i < PT_BASELINE_SAMPLES; ++i) {
        pt_round_accel(round, (PtAccel){.z = 1000}, now + i * 10U);
    }
    assert(!pt_round_start(round, 2, bpm, now + 40U));
    for (unsigned i = 0; i < PT_COUNT_IN_BEATS; ++i) {
        uint32_t cue = pt_cue_time(round, i);
        PtRoundTick tick = pt_round_tick(round, cue);
        assert(tick.cue_changed && tick.led_changed && tick.planned_ms == cue && round->led);
        assert(!pt_round_tick(round, cue + PT_LED_MS - 1).led_changed && round->led);
        assert(pt_round_tick(round, cue + PT_LED_MS).led_changed && !round->led);
    }
    uint32_t first_slot = pt_cue_time(round, PT_COUNT_IN_BEATS);
    assert(!pt_round_tick(round, first_slot - PT_HIT_WINDOW_MS).finished);
    assert(round->phase == PT_PLAY);
}

static void score_boundaries(void)
{
    PtRound round = {0};
    prepare(&round, UINT32_MAX - 2000U, 107);
    const int offsets[] = {-120, -26, -25, 0, 25, 26, 120};
    const PtHit kinds[] = {PT_EARLY, PT_EARLY, PT_ON, PT_ON, PT_ON, PT_LATE, PT_LATE};
    pt_round_tap(&round, pt_cue_time(&round, PT_COUNT_IN_BEATS) - 121U);

    for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        uint32_t cue = pt_cue_time(&round, i + PT_COUNT_IN_BEATS);
        pt_round_tap(&round, cue + (uint32_t)offsets[i]);
        pt_round_tap(&round, cue + (uint32_t)offsets[i]);
    }
    uint32_t last_cue = pt_cue_time(&round, PT_COUNT_IN_BEATS + PT_SLOTS - 1U);
    pt_round_tap(&round, last_cue + 121U);
    assert(!pt_round_tick(&round, last_cue + 137U).finished);
    assert(pt_round_tick(&round, last_cue + 138U).finished);
    assert(round.phase == PT_SCORE && round.attempt.extras == 9);

    for (unsigned i = 0; i < sizeof offsets / sizeof offsets[0]; ++i) {
        assert(round.attempt.hit[i] == kinds[i]);
        assert(round.attempt.offset_ms[i] == offsets[i]);
    }
    assert(round.attempt.hit[7] == PT_MISS);
    pt_round_abort(&round);
    assert(round.phase == PT_IDLE && !round.led);
}

static void movement_masks_a_hit(void)
{
    PtRound round = {0};
    prepare(&round, 15, 150);
    assert(round.base.x == 0 && round.base.z == 1000);
    uint32_t cue = pt_cue_time(&round, PT_COUNT_IN_BEATS);
    pt_round_tap(&round, cue + 9U);
    pt_round_accel(&round, (PtAccel){.x = 300, .z = 1000}, cue + 10U);
    pt_round_accel(&round, (PtAccel){.z = 1000}, cue + 20U);
    assert(round.motion_mask == 0);

    pt_round_accel(&round, (PtAccel){.x = -300, .z = 1000}, cue + 30U);
    pt_round_accel(&round, (PtAccel){.x = -300, .z = 1000}, cue + 40U);
    assert(round.motion_mask == 1);
    assert(pt_round_tick(&round, pt_cue_time(&round, 11) + 138U).finished);
    assert(round.attempt.hit[0] == PT_MOTION);
    assert(round.attempt.hit[1] == PT_MISS);
}

int main(void)
{
    score_boundaries();
    movement_masks_a_hit();
    puts("PulseTutor rhythm boundaries and motion tests passed.");
    return 0;
}
