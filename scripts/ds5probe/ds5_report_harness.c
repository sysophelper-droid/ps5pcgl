/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of tests/test_ds5probe.py: ds5_report.c against the runtime's own DualSense
 * (pw_dualsense.h, cut from the fork patches by the test and put on the include path).
 * Commands on stdin, one per line; answers on stdout, one line each:
 *   effects                      every builder over a grid: "<name> <args> rc <hex>"
 *   cycle                        the probe's cycle: "<i> <hex> <runtime mode> <runtime data hex>"
 *   input <c> <buttons> <lx> <ly> <rx> <ry> <l2> <r2> <touches> <x0> <y0> <id0> <x1> <y1> <id1> <g0> <g1> <g2> <a0> <a1> <a2> <us> <counter>
 *                                the runtime's report 1 for that scePad state, then ds5_parse_input:
 *                                "<hex> | lx ly rx ry l2 r2 counter hat buttons g0 g1 g2 a0 a1 a2 time d0 id0 x0 y0 d1 id1 x1 y1 battery bt"
 *   parse <hex>                  ds5_parse_input of raw bytes: "rc <rc> | fields as above"
 *   output <set> <mr> <ml> <r,g,b> <leds> <right effect index> <left effect index>
 *                                ds5_build_output, then the runtime's pw_dualsense_parse_output:
 *                                "<hex> | asked <0/1> set <mask> small <u> large <u> light <rrggbb> leds <u> r2 <hex> l2 <hex>"
 *   calibration [hex]            ds5_parse_calibration of the runtime's feature 5 (or of hex):
 *                                "rc <rc> valid <v> gyro <s0> <s1> <s2> bias <b0> <b1> <b2> accel <s0> <s1> <s2> bias <b0> <b1> <b2>" */
#include "ds5_report.h"
#include "pw_dualsense.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void hex(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) printf(i ? " %02x" : "%02x", p[i]); }
static size_t unhex(const char *s, uint8_t *out, size_t max)
{
    size_t n = 0; unsigned v;
    while (n < max && sscanf(s, " %2x", &v) == 1) { out[n++] = (uint8_t)v; while (*s == ' ') s++; s += 2; }
    return n;
}
static void fields(const Ds5Input *in)
{
    printf("%u %u %u %u %u %u %u %u %lu %d %d %d %d %d %d %lu %u %u %u %u %u %u %u %u %u %u", in->lx, in->ly, in->rx, in->ry, in->l2, in->r2, in->counter,
           in->hat, (unsigned long)in->buttons, in->gyro[0], in->gyro[1], in->gyro[2], in->accel[0], in->accel[1], in->accel[2], (unsigned long)in->sensor_time,
           in->touch[0].down, in->touch[0].id, in->touch[0].x, in->touch[0].y, in->touch[1].down, in->touch[1].id, in->touch[1].x, in->touch[1].y, in->battery, in->bluetooth);
}
static void effect_line(const char *name, int a, int b, int c, int rc, const uint8_t e[11])
{ printf("%s %d %d %d rc %d ", name, a, b, c, rc); hex(e, 11); printf("\n"); }

int main(void)
{
    char line[4096];
    while (fgets(line, sizeof(line), stdin)) {
        uint8_t e[11];
        if (!strncmp(line, "effects", 7)) {
            for (int p = 0; p <= 10; p++) for (int s = 0; s <= 9; s++) effect_line("feedback", p, s, 0, ds5_effect_feedback(e, (uint8_t)p, (uint8_t)s), e);
            for (int a = 0; a <= 9; a++) for (int b = 0; b <= 9; b++) for (int s = 0; s <= 9; s++) effect_line("weapon", a, b, s, ds5_effect_weapon(e, (uint8_t)a, (uint8_t)b, (uint8_t)s), e);
            for (int p = 0; p <= 10; p++) for (int a = 0; a <= 9; a++) for (int f = 0; f <= 255; f += 51) effect_line("vibration", p, a, f, ds5_effect_vibration(e, (uint8_t)p, (uint8_t)a, (uint8_t)f), e);
            for (int p = 0; p <= 255; p += 15) for (int s = 0; s <= 11; s++) effect_line("limited_feedback", p, s, 0, ds5_effect_limited_feedback(e, (uint8_t)p, (uint8_t)s), e);
            for (int a = 0; a <= 255; a += 15) for (int b = 0; b <= 255; b += 17) for (int s = 0; s <= 11; s += 1) effect_line("limited_weapon", a, b, s, ds5_effect_limited_weapon(e, (uint8_t)a, (uint8_t)b, (uint8_t)s), e);
            effect_line("simple_feedback", 0, 110, 0, ds5_effect_simple_feedback(e, 0, 110), e);
            effect_line("simple_vibration", 15, 63, 128, ds5_effect_simple_vibration(e, 15, 63, 128), e);
            printf("end\n");
        } else if (!strncmp(line, "cycle", 5)) {
            for (unsigned i = 0; i < DS5_EFFECT_COUNT; i++) {
                PwDualSenseTrigger t; ds5_effect_cycle(i, e); pw_dualsense_trigger(e, &t);
                printf("%u ", i); hex(e, 11); printf(" %u ", (unsigned)t.mode); hex(t.data, sizeof(t.data)); printf(" %s\n", ds5_effect_name(i));
            }
            printf("end\n");
        } else if (!strncmp(line, "input ", 6)) {
            PwDualSenseState s; memset(&s, 0, sizeof(s));
            unsigned c, b, v[8], x0, y0, i0, x1, y1, i1, counter; float g[3], a[3]; unsigned long long us;
            if (sscanf(line + 6, "%u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %f %f %f %f %f %f %llu %u", &c, &b, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
                       &x0, &y0, &i0, &x1, &y1, &i1, &g[0], &g[1], &g[2], &a[0], &a[1], &a[2], &us, &counter) != 23) { printf("bad\n"); continue; }
            s.connected = c; s.buttons = b; s.lx = (uint8_t)v[0]; s.ly = (uint8_t)v[1]; s.rx = (uint8_t)v[2]; s.ry = (uint8_t)v[3]; s.l2 = (uint8_t)v[4]; s.r2 = (uint8_t)v[5];
            s.touches = (uint8_t)v[6]; s.touch_x[0] = (uint16_t)x0; s.touch_y[0] = (uint16_t)y0; s.touch_id[0] = (uint8_t)i0;
            s.touch_x[1] = (uint16_t)x1; s.touch_y[1] = (uint16_t)y1; s.touch_id[1] = (uint8_t)i1;
            for (int k = 0; k < 3; k++) { s.gyro[k] = g[k]; s.accel[k] = a[k]; }
            s.timestamp_us = us;
            uint8_t r[PW_DUALSENSE_INPUT_SIZE]; Ds5Input in;
            pw_dualsense_input(&s, (uint8_t)counter, r);
            int rc = ds5_parse_input(r, sizeof(r), &in);
            hex(r, sizeof(r)); printf(" | rc %d ", rc); fields(&in); printf("\n");
        } else if (!strncmp(line, "parse ", 6)) {
            uint8_t r[256]; size_t n = unhex(line + 6, r, sizeof(r)); Ds5Input in;
            int rc = ds5_parse_input(r, n, &in);
            printf("rc %d | ", rc); fields(&in); printf("\n");
        } else if (!strncmp(line, "output ", 7)) {
            Ds5Output o; memset(&o, 0, sizeof(o)); unsigned set, mr, ml, rgb[3], leds, ri, li;
            if (sscanf(line + 7, "%u %u %u %u,%u,%u %u %u %u", &set, &mr, &ml, &rgb[0], &rgb[1], &rgb[2], &leds, &ri, &li) != 9) { printf("bad\n"); continue; }
            o.set = set; o.motor_right = (uint8_t)mr; o.motor_left = (uint8_t)ml; for (int k = 0; k < 3; k++) o.light[k] = (uint8_t)rgb[k];
            o.player_leds = (uint8_t)leds; ds5_effect_cycle(ri, o.right_trigger); ds5_effect_cycle(li, o.left_trigger);
            uint8_t r[64]; size_t n = ds5_build_output(&o, r, sizeof(r));
            PwDualSenseOutput out; memset(&out, 0, sizeof(out));
            int asked = pw_dualsense_parse_output(r, n, &out);
            hex(r, n); printf(" | asked %d set %u small %u large %u light %02x%02x%02x leds %u r2 ", asked, (unsigned)out.set, out.motor_small, out.motor_large,
                              out.light[0], out.light[1], out.light[2], out.player_leds);
            hex(out.trigger[1], 11); printf(" l2 "); hex(out.trigger[0], 11); printf("\n");
        } else if (!strncmp(line, "calibration", 11)) {
            uint8_t f[PW_DUALSENSE_FEATURE_SIZE]; size_t n;
            if (line[11] == ' ') n = unhex(line + 12, f, sizeof(f)); else n = pw_dualsense_feature(0x05, f, sizeof(f));
            Ds5Calibration c; int rc = ds5_parse_calibration(f, n, &c);
            printf("rc %d valid %d gyro %.9f %.9f %.9f bias %d %d %d accel %.12f %.12f %.12f bias %d %d %d\n", rc, c.valid, c.gyro_scale[0], c.gyro_scale[1], c.gyro_scale[2],
                   c.gyro_bias[0], c.gyro_bias[1], c.gyro_bias[2], c.accel_scale[0], c.accel_scale[1], c.accel_scale[2], c.accel_bias[0], c.accel_bias[1], c.accel_bias[2]);
        }
        fflush(stdout);
    }
    return 0;
}
