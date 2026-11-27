#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "pt_inputs.h"

typedef struct {
    uint8_t id;
    uint8_t bytes[6];
    PtIo read_status;
    PtIo write_status;
    unsigned access;
} MockImu;

static PtIo mock_read(void *context, uint8_t reg, uint8_t *data, uint16_t length)
{
    MockImu *device = context;
    if (device->read_status != PT_IO_OK) {
        return device->read_status;
    }
    switch (reg) {
    case 0x75:
        assert(device->access == 0);
        assert(length == 1);
        *data = device->id;
        break;
    case 0x3b:
        assert(device->access == 3);
        assert(length == sizeof device->bytes);
        memcpy(data, device->bytes, length);
        break;
    default:
        assert(0);
    }
    ++device->access;
    return PT_IO_OK;
}

static PtIo mock_write(void *context, uint8_t reg, uint8_t value)
{
    MockImu *device = context;
    if (device->access == 1) {
        assert(reg == 0x6b && value == 1);
    } else {
        assert(device->access == 2 && reg == 0x1c && value == 0);
    }
    ++device->access;
    return device->write_status;
}

static void test_imu_register_order_and_scaling(void)
{
    MockImu device = {.id = 0x68, .bytes = {0x20, 0x00, 0xe0, 0x00, 0x40, 0x00}};
    PtImuBus bus = {.context = &device, .read = mock_read, .write = mock_write};
    uint8_t id = 0;
    PtAccel value;
    assert(pt_imu_open(&bus, &id) == PT_IO_OK && id == 0x68);
    assert(pt_imu_read(&bus, &value) == PT_IO_OK);
    assert(value.x == 500 && value.y == -500 && value.z == 1000);
    /* Bytes following the first native read from register 0x3B in the Lab 2 VCD. */
    const uint8_t captured[6] = {0x00, 0x00, 0x00, 0x00, 0x40, 0x00};
    memcpy(device.bytes, captured, sizeof captured);
    device.access = 3;
    assert(pt_imu_read(&bus, &value) == PT_IO_OK);
    assert(value.x == 0 && value.y == 0 && value.z == 1000);
    assert(pt_accel_mg(0x80, 0x00) == -2000);
    assert(pt_accel_mg(0x7f, 0xff) == 2000);
}

static void test_imu_errors_preserve_last_sample(void)
{
    MockImu device = {.id = 0x67};
    PtImuBus bus = {.context = &device, .read = mock_read, .write = mock_write};
    uint8_t id = 0;
    assert(pt_imu_open(&bus, &id) == PT_IO_BAD_ID);
    assert(device.access == 1 && id == 0x67);

    device.read_status = PT_IO_NACK;
    assert(pt_imu_open(&bus, &id) == PT_IO_NACK);
    assert(device.access == 1);
    device.read_status = PT_IO_TIMEOUT;
    PtAccel sample = {.x = 123};
    assert(pt_imu_read(&bus, &sample) == PT_IO_TIMEOUT && sample.x == 123);

    device = (MockImu){.id = 0x68, .write_status = PT_IO_ERROR};
    assert(pt_imu_open(&bus, &id) == PT_IO_ERROR);
    assert(device.access == 2);
    assert(strcmp(pt_io_name(PT_IO_OK), "ok") == 0);
    assert(strcmp(pt_io_name(PT_IO_BAD_ID), "bad_id") == 0);
    assert(strcmp(pt_io_name(PT_IO_TIMEOUT), "timeout") == 0);
    assert(strcmp(pt_io_name(PT_IO_NACK), "nack") == 0);
    assert(strcmp(pt_io_name(PT_IO_ERROR), "io_error") == 0);
}

static void test_tap_bounce_hold_release_and_wrap(void)
{
    PtTapFilter tap = {0};
    uint32_t at = 0;
    assert(!pt_tap_sample(&tap, true, 10, &at));
    assert(!pt_tap_sample(&tap, false, 14, &at));
    assert(!pt_tap_sample(&tap, true, 16, &at));
    assert(!pt_tap_sample(&tap, true, 26, &at));
    assert(pt_tap_sample(&tap, true, 28, &at) && at == 16);
    assert(!pt_tap_sample(&tap, true, 80, &at));
    assert(!pt_tap_sample(&tap, false, 90, &at));
    assert(!pt_tap_sample(&tap, false, 102, &at));
    assert(!tap.pressed);

    assert(!pt_tap_sample(&tap, true, UINT32_MAX - 5U, &at));
    assert(pt_tap_sample(&tap, true, 6U, &at) && at == UINT32_MAX - 5U);
}

static void test_tempo_limits_and_impulse(void)
{
    PtTempoFilter adc = {0};
    assert(pt_tempo_sample(&adc, 0) == 60);
    for (int i = 0; i < 5; ++i) {
        pt_tempo_sample(&adc, 2048);
    }
    assert(adc.bpm == 105);
    assert(pt_tempo_sample(&adc, 4095) == 105);
    for (int i = 0; i < 5; ++i) {
        pt_tempo_sample(&adc, UINT16_MAX);
    }
    assert(adc.bpm == 150 && adc.filtered == 4095);
}

static void test_axis_medians_and_motion_threshold(void)
{
    PtAccelFilter filter = {0};
    PtAccel base = {.z = 1000};
    assert(pt_accel_sample(&filter, base).z == 1000);
    pt_accel_sample(&filter, (PtAccel){-700, 8, 950});
    PtAccel filtered = pt_accel_sample(&filter, (PtAccel){1, -3, 1005});
    assert(filtered.x == 0 && filtered.y == 0 && filtered.z == 1000);
    filtered = pt_accel_sample(&filter, (PtAccel){2, -1, 1002});
    assert(filtered.x == 1 && filtered.y == -1 && filtered.z == 1002);
    assert(!pt_accel_deviates((PtAccel){250, -250, 1250}, base));
    assert(pt_accel_deviates((PtAccel){-251, 0, 1000}, base));
    assert(pt_accel_deviates((PtAccel){0, 251, 1000}, base));
    assert(pt_accel_deviates((PtAccel){0, 0, 749}, base));
}

static void test_health_recovery(void)
{
    PtImuHealth health = {0};
    assert(!pt_imu_health(&health, PT_IO_OK));
    assert(!pt_imu_health(&health, PT_IO_OK));
    assert(pt_imu_health(&health, PT_IO_OK) && health.available);
    assert(!pt_imu_health(&health, PT_IO_OK));
    assert(!pt_imu_health(&health, PT_IO_NACK));
    assert(!pt_imu_health(&health, PT_IO_TIMEOUT));
    assert(pt_imu_health(&health, PT_IO_TIMEOUT) && !health.available);
    assert(!pt_imu_health(&health, PT_IO_NACK));
    assert(!pt_imu_health(&health, PT_IO_OK));
    assert(!pt_imu_health(&health, PT_IO_OK));
    assert(pt_imu_health(&health, PT_IO_OK) && health.available);
}

int main(void)
{
    test_imu_register_order_and_scaling();
    test_imu_errors_preserve_last_sample();
    test_tap_bounce_hold_release_and_wrap();
    test_tempo_limits_and_impulse();
    test_axis_medians_and_motion_threshold();
    test_health_recovery();
    puts("6 PulseTutor input tests passed.");
    return 0;
}
