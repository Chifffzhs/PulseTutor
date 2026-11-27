#ifndef PT_INPUTS_H
#define PT_INPUTS_H

#include <stdbool.h>
#include <stdint.h>

#include "pt_imu.h"

typedef struct {
    bool candidate;
    bool pressed;
    uint32_t changed_at;
} PtTapFilter;

typedef struct {
    uint16_t window[5];
    uint8_t next;
    uint8_t count;
    uint16_t filtered;
    uint16_t bpm;
} PtTempoFilter;

typedef struct {
    PtAccel window[3];
    uint8_t next;
    uint8_t count;
} PtAccelFilter;

typedef struct {
    uint8_t valid_run;
    uint8_t error_run;
    bool available;
} PtImuHealth;

enum {
    PT_TAP_PERIOD_MS = 2,
    PT_TAP_SETTLE_MS = 12,
    PT_ADC_PERIOD_MS = 20,
    PT_IMU_PERIOD_MS = 10,
    PT_MOTION_LIMIT_MG = 250
};

bool pt_tap_sample(PtTapFilter *filter, bool pin, uint32_t now, uint32_t *tap_ms);
uint16_t pt_tempo_sample(PtTempoFilter *filter, uint16_t raw);
PtAccel pt_accel_sample(PtAccelFilter *filter, PtAccel sample);
bool pt_imu_health(PtImuHealth *health, PtIo status);
bool pt_accel_deviates(PtAccel current, PtAccel baseline);

#endif
