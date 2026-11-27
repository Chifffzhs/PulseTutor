#ifndef PT_IMU_H
#define PT_IMU_H

#include <stdint.h>

typedef enum {
    PT_IO_OK,
    PT_IO_NACK,
    PT_IO_TIMEOUT,
    PT_IO_ERROR,
    PT_IO_BAD_ID
} PtIo;

typedef struct {
    void *context;
    PtIo (*read)(void *context, uint8_t reg, uint8_t *data, uint16_t length);
    PtIo (*write)(void *context, uint8_t reg, uint8_t value);
} PtImuBus;

typedef struct {
    int16_t x;
    int16_t y;
    int16_t z;
} PtAccel;

PtIo pt_imu_open(const PtImuBus *bus, uint8_t *id);
PtIo pt_imu_read(const PtImuBus *bus, PtAccel *accel);
int16_t pt_accel_mg(uint8_t high, uint8_t low);
const char *pt_io_name(PtIo status);

#endif
