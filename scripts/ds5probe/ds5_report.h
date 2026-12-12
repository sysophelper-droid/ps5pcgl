/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ds5probe (docs/research/DS5PROBE.md): the DualSense's USB reports as plain C, with no
 * Windows headers, so the host tests (tests/test_ds5probe.py) compile the same code the
 * program runs. Layouts as Linux's hid-playstation and SDL's HIDAPI PS5 driver read them;
 * trigger effects as Nielk1's TriggerEffectGenerator Rev 6 (MIT) describes them, written
 * again here from the format (no code taken). Author: sysophelper <sysophelper@gmail.com>. */
#ifndef DS5_REPORT_H
#define DS5_REPORT_H
#include <stddef.h>
#include <stdint.h>

enum { DS5_VENDOR = 0x054c, DS5_PRODUCT = 0x0ce6, DS5_PRODUCT_EDGE = 0x0df2,
       DS5_USB_INPUT_SIZE = 64, DS5_BT_INPUT_SIZE = 78, DS5_USB_OUTPUT_SIZE = 48, DS5_FEATURE_SIZE = 64,
       DS5_TOUCH_W = 1920, DS5_TOUCH_H = 1080 };

/* Buttons as one mask (the report's bits 8-10 lifted into place, the hat apart). */
enum {
    DS5_SQUARE = 1u << 0, DS5_CROSS = 1u << 1, DS5_CIRCLE = 1u << 2, DS5_TRIANGLE = 1u << 3,
    DS5_L1 = 1u << 4, DS5_R1 = 1u << 5, DS5_L2 = 1u << 6, DS5_R2 = 1u << 7,
    DS5_CREATE = 1u << 8, DS5_OPTIONS = 1u << 9, DS5_L3 = 1u << 10, DS5_R3 = 1u << 11,
    DS5_PS = 1u << 12, DS5_TOUCHPAD = 1u << 13, DS5_MUTE = 1u << 14,
    DS5_UP = 1u << 16, DS5_RIGHT = 1u << 17, DS5_DOWN = 1u << 18, DS5_LEFT = 1u << 19,
};

typedef struct Ds5Touch { uint8_t down, id; uint16_t x, y; } Ds5Touch;
typedef struct Ds5Input {
    uint8_t lx, ly, rx, ry, l2, r2;   /* 0-255; sticks 0x80 centred, up/left 0 */
    uint8_t counter, hat;             /* hat 0 up .. 7 up-left, 8 none */
    uint32_t buttons;                 /* DS5_* including the hat's directions */
    int16_t gyro[3];                  /* raw: pitch, yaw, roll */
    int16_t accel[3];                 /* raw: x, y, z */
    uint32_t sensor_time;             /* a third of a microsecond each */
    Ds5Touch touch[2];
    uint8_t battery;                  /* report byte 53: level 0-10 low nibble, status high nibble */
    uint8_t bluetooth;                /* 1: read from a Bluetooth 0x31 report */
} Ds5Input;

/* Input report 1 (USB, at least 64 bytes with its id) or 0x31 (Bluetooth, 78): 0 or -1. */
int ds5_parse_input(const uint8_t *report, size_t size, Ds5Input *out);

/* Feature report 5 (calibration): the factors that turn raw readings into degrees a second
 * and g. Without it (or with a degenerate one) the nominal 1/16 degree a second and 1/8192 g. */
typedef struct Ds5Calibration {
    int valid;                        /* 1: from the report */
    int16_t gyro_bias[3];
    double gyro_scale[3];             /* degrees a second per raw unit */
    int16_t accel_bias[3];
    double accel_scale[3];            /* g per raw unit */
} Ds5Calibration;
void ds5_calibration_default(Ds5Calibration *c);
int ds5_parse_calibration(const uint8_t *report, size_t size, Ds5Calibration *c);
double ds5_gyro_dps(const Ds5Calibration *c, int axis, int16_t raw);
double ds5_accel_g(const Ds5Calibration *c, int axis, int16_t raw);

/* Trigger effects (11 bytes each: the mode, then ten numbers). Each builder returns 0, or
 * -1 for numbers outside the format's range (out then holds Off). */
void ds5_effect_off(uint8_t out[11]);
int ds5_effect_simple_feedback(uint8_t out[11], uint8_t position, uint8_t strength);           /* 0x01 */
int ds5_effect_simple_vibration(uint8_t out[11], uint8_t frequency, uint8_t amplitude, uint8_t position); /* 0x06 */
int ds5_effect_feedback(uint8_t out[11], uint8_t position, uint8_t strength);                  /* 0x21: 0-9, 1-8 */
int ds5_effect_weapon(uint8_t out[11], uint8_t start, uint8_t end, uint8_t strength);          /* 0x25: 2-7, start+1-8, 1-8 */
int ds5_effect_vibration(uint8_t out[11], uint8_t position, uint8_t amplitude, uint8_t frequency); /* 0x26: 0-9, 1-8, Hz */
int ds5_effect_limited_feedback(uint8_t out[11], uint8_t position, uint8_t strength);          /* 0x11: 0-255, 1-10 */
int ds5_effect_limited_weapon(uint8_t out[11], uint8_t start, uint8_t end, uint8_t strength);  /* 0x12: >=0x10, start..start+100, 1-10 */

/* The probe's cycle of effects (△): index 0 is Off. */
enum { DS5_EFFECT_COUNT = 8 };
const char *ds5_effect_name(unsigned index);
void ds5_effect_cycle(unsigned index, uint8_t out[11]);

/* Output report 2 (USB). What each report asks for. */
enum { DS5_OUT_MOTORS = 1u << 0, DS5_OUT_RIGHT_TRIGGER = 1u << 1, DS5_OUT_LEFT_TRIGGER = 1u << 2,
       DS5_OUT_LIGHT = 1u << 3, DS5_OUT_PLAYER_LEDS = 1u << 4 };
typedef struct Ds5Output {
    uint32_t set;                     /* DS5_OUT_*: only these fields are sent */
    uint8_t motor_right, motor_left;  /* small (high frequency), large (low frequency) */
    uint8_t right_trigger[11], left_trigger[11];
    uint8_t light[3];
    uint8_t player_leds;
} Ds5Output;
/* The report into out (size >= 48; the rest of out zeroed): its length, or 0 when out is too small. */
size_t ds5_build_output(const Ds5Output *o, uint8_t *out, size_t size);

/* The probe's light bar colours (□). */
enum { DS5_COLOUR_COUNT = 7 };
const char *ds5_colour_name(unsigned index);
void ds5_colour(unsigned index, uint8_t rgb[3]);

#endif
