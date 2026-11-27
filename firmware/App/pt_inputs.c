#include "pt_inputs.h"

bool pt_tap_sample(PtTapFilter *filter, bool pin, uint32_t now, uint32_t *tap_ms)
{
    if (pin != filter->candidate) {
        filter->candidate = pin;
        filter->changed_at = now;
    }
    if (pin == filter->pressed || now - filter->changed_at < PT_TAP_SETTLE_MS) {
        return false;
    }

    filter->pressed = pin;
    if (pin) {
        *tap_ms = filter->changed_at;
    }
    return pin;
}

static int16_t median(int16_t *values, uint8_t count)
{
    for (uint8_t i = 1; i < count; ++i) {
        int16_t selected = values[i];
        uint8_t j = i;
        while (j > 0 && values[j - 1] > selected) {
            values[j] = values[j - 1];
            --j;
        }
        values[j] = selected;
    }
    return values[count / 2];
}

uint16_t pt_tempo_sample(PtTempoFilter *filter, uint16_t raw)
{
    const uint16_t max_code = 4095;
    if (raw > max_code) {
        raw = max_code;
    }
    filter->window[filter->next] = raw;
    filter->next = (filter->next + 1U) % 5U;
    if (filter->count < 5U) {
        ++filter->count;
    }

    int16_t ordered[5];
    for (uint8_t i = 0; i < filter->count; ++i) {
        ordered[i] = (int16_t)filter->window[i];
    }
    filter->filtered = (uint16_t)median(ordered, filter->count);
    filter->bpm = 60U + (90U * filter->filtered + max_code / 2U) / max_code;
    return filter->bpm;
}

PtAccel pt_accel_sample(PtAccelFilter *filter, PtAccel sample)
{
    filter->window[filter->next] = sample;
    filter->next = (filter->next + 1U) % 3U;
    if (filter->count < 3U) {
        ++filter->count;
    }

    int16_t x[3], y[3], z[3];
    for (uint8_t i = 0; i < filter->count; ++i) {
        x[i] = filter->window[i].x;
        y[i] = filter->window[i].y;
        z[i] = filter->window[i].z;
    }
    return (PtAccel){median(x, filter->count), median(y, filter->count), median(z, filter->count)};
}

bool pt_imu_health(PtImuHealth *health, PtIo status)
{
    bool previous = health->available;
    if (status == PT_IO_OK) {
        health->error_run = 0;
        if (health->valid_run < 3U && ++health->valid_run == 3U) {
            health->available = true;
        }
    } else {
        health->valid_run = 0;
        if (health->error_run < 3U && ++health->error_run == 3U) {
            health->available = false;
        }
    }
    return previous != health->available;
}

static bool axis_deviates(int16_t first, int16_t second)
{
    int32_t delta = (int32_t)first - second;
    return delta > PT_MOTION_LIMIT_MG || delta < -PT_MOTION_LIMIT_MG;
}

bool pt_accel_deviates(PtAccel current, PtAccel baseline)
{
    return axis_deviates(current.x, baseline.x) || axis_deviates(current.y, baseline.y)
        || axis_deviates(current.z, baseline.z);
}
