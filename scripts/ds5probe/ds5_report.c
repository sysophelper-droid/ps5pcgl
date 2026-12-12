/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ds5probe: the DualSense's reports (ds5_report.h). Author: sysophelper <sysophelper@gmail.com>. */
#include "ds5_report.h"
#include <string.h>

static int16_t le16(const uint8_t *p) { return (int16_t)(uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int ds5_parse_input(const uint8_t *report, size_t size, Ds5Input *out)
{
    const uint8_t *d;
    if (!report || !out) return -1;
    memset(out, 0, sizeof(*out)); out->hat = 8;
    if (report[0] == 0x01 && size >= DS5_USB_INPUT_SIZE) d = report + 1;
    else if (report[0] == 0x31 && size >= DS5_BT_INPUT_SIZE) { d = report + 2; out->bluetooth = 1; }
    else return -1;
    out->lx = d[0]; out->ly = d[1]; out->rx = d[2]; out->ry = d[3]; out->l2 = d[4]; out->r2 = d[5]; out->counter = d[6];
    uint8_t b0 = d[7], b1 = d[8], b2 = d[9], hat = b0 & 0x0f;
    out->hat = hat <= 7 ? hat : 8;
    static const uint32_t dirs[8] = { DS5_UP, DS5_UP | DS5_RIGHT, DS5_RIGHT, DS5_DOWN | DS5_RIGHT, DS5_DOWN, DS5_DOWN | DS5_LEFT, DS5_LEFT, DS5_UP | DS5_LEFT };
    uint32_t b = hat <= 7 ? dirs[hat] : 0;
    b |= (b0 & 0x10 ? DS5_SQUARE : 0) | (b0 & 0x20 ? DS5_CROSS : 0) | (b0 & 0x40 ? DS5_CIRCLE : 0) | (b0 & 0x80 ? DS5_TRIANGLE : 0);
    b |= (b1 & 0x01 ? DS5_L1 : 0) | (b1 & 0x02 ? DS5_R1 : 0) | (b1 & 0x04 ? DS5_L2 : 0) | (b1 & 0x08 ? DS5_R2 : 0);
    b |= (b1 & 0x10 ? DS5_CREATE : 0) | (b1 & 0x20 ? DS5_OPTIONS : 0) | (b1 & 0x40 ? DS5_L3 : 0) | (b1 & 0x80 ? DS5_R3 : 0);
    b |= (b2 & 0x01 ? DS5_PS : 0) | (b2 & 0x02 ? DS5_TOUCHPAD : 0) | (b2 & 0x04 ? DS5_MUTE : 0);
    out->buttons = b;
    for (int i = 0; i < 3; i++) { out->gyro[i] = le16(d + 15 + 2 * i); out->accel[i] = le16(d + 21 + 2 * i); }
    out->sensor_time = le32(d + 27);
    for (int i = 0; i < 2; i++) {
        const uint8_t *p = d + 32 + 4 * i;
        out->touch[i].down = !(p[0] & 0x80); out->touch[i].id = p[0] & 0x7f;
        out->touch[i].x = (uint16_t)(p[1] | (p[2] & 0x0f) << 8); out->touch[i].y = (uint16_t)(p[2] >> 4 | p[3] << 4);
    }
    out->battery = d[52];
    return 0;
}

void ds5_calibration_default(Ds5Calibration *c)
{
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < 3; i++) { c->gyro_scale[i] = 1.0 / 16.0; c->accel_scale[i] = 1.0 / 8192.0; }
}

/* Linux hid-playstation's reading of the USB layout: biases, then each gyro axis's reading at
 * +/- the stated speed (pitch, yaw, roll), the speeds, then each accelerometer axis at +/- 1 g. */
int ds5_parse_calibration(const uint8_t *r, size_t size, Ds5Calibration *c)
{
    ds5_calibration_default(c);
    if (!r || size < 35 || r[0] != 0x05) return -1;
    Ds5Calibration t; ds5_calibration_default(&t);
    int speed2x = le16(r + 19) + le16(r + 21);
    for (int i = 0; i < 3; i++) {
        int bias = le16(r + 1 + 2 * i), plus = le16(r + 7 + 4 * i), minus = le16(r + 9 + 4 * i);
        int denom = (plus - bias < 0 ? bias - plus : plus - bias) + (minus - bias < 0 ? bias - minus : minus - bias);
        if (!denom || speed2x <= 0) return -1;
        t.gyro_bias[i] = (int16_t)bias; t.gyro_scale[i] = (double)speed2x / denom;
        int aplus = le16(r + 23 + 4 * i), aminus = le16(r + 25 + 4 * i), range = aplus - aminus;
        if (range <= 0) return -1;
        t.accel_bias[i] = (int16_t)(aplus - range / 2); t.accel_scale[i] = 2.0 / range;
    }
    t.valid = 1; *c = t;
    return 0;
}
double ds5_gyro_dps(const Ds5Calibration *c, int axis, int16_t raw) { return (raw - c->gyro_bias[axis]) * c->gyro_scale[axis]; }
double ds5_accel_g(const Ds5Calibration *c, int axis, int16_t raw) { return (raw - c->accel_bias[axis]) * c->accel_scale[axis]; }

/* ---------- trigger effects ---------- */
void ds5_effect_off(uint8_t out[11]) { memset(out, 0, 11); out[0] = 0x05; }
static void zones(uint8_t out[11], uint8_t mode, uint8_t position, uint8_t value)
{
    uint32_t active = 0, packed = 0;
    for (int i = position; i < 10; i++) { packed |= (uint32_t)(value & 7) << (3 * i); active |= 1u << i; }
    memset(out, 0, 11); out[0] = mode;
    out[1] = (uint8_t)active; out[2] = (uint8_t)(active >> 8);
    for (int i = 0; i < 4; i++) out[3 + i] = (uint8_t)(packed >> (8 * i));
}
int ds5_effect_simple_feedback(uint8_t out[11], uint8_t position, uint8_t strength)
{ memset(out, 0, 11); out[0] = 0x01; out[1] = position; out[2] = strength; return 0; }
int ds5_effect_simple_vibration(uint8_t out[11], uint8_t frequency, uint8_t amplitude, uint8_t position)
{ memset(out, 0, 11); out[0] = 0x06; out[1] = frequency; out[2] = amplitude; out[3] = position; return 0; }
int ds5_effect_feedback(uint8_t out[11], uint8_t position, uint8_t strength)
{
    if (position > 9 || strength > 8) { ds5_effect_off(out); return -1; }
    if (!strength) { ds5_effect_off(out); return 0; }
    zones(out, 0x21, position, (uint8_t)(strength - 1));
    return 0;
}
int ds5_effect_weapon(uint8_t out[11], uint8_t start, uint8_t end, uint8_t strength)
{
    if (start > 7 || start < 2 || end > 8 || end <= start || strength > 8) { ds5_effect_off(out); return -1; }
    if (!strength) { ds5_effect_off(out); return 0; }
    uint16_t z = (uint16_t)(1u << start | 1u << end);
    memset(out, 0, 11); out[0] = 0x25; out[1] = (uint8_t)z; out[2] = (uint8_t)(z >> 8); out[3] = (uint8_t)(strength - 1);
    return 0;
}
int ds5_effect_vibration(uint8_t out[11], uint8_t position, uint8_t amplitude, uint8_t frequency)
{
    if (position > 9 || amplitude > 8) { ds5_effect_off(out); return -1; }
    if (!amplitude || !frequency) { ds5_effect_off(out); return 0; }
    zones(out, 0x26, position, (uint8_t)(amplitude - 1));
    out[9] = frequency;
    return 0;
}
int ds5_effect_limited_feedback(uint8_t out[11], uint8_t position, uint8_t strength)
{
    if (strength > 10) { ds5_effect_off(out); return -1; }
    if (!strength) { ds5_effect_off(out); return 0; }
    memset(out, 0, 11); out[0] = 0x11; out[1] = position; out[2] = strength;
    return 0;
}
int ds5_effect_limited_weapon(uint8_t out[11], uint8_t start, uint8_t end, uint8_t strength)
{
    if (start < 0x10 || end < start || start + 100 < end || strength > 10) { ds5_effect_off(out); return -1; }
    if (!strength) { ds5_effect_off(out); return 0; }
    memset(out, 0, 11); out[0] = 0x12; out[1] = start; out[2] = end; out[3] = strength;
    return 0;
}

static const char *const effect_names[DS5_EFFECT_COUNT] = {
    "Off 0x05", "Simple_Feedback 0x01 (SDL)", "Simple_Vibration 0x06 (SDL)", "Feedback 0x21",
    "Weapon 0x25", "Vibration 0x26", "Limited_Feedback 0x11", "Limited_Weapon 0x12",
};
const char *ds5_effect_name(unsigned index) { return index < DS5_EFFECT_COUNT ? effect_names[index] : "?"; }
void ds5_effect_cycle(unsigned index, uint8_t out[11])
{
    switch (index) {
    case 1: ds5_effect_simple_feedback(out, 0, 110); break;          /* SDL testgamecontroller: constant resistance */
    case 2: ds5_effect_simple_vibration(out, 15, 63, 128); break;    /* SDL testgamecontroller: resistance and vibration */
    case 3: ds5_effect_feedback(out, 3, 8); break;                   /* firm from a third of the pull */
    case 4: ds5_effect_weapon(out, 2, 6, 8); break;                  /* a trigger that gives way */
    case 5: ds5_effect_vibration(out, 0, 8, 30); break;              /* 30 Hz all the way */
    case 6: ds5_effect_limited_feedback(out, 0x40, 10); break;
    case 7: ds5_effect_limited_weapon(out, 0x30, 0x80, 10); break;
    default: ds5_effect_off(out); break;
    }
}

/* ---------- output report 2 ---------- */
size_t ds5_build_output(const Ds5Output *o, uint8_t *r, size_t size)
{
    if (!o || !r || size < DS5_USB_OUTPUT_SIZE) return 0;
    memset(r, 0, size);
    r[0] = 0x02;
    if (o->set & DS5_OUT_MOTORS) { r[1] |= 0x01 | 0x02; r[3] = o->motor_right; r[4] = o->motor_left; }   /* compatible vibration + haptics select */
    if (o->set & DS5_OUT_RIGHT_TRIGGER) { r[1] |= 0x04; memcpy(r + 11, o->right_trigger, 11); }
    if (o->set & DS5_OUT_LEFT_TRIGGER) { r[1] |= 0x08; memcpy(r + 22, o->left_trigger, 11); }
    if (o->set & DS5_OUT_LIGHT) { r[2] |= 0x04; memcpy(r + 45, o->light, 3); }
    if (o->set & DS5_OUT_PLAYER_LEDS) { r[2] |= 0x10; r[44] = o->player_leds; }
    return DS5_USB_OUTPUT_SIZE;
}

static const struct { const char *name; uint8_t rgb[3]; } colours[DS5_COLOUR_COUNT] = {
    { "czerwony", { 255, 0, 0 } }, { "zielony", { 0, 255, 0 } }, { "niebieski", { 0, 0, 255 } },
    { "bialy", { 255, 255, 255 } }, { "zolty", { 255, 200, 0 } }, { "fioletowy", { 160, 0, 255 } }, { "wylaczony", { 0, 0, 0 } },
};
const char *ds5_colour_name(unsigned index) { return index < DS5_COLOUR_COUNT ? colours[index].name : "?"; }
void ds5_colour(unsigned index, uint8_t rgb[3]) { memcpy(rgb, colours[index < DS5_COLOUR_COUNT ? index : 0].rgb, 3); }
