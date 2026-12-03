#include <wokwi-api.h>

enum { DEFAULT_BPM = 105, COUNT_IN = 4, SLOTS = 8 };

typedef enum { TAP_LEVEL, ACCEL_X } StimulusKind;
typedef struct {
    unsigned slot;
    int delta_ms;
    StimulusKind kind;
    int value;
} Stimulus;

static const Stimulus sequence[] = {
    {0,-85,TAP_LEVEL,1}, {0,-40,TAP_LEVEL,0},
    {1,-15,TAP_LEVEL,1}, {1,30,TAP_LEVEL,0},
    {2,0,TAP_LEVEL,1}, {2,45,TAP_LEVEL,0},
    {3,15,TAP_LEVEL,1}, {3,60,TAP_LEVEL,0},
    {4,85,TAP_LEVEL,1}, {4,130,TAP_LEVEL,0},
    {6,-80,ACCEL_X,6554}, {6,-65,TAP_LEVEL,1}, {6,-20,TAP_LEVEL,0}, {6,70,ACCEL_X,0},
    {7,55,TAP_LEVEL,1}, {7,100,TAP_LEVEL,0},
};

static struct {
    timer_t timer;
    pin_t tap;
    pin_t tempo;
    uint64_t first_cue_ns;
    unsigned led_count;
    unsigned bpm;
    unsigned next_input;
    uint32_t fault_start;
    uint32_t fault_duration;
    uint32_t switch_tempo;
    int16_t x;
    uint16_t sampled_x;
    uint8_t reg;
    bool first_write;
} bench;

static uint32_t time_after_cue(const Stimulus *input)
{
    const uint32_t beat = COUNT_IN + input->slot;
    return (uint32_t)((int32_t)((60000U * beat + bench.bpm / 2U) / bench.bpm) + input->delta_ms);
}

static void schedule(void)
{
    uint64_t next = bench.first_cue_ns + UINT64_C(1000000) * time_after_cue(&sequence[bench.next_input]);
    uint64_t now = get_sim_nanos();
    timer_start_ns(bench.timer, next > now ? next - now : 1U, false);
}

static void emit_input(void *context)
{
    (void)context;
    Stimulus input = sequence[bench.next_input++];
    if (input.kind == TAP_LEVEL) {
        pin_write(bench.tap, (uint32_t)input.value);
    } else {
        bench.x = (int16_t)input.value;
    }
    if (bench.next_input < sizeof sequence / sizeof sequence[0]) {
        schedule();
    }
}

static void cue_edge(void *context, pin_t pin, uint32_t level)
{
    (void)context;
    (void)pin;
    (void)level;
    uint64_t now = get_sim_nanos();
    unsigned since_previous = (unsigned)((now - bench.first_cue_ns) / 1000000U);
    if (bench.led_count != 0U && since_previous < (unsigned)(bench.led_count * 60000U / bench.bpm + 260U)) {
        unsigned alternate = attr_read(bench.switch_tempo);
        if (bench.led_count == 5U && alternate >= 60U && alternate <= 150U) {
            pin_dac_write(bench.tempo, (float)(alternate - 60U) / 18.0f);
        }
        bench.led_count = (bench.led_count + 1U) % (COUNT_IN + SLOTS);
        return;
    }
    bench.first_cue_ns = now;
    bench.led_count = 1U;
    bench.next_input = 0;
    bench.x = 0;
    pin_write(bench.tap, 0U);
    schedule();
}

static bool connect(void *context, uint32_t address, bool read)
{
    (void)context;
    (void)address;
    uint32_t time = (uint32_t)(get_sim_nanos() / 1000000U);
    uint32_t fault = attr_read(bench.fault_start);
    uint32_t duration = attr_read(bench.fault_duration);
    if (duration && time >= fault && time - fault < duration) {
        return false;
    }
    bench.first_write = true;
    if (read) {
        bench.sampled_x = (uint16_t)bench.x;
    }
    return true;
}

static uint8_t read_byte(void *context)
{
    (void)context;
    switch (bench.reg++) {
    case 0x75: return 0x68;
    case 0x3b: return (uint8_t)(bench.sampled_x >> 8U);
    case 0x3c: return (uint8_t)bench.sampled_x;
    case 0x3f: return 0x40;
    default: return 0;
    }
}

static bool write_byte(void *context, uint8_t data)
{
    (void)context;
    if (bench.first_write) {
        bench.reg = data;
        bench.first_write = false;
    } else {
        ++bench.reg;
    }
    return true;
}

void chip_init(void)
{
    bench.tap = pin_init("TAP", OUTPUT_LOW);
    unsigned tempo = attr_read(attr_init("tempoBpm", DEFAULT_BPM));
    bench.bpm = tempo >= 60U && tempo <= 150U ? tempo : DEFAULT_BPM;
    bench.tempo = pin_init("TEMPO", ANALOG);
    pin_dac_write(bench.tempo, (float)(bench.bpm - 60U) / 18.0f);
    bench.switch_tempo = attr_init("switchTempo", 0U);
    bench.fault_start = attr_init("faultMs", 0);
    bench.fault_duration = attr_init("faultDuration", 0);
    const timer_config_t timer = {.callback = emit_input};
    bench.timer = timer_init(&timer);
    const pin_watch_config_t watch = {.edge = RISING, .pin_change = cue_edge};
    pin_watch(pin_init("CUE", INPUT), &watch);
    const i2c_config_t bus = {
        .address = 0x68U,
        .scl = pin_init("SCL", INPUT_PULLUP),
        .sda = pin_init("SDA", INPUT_PULLUP),
        .connect = connect,
        .read = read_byte,
        .write = write_byte,
    };
    i2c_init(&bus);
}
