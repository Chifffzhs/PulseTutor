#include <wokwi-api.h>

typedef struct {
    uint32_t ms;
    int8_t tap;
    int8_t tempo;
    int16_t accel_x;
    int8_t online;
} Stimulus;

enum { KEEP = -1, KEEP_AXIS = -32768 };

static const Stimulus script[] = {
    {500,  1, KEEP, KEEP_AXIS, KEEP},
    {502,  0, KEEP, KEEP_AXIS, KEEP},
    {504,  1, KEEP, KEEP_AXIS, KEEP},
    {506,  0, KEEP, KEEP_AXIS, KEEP},
    {510,  1, KEEP, KEEP_AXIS, KEEP},
    {630,  0, KEEP, KEEP_AXIS, KEEP},
    {750, KEEP, 1, 3277, KEEP},
    {1000, KEEP, KEEP, 4915, KEEP},
    {1200, 1, KEEP, KEEP_AXIS, KEEP},
    {1700, 0, 2, -6554, KEEP},
    {2150, KEEP, KEEP, 0, 0},
    {2650, KEEP, KEEP, KEEP_AXIS, 1},
    {2800, 1, KEEP, KEEP_AXIS, KEEP},
    {2860, 0, KEEP, KEEP_AXIS, KEEP},
    {3000, KEEP, 0, KEEP_AXIS, KEEP},
};

static struct {
    timer_t timer;
    pin_t tap;
    pin_t tempo;
    pin_t fault;
    uint8_t reg;
    uint8_t received;
    uint8_t data[6];
    unsigned step;
    int16_t accel_x;
    bool online;
} stimulus;

static bool connect(void *context, uint32_t address, bool is_read)
{
    (void)context;
    (void)address;
    if (!stimulus.online) {
        return false;
    }
    stimulus.received = 0;
    if (is_read) {
        uint16_t x = (uint16_t)stimulus.accel_x;
        stimulus.data[0] = (uint8_t)(x >> 8);
        stimulus.data[1] = (uint8_t)x;
    }
    return true;
}

static uint8_t read_byte(void *context)
{
    (void)context;
    uint8_t reg = stimulus.reg++;
    if (reg == 0x75U) {
        return 0x68U;
    }
    if (reg >= 0x3bU && reg <= 0x40U) {
        return stimulus.data[reg - 0x3bU];
    }
    return 0U;
}

static bool write_byte(void *context, uint8_t byte)
{
    (void)context;
    if (stimulus.received++ == 0U) {
        stimulus.reg = byte;
    } else {
        ++stimulus.reg;
    }
    return true;
}

static void advance(void *context)
{
    (void)context;
    Stimulus event = script[stimulus.step++];
    if (event.tap != KEEP) {
        pin_write(stimulus.tap, (uint32_t)event.tap);
    }
    if (event.tempo != KEEP) {
        pin_dac_write(stimulus.tempo, 2.5f * event.tempo);
    }
    if (event.accel_x != KEEP_AXIS) {
        stimulus.accel_x = event.accel_x;
    }
    if (event.online != KEEP) {
        stimulus.online = event.online != 0;
        pin_write(stimulus.fault, !stimulus.online);
    }
    if (stimulus.step < sizeof script / sizeof script[0]) {
        timer_start(stimulus.timer, (script[stimulus.step].ms - event.ms) * 1000U, false);
    }
}

void chip_init(void)
{
    stimulus.tap = pin_init("TAP", OUTPUT_LOW);
    stimulus.tempo = pin_init("TEMPO", ANALOG);
    stimulus.fault = pin_init("FAULT", OUTPUT_LOW);
    stimulus.online = true;
    stimulus.data[4] = 0x40U;
    pin_dac_write(stimulus.tempo, 0.0f);
    const i2c_config_t bus = {
        .address = 0x68U,
        .scl = pin_init("SCL", INPUT_PULLUP),
        .sda = pin_init("SDA", INPUT_PULLUP),
        .connect = connect,
        .read = read_byte,
        .write = write_byte,
    };
    i2c_init(&bus);
    const timer_config_t timer = {.callback = advance};
    stimulus.timer = timer_init(&timer);
    timer_start(stimulus.timer, script[0].ms * 1000U, false);
}
