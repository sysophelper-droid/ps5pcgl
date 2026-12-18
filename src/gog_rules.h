/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): Product rules for offline setup and launch | Reguły produktów dla instalacji offline i uruchamiania */
#ifndef PS5PCGL_GOG_RULES_H
#define PS5PCGL_GOG_RULES_H
#include <stdint.h>

typedef struct {
    uint64_t product;
    const char *executable,*ini,*launcher,*task;
    enum {GOG_RULE_ALIASES,GOG_RULE_MAP_HANDOFF} rule;
} GogRule;
static const GogRule gog_rules[]={
    {.product=1207658891,.executable="IWD2.exe",.ini="icewind2.ini",.rule=GOG_RULE_ALIASES},
    {.product=1207659068,.executable="System/DX2Main.exe",.launcher="System/Ion Launcher.exe",
     .task="-NoIMeanItReally",.rule=GOG_RULE_MAP_HANDOFF}
};
#endif
