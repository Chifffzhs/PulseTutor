#include "pt_imu.h"

enum {
    WHO_AM_I = 0x75,
    POWER = 0x6b,
    ACCEL_CONFIG = 0x1c,
    ACCEL_XOUT_H = 0x3b,
    EXPECTED_ID = 0x68
};

PtIo pt_imu_open(const PtImuBus *bus, uint8_t *id)
{
    PtIo status = bus->read(bus->context, WHO_AM_I, id, 1);
    if (status != PT_IO_OK) {
        return status;
    }
    if (*id != EXPECTED_ID) {
        return PT_IO_BAD_ID;
    }
    status = bus->write(bus->context, POWER, 0x01);
    if (status != PT_IO_OK) {
        return status;
    }
    return bus->write(bus->context, ACCEL_CONFIG, 0);
}

int16_t pt_accel_mg(uint8_t high, uint8_t low)
{
    int32_t raw = ((uint16_t)high << 8) | low;
    if (raw >= 32768) {
        raw -= 65536;
    }
    int32_t scaled = raw * 1000;
    return (int16_t)((scaled + (scaled < 0 ? -8192 : 8192)) / 16384);
}

PtIo pt_imu_read(const PtImuBus *bus, PtAccel *accel)
{
    uint8_t data[6];
    PtIo status = bus->read(bus->context, ACCEL_XOUT_H, data, sizeof data);
    if (status == PT_IO_OK) {
        *accel = (PtAccel){
            .x = pt_accel_mg(data[0], data[1]),
            .y = pt_accel_mg(data[2], data[3]),
            .z = pt_accel_mg(data[4], data[5]),
        };
    }
    return status;
}

const char *pt_io_name(PtIo status)
{
    switch (status) {
    case PT_IO_OK: return "ok";
    case PT_IO_NACK: return "nack";
    case PT_IO_TIMEOUT: return "timeout";
    case PT_IO_BAD_ID: return "bad_id";
    default: return "io_error";
    }
}
