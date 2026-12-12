/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Playtime text formatting (missing is never zero) | Formatowanie tekstu czasu gry (brak danych to nie zero) */
#include "playtime_display.h"
#include "i18n.h"
int playtime_display_format(int known,uint32_t minutes,char output[PLAYTIME_TEXT_BYTES])
{
    if(!output||(known!=0&&known!=1))return -1;
    (void)i18n_playtime(known,minutes,output,PLAYTIME_TEXT_BYTES);   /* active language (UI thread) */
    return 0;
}
