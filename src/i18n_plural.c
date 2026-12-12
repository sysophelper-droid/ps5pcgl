/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(i18n): CLDR plural rules for whole numbers | Reguły liczby mnogiej CLDR dla liczb całkowitych */
/* CLDR plural rules for whole numbers (docs/I18N.md, design section 2.3). A new rule = one function + one row; the
 * same rules live in scripts/i18n.py (RULES) for the file checks. No expression interpreter. */
#include "i18n.h"
#include <string.h>

#define B(c) (1u << (c))
static int r_pl(uint64_t n){uint64_t a=n%10u,b=n%100u;return n==1u?I18N_ONE:a>=2u&&a<=4u&&!(b>=12u&&b<=14u)?I18N_FEW:I18N_MANY;}
static int r_en(uint64_t n){return n==1u?I18N_ONE:I18N_OTHER;}
static int r_es(uint64_t n){return n==1u?I18N_ONE:n&&n%1000000u==0u?I18N_MANY:I18N_OTHER;}
static int r_fr(uint64_t n){return n<=1u?I18N_ONE:n%1000000u==0u?I18N_MANY:I18N_OTHER;}
static int r_ru(uint64_t n){uint64_t a=n%10u,b=n%100u;return a==1u&&b!=11u?I18N_ONE:a>=2u&&a<=4u&&!(b>=12u&&b<=14u)?I18N_FEW:I18N_MANY;}
static int r_hr(uint64_t n){int c=r_ru(n);return c==I18N_MANY?I18N_OTHER:c;}
static int r_cs(uint64_t n){return n==1u?I18N_ONE:n>=2u&&n<=4u?I18N_FEW:I18N_OTHER;}
static int r_sl(uint64_t n){uint64_t b=n%100u;return b==1u?I18N_ONE:b==2u?I18N_TWO:b==3u||b==4u?I18N_FEW:I18N_OTHER;}
static int r_ro(uint64_t n){uint64_t b=n%100u;return n==1u?I18N_ONE:n==0u||(b>=1u&&b<=19u)?I18N_FEW:I18N_OTHER;}
static int r_none(uint64_t n){(void)n;return I18N_OTHER;}
static const struct { const char *name; int (*select)(uint64_t); unsigned required, optional; } RULES[I18N_RULE_COUNT]={
    [I18N_RULE_PL]={"pl",r_pl,B(I18N_ONE)|B(I18N_FEW)|B(I18N_MANY),B(I18N_OTHER)},
    [I18N_RULE_EN]={"en",r_en,B(I18N_ONE)|B(I18N_OTHER),0},
    [I18N_RULE_ES]={"es",r_es,B(I18N_ONE)|B(I18N_MANY)|B(I18N_OTHER),0},
    [I18N_RULE_FR]={"fr",r_fr,B(I18N_ONE)|B(I18N_MANY)|B(I18N_OTHER),0},
    [I18N_RULE_RU]={"ru",r_ru,B(I18N_ONE)|B(I18N_FEW)|B(I18N_MANY),B(I18N_OTHER)},
    [I18N_RULE_HR]={"hr",r_hr,B(I18N_ONE)|B(I18N_FEW)|B(I18N_OTHER),0},
    [I18N_RULE_CS]={"cs",r_cs,B(I18N_ONE)|B(I18N_FEW)|B(I18N_OTHER),0},
    [I18N_RULE_SL]={"sl",r_sl,B(I18N_ONE)|B(I18N_TWO)|B(I18N_FEW)|B(I18N_OTHER),0},
    [I18N_RULE_RO]={"ro",r_ro,B(I18N_ONE)|B(I18N_FEW)|B(I18N_OTHER),0},
    [I18N_RULE_NONE]={"none",r_none,B(I18N_OTHER),0}};
int i18n_plural_rule(const char *name){if(name)for(int i=0;i<I18N_RULE_COUNT;++i)if(!strcmp(name,RULES[i].name))return i;return -1;}
const char *i18n_plural_rule_name(int rule){return rule>=0&&rule<I18N_RULE_COUNT?RULES[rule].name:"";}
int i18n_plural_select(int rule,uint64_t n){return rule>=0&&rule<I18N_RULE_COUNT?RULES[rule].select(n):I18N_OTHER;}
unsigned i18n_plural_required(int rule){return rule>=0&&rule<I18N_RULE_COUNT?RULES[rule].required:0u;}
unsigned i18n_plural_allowed(int rule){return rule>=0&&rule<I18N_RULE_COUNT?RULES[rule].required|RULES[rule].optional:0u;}
