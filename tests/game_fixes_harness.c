/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness of src/game_fixes.c (tests/test_game_fixes.py): game_fixes_harness <scenario> [<work folder>]
 * Scenarios: table (the generated table: order, limits, every row as the runtime takes it), lookup, env, dll, args, render,
 * prefix. One JSON line: {"ok":true|false,"failed":"<check>","line":N,"managed_end":bytes}. */
#include "game_fixes.h"
#include "diagnostics.h"
#include "game_id.h"
#include "memory_budget.h"
#include "prospero_env.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "game_fixes_data.h"

/* runtime_prospero.c reports through diagnostics: nothing to record here (game_fixes.c itself emits none). */
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static const char *failed;static int failed_line;
#define CHECK(c) do{if(!(c)&&!failed){failed=#c;failed_line=__LINE__;}}while(0)

static int present_answer;static char present_asked[64];
static int present(void *context,const char *dll){(void)context;snprintf(present_asked,sizeof(present_asked),"%s",dll);return present_answer;}

static int order(const GameFixGame *a,const GameFixGame *b)
{
    if(a->provider!=b->provider) return a->provider<b->provider?-1:1;
    if(a->number!=b->number) return a->number<b->number?-1:1;
    return strcmp(a->name?a->name:"",b->name?b->name:"");
}
static void spec_for(RuntimeLaunchSpec *s,uint8_t graphics)
{
    runtime_spec_init(s);s->appid=220;s->arch=64;s->graphics=graphics;
    snprintf(s->install_dir,sizeof(s->install_dir),"/data/games/x");snprintf(s->executable,sizeof(s->executable),"game.exe");
}
static void scenario_table(void)
{
    CHECK(GAME_FIXES_DATA_GAMES>0&&GAME_FIXES_DATA_ROWS>=GAME_FIXES_DATA_GAMES);
    unsigned next=0;
    for(unsigned i=0;i<GAME_FIXES_DATA_GAMES;++i) {
        const GameFixGame *g=&game_fixes_games[i];
        CHECK(g->provider==PROVIDER_STEAM||g->provider==PROVIDER_GOG||g->provider==PROVIDER_EPIC);
        CHECK(i==0||order(&game_fixes_games[i-1],g)<0);                        /* sorted, each game once */
        CHECK(g->first==next&&g->count>=1&&g->count<=GAME_FIXES_PER_GAME);     /* rows contiguous, in index order */
        next=g->first+g->count;
        GameFixKey k={g->provider,g->number,g->name};const GameFix *rows;
        /* (this file has its own copy of the static table: compare contents, not addresses) */
        CHECK(game_fixes_find(&k,&rows)==g->count&&rows);
        for(unsigned r=0;rows&&r<g->count;++r){const GameFix *a=&rows[r],*b=&game_fixes_rows[g->first+r];
            CHECK(a->kind==b->kind&&!strcmp(a->key,b->key)&&!strcmp(a->name,b->name)&&!strcmp(a->value,b->value));}
        unsigned env=0;size_t words=0,dll=0;char text[257]="";
        for(unsigned r=g->first;r<g->first+g->count;++r) {
            const GameFix *f=&game_fixes_rows[r];char line[RUNTIME_ENV_SIZE];
            CHECK(f->kind>=GAME_FIX_ENV&&f->kind<=GAME_FIX_REG_SYSTEM&&f->key&&f->name&&f->value);
            if(f->kind==GAME_FIX_ENV){++env;snprintf(line,sizeof(line),"%s=%s",f->key,f->value);
                CHECK(prospero_env_check(line,0)==PROSPERO_ENV_OK&&strncmp(line,"LC_ALL=",7)&&strncmp(line,"WINE_D3D_CONFIG=",16));}
            if(f->kind==GAME_FIX_DLL){CHECK(runtime_dll_overrides_set(text,sizeof(text),f->key,f->value)==0);dll=strlen(text);}
            if(f->kind==GAME_FIX_ARGS){words+=strlen(f->value)+(words?1:0);CHECK(f->value[0]&&f->value[0]!=' ');}
            if(f->kind==GAME_FIX_REG_USER||f->kind==GAME_FIX_REG_SYSTEM){
                CHECK(f->key[0]&&strlen(f->key)<RUNTIME_REG_KEY_LIMIT&&strlen(f->name)<RUNTIME_REG_NAME_LIMIT&&strlen(f->value)<RUNTIME_REG_DATA_LIMIT);
                CHECK(!strpbrk(f->name,"\"\\=")&&(!f->name[0])==(!f->value[0]));}
        }
        CHECK(env<=GAME_FIXES_ENV_PER_GAME&&words<=GAME_FIXES_ARGS_MAX&&dll<=GAME_FIXES_DLL_MAX);
    }
    CHECK(next==GAME_FIXES_DATA_ROWS);
    CHECK(game_fixes_games[GAME_FIXES_DATA_GAMES].provider==255&&game_fixes_rows[GAME_FIXES_DATA_ROWS].kind==0);
}
static void scenario_lookup(void)
{
    const GameFix *rows=(const GameFix *)1;
    /* Bad keys: none, local games, Steam 0 / above 28 bits, GOG 0 / above 32 bits, Epic without or with a bad appName. */
    CHECK(game_fixes_find(NULL,&rows)==0);
    GameFixKey bad[]={{PROVIDER_LOCAL,5,NULL},{PROVIDER_STEAM,0,NULL},{PROVIDER_STEAM,1u<<28,NULL},{PROVIDER_GOG,0,NULL},
                      {PROVIDER_GOG,0x100000000ull,NULL},{PROVIDER_EPIC,0,NULL},{PROVIDER_EPIC,0,""},{PROVIDER_EPIC,0,"a b"},
                      {PROVIDER_EPIC,0,"0123456789012345678901234567890123456789012345678901234567890123"},{9,1,NULL}};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);++i){rows=(const GameFix *)1;CHECK(game_fixes_find(&bad[i],&rows)==0&&rows==NULL);}
    CHECK(game_fixes_find(&bad[0],NULL)==0);
    /* A table of our own: Steam, GOG and Epic games, the Epic ones by appName (case matters). */
    static const GameFix t_rows[]={{GAME_FIX_ARGS,"","","-a"},{GAME_FIX_ARGS,"","","-b"},{GAME_FIX_DLL,"winmm","","n,b"},
                                   {GAME_FIX_ENV,"PW_X","","1"},{GAME_FIX_ARGS,"","","-e"},{GAME_FIX_ARGS,"","","-f"},{0,"","",""}};
    static const GameFixGame t_games[]={{PROVIDER_STEAM,10,NULL,0,2},{PROVIDER_STEAM,4000000,NULL,2,1},{PROVIDER_EPIC,0,"Alpha",3,1},
                                        {PROVIDER_EPIC,0,"alpha",4,1},{PROVIDER_GOG,1207658752ull,NULL,5,1},{255,0,NULL,0,0}};
    game_fixes_table_for_test(t_games,5,t_rows);
    GameFixKey k={PROVIDER_STEAM,10,"ignored"};CHECK(game_fixes_find(&k,&rows)==2&&rows==&t_rows[0]);
    k.number=4000000;CHECK(game_fixes_find(&k,&rows)==1&&rows==&t_rows[2]);
    k.number=11;CHECK(game_fixes_find(&k,&rows)==0&&!rows);
    k=(GameFixKey){PROVIDER_EPIC,77,"alpha"};CHECK(game_fixes_find(&k,&rows)==1&&rows==&t_rows[4]);   /* number ignored for Epic */
    k.name="Alpha";CHECK(game_fixes_find(&k,&rows)==1&&rows==&t_rows[3]);
    k.name="Beta";CHECK(game_fixes_find(&k,&rows)==0);
    k=(GameFixKey){PROVIDER_GOG,1207658752ull,NULL};CHECK(game_fixes_find(&k,&rows)==1&&rows==&t_rows[5]);
    k.number=10;CHECK(game_fixes_find(&k,&rows)==0);   /* a Steam id is not a GOG id */
    /* An index entry with more rows than the limit is refused, not read past. */
    static const GameFixGame t_big[]={{PROVIDER_STEAM,10,NULL,0,GAME_FIXES_PER_GAME+1},{255,0,NULL,0,0}};
    game_fixes_table_for_test(t_big,1,t_rows);k=(GameFixKey){PROVIDER_STEAM,10,NULL};CHECK(game_fixes_find(&k,&rows)==0);
    game_fixes_table_for_test(NULL,0,NULL);
    /* The generated table: a known Steam game and a known GOG game; empty table border ids. */
    k=(GameFixKey){PROVIDER_STEAM,63710,NULL};CHECK(game_fixes_find(&k,&rows)==2&&rows[0].kind==GAME_FIX_DLL);
    k=(GameFixKey){PROVIDER_GOG,1580232252ull,NULL};CHECK(game_fixes_find(&k,&rows)==2);
    k=(GameFixKey){PROVIDER_STEAM,1,NULL};CHECK(game_fixes_find(&k,&rows)==0);
    k=(GameFixKey){PROVIDER_STEAM,GAME_ID_LOCAL_MAX,NULL};CHECK(game_fixes_find(&k,&rows)==0);
    CHECK(game_fixes_off("PW_GAME_FIXES=0")&&!game_fixes_off("PW_GAME_FIXES=1")&&!game_fixes_off(NULL)&&!game_fixes_off("PW_GAME_FIXES=00"));
    CHECK(prospero_env_check(GAME_FIXES_OFF_ENTRY,0)==PROSPERO_ENV_OK);   /* the way back is a line the profile editor takes */
}
static void scenario_env(void)
{
    static const GameFix rows[]={{GAME_FIX_ENV,"MESA_EXTENSION_MAX_YEAR","","2003"},{GAME_FIX_ENV,"DXVK_ASYNC","","1"},
                                 {GAME_FIX_ENV,"VKD3D_CONFIG","","dxr"}};
    RuntimeLaunchSpec s;GameFixContext c={0};unsigned bits;
    /* OpenGL: the Mesa line goes in, the DXVK one acts on nothing there, the third is past the per-game limit. */
    spec_for(&s,RUNTIME_GFX_OPENGL);bits=game_fixes_spec(rows,3,&c,&s);
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_ENV)&&s.env_count==1&&!strcmp(s.env[0],"MESA_EXTENSION_MAX_YEAR=2003"));
    /* DXVK: only the DXVK line; a recipe's DXVK options (skip_dxvk) make it give way. */
    spec_for(&s,RUNTIME_GFX_DXVK);bits=game_fixes_spec(rows,3,&c,&s);
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_ENV)&&s.env_count==1&&!strcmp(s.env[0],"DXVK_ASYNC=1"));
    spec_for(&s,RUNTIME_GFX_DXVK);c.skip_dxvk=1;bits=game_fixes_spec(rows,3,&c,&s);
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_YIELDED)&&s.env_count==0);c.skip_dxvk=0;
    /* AUTO (the title decides): both lines of the first two rows. */
    spec_for(&s,RUNTIME_GFX_AUTO);bits=game_fixes_spec(rows,3,&c,&s);
    CHECK((bits&GAME_FIXES_ENV)&&s.env_count==2);
    /* The profile's own line wins (explicit profile > table), even with another value. */
    spec_for(&s,RUNTIME_GFX_OPENGL);snprintf(s.env[s.env_count++],RUNTIME_ENV_SIZE,"MESA_EXTENSION_MAX_YEAR=2008");
    bits=game_fixes_spec(rows,3,&c,&s);
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_YIELDED)&&s.env_count==1&&!strcmp(s.env[0],"MESA_EXTENSION_MAX_YEAR=2008"));
    /* A name that only starts the same is another name. */
    spec_for(&s,RUNTIME_GFX_OPENGL);snprintf(s.env[s.env_count++],RUNTIME_ENV_SIZE,"MESA_EXTENSION_MAX_YEAR_X=1");
    CHECK(game_fixes_spec(rows,3,&c,&s)&GAME_FIXES_ENV);
    /* Reserve: lines kept for the launch's own later lines. 3 used + 1 + 1 reserved = 5 fits; 4 used does not. */
    spec_for(&s,RUNTIME_GFX_OPENGL);for(unsigned i=0;i<3;++i) snprintf(s.env[s.env_count++],RUNTIME_ENV_SIZE,"PW_L%u=1",i);
    c.reserve=1;bits=game_fixes_spec(rows,3,&c,&s);CHECK((bits&GAME_FIXES_ENV)&&s.env_count==4);
    spec_for(&s,RUNTIME_GFX_OPENGL);for(unsigned i=0;i<4;++i) snprintf(s.env[s.env_count++],RUNTIME_ENV_SIZE,"PW_L%u=1",i);
    bits=game_fixes_spec(rows,3,&c,&s);CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_LEFT_OUT)&&s.env_count==4);
    c.reserve=0;spec_for(&s,RUNTIME_GFX_OPENGL);for(unsigned i=0;i<5;++i) snprintf(s.env[s.env_count++],RUNTIME_ENV_SIZE,"PW_L%u=1",i);
    CHECK(game_fixes_spec(rows,3,&c,&s)==(GAME_FIXES_FOUND|GAME_FIXES_LEFT_OUT)&&s.env_count==5);
    /* VKD3D_ only with Direct3D 12 and a runtime that takes VKD3D_ lines (RUNTIME_CAP_VKD3D_ENV). */
    static const GameFix vk[]={{GAME_FIX_ENV,"VKD3D_CONFIG","","dxr"}};
    spec_for(&s,RUNTIME_GFX_D3D12);CHECK(game_fixes_spec(vk,1,&c,&s)==GAME_FIXES_FOUND&&s.env_count==0);
    c.caps=RUNTIME_CAP_VKD3D_ENV;spec_for(&s,RUNTIME_GFX_D3D12);CHECK(game_fixes_spec(vk,1,&c,&s)&GAME_FIXES_ENV);
    /* A row the runtime would refuse (outside the families, a value with a space, the HUD while show_fps) never goes in. */
    static const GameFix badenv[]={{GAME_FIX_ENV,"WINE_HEAP_DELAY_FREE","","1"},{GAME_FIX_ENV,"PW_X","","a b"}};
    spec_for(&s,RUNTIME_GFX_AUTO);CHECK(game_fixes_spec(badenv,2,&c,&s)==GAME_FIXES_FOUND&&s.env_count==0);
    static const GameFix hud[]={{GAME_FIX_ENV,"DXVK_HUD","","fps"}};
    spec_for(&s,RUNTIME_GFX_DXVK);s.show_fps=1;CHECK(game_fixes_spec(hud,1,&c,&s)==GAME_FIXES_FOUND&&s.env_count==0);
    /* Bad calls. */
    CHECK(game_fixes_spec(NULL,1,&c,&s)==0&&game_fixes_spec(rows,0,&c,&s)==0);
    CHECK(game_fixes_spec(rows,GAME_FIXES_PER_GAME+1,&c,&s)==0&&game_fixes_spec(rows,1,&c,NULL)==0);
}
static void scenario_dll(void)
{
    static const GameFix rows[]={{GAME_FIX_DLL,"*dsound","","b"},{GAME_FIX_DLL,"ddraw","","n,b"},{GAME_FIX_DLL,"d3dx9_43","","n"},
                                 {GAME_FIX_DLL,"libglesv2","",""}};
    RuntimeLaunchSpec s;GameFixContext c={0};unsigned bits;
    /* Without a presence check the native-only row is skipped (the game would not start without that DLL). */
    spec_for(&s,RUNTIME_GFX_DXVK);bits=game_fixes_spec(rows,4,&c,&s);
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_DLL|GAME_FIXES_ABSENT));
    CHECK(!strcmp(s.extra_dll_overrides,"*dsound=b;ddraw=n,b;libglesv2="));
    present_answer=0;c.present=present;spec_for(&s,RUNTIME_GFX_DXVK);bits=game_fixes_spec(rows,4,&c,&s);
    CHECK((bits&GAME_FIXES_ABSENT)&&!strcmp(present_asked,"d3dx9_43")&&!strstr(s.extra_dll_overrides,"d3dx9_43"));
    present_answer=1;spec_for(&s,RUNTIME_GFX_DXVK);bits=game_fixes_spec(rows,4,&c,&s);
    CHECK(!(bits&GAME_FIXES_ABSENT)&&!strcmp(s.extra_dll_overrides,"*dsound=b;ddraw=n,b;d3dx9_43=n;libglesv2="));
    /* The player's Wine ddraw (ddraw_builtin) wins over the ddraw row. */
    spec_for(&s,RUNTIME_GFX_DXVK);s.ddraw_builtin=1;bits=game_fixes_spec(rows,2,&c,&s);
    CHECK((bits&GAME_FIXES_YIELDED)&&!strcmp(s.extra_dll_overrides,"*dsound=b"));
    /* Entries already there stay; one for the same DLL is replaced (runtime_dll_overrides_set). */
    spec_for(&s,RUNTIME_GFX_DXVK);snprintf(s.extra_dll_overrides,sizeof(s.extra_dll_overrides),"winmm,ddraw=n");
    bits=game_fixes_spec(rows+1,1,&c,&s);CHECK(!strcmp(s.extra_dll_overrides,"winmm=n;ddraw=n,b"));
    /* Room: never past GAME_FIXES_DLL_ROOM (the generator adds the graphics table, 257 bytes in all). */
    spec_for(&s,RUNTIME_GFX_DXVK);memset(s.extra_dll_overrides,'a',GAME_FIXES_DLL_ROOM-4);s.extra_dll_overrides[GAME_FIXES_DLL_ROOM-4]=0;
    s.extra_dll_overrides[0]='x';s.extra_dll_overrides[1]='=';
    bits=game_fixes_spec(rows+1,1,&c,&s);CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_LEFT_OUT)&&strlen(s.extra_dll_overrides)==GAME_FIXES_DLL_ROOM-4);
    /* A name the override syntax refuses. */
    static const GameFix bad[]={{GAME_FIX_DLL,"a;b","","n,b"},{GAME_FIX_DLL,"*","","b"}};
    spec_for(&s,RUNTIME_GFX_DXVK);bits=game_fixes_spec(bad,2,&c,&s);CHECK(!(bits&GAME_FIXES_DLL)&&!s.extra_dll_overrides[0]);
}
static void scenario_args(void)
{
    static const GameFix rows[]={{GAME_FIX_ARGS,"","","-conf"},{GAME_FIX_ARGS,"","","x.conf"},{GAME_FIX_ARGS,"","","+set a 1"}};
    RuntimeLaunchSpec s;char words[GAME_FIXES_ARGS_MAX+8];GameFixContext c={0};unsigned bits;
    /* One row per line, in row order (the caller adds a row as a whole); the spec is not touched. */
    spec_for(&s,RUNTIME_GFX_DXVK);bits=game_fixes_words(rows,3,&c,words,sizeof(words));
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_ARGS)&&!strcmp(words,"-conf\nx.conf\n+set a 1")&&!s.arguments[0]);
    CHECK(game_fixes_spec(rows,3,&c,&s)==GAME_FIXES_FOUND&&!s.arguments[0]&&!s.env_count&&!s.extra_dll_overrides[0]);
    /* The player chose the arguments or the graphics, or a recipe gives words: none. */
    c.skip_args=1;bits=game_fixes_words(rows,3,&c,words,sizeof(words));
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_YIELDED)&&!words[0]);c.skip_args=0;
    /* Capacity of the caller and the table's own limit: a row that does not fit is left out, the rest stays. */
    char small[13];bits=game_fixes_words(rows,3,&c,small,sizeof(small));
    CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_ARGS|GAME_FIXES_LEFT_OUT)&&!strcmp(small,"-conf\nx.conf"));
    static char longer[GAME_FIXES_ARGS_MAX];memset(longer,'x',sizeof(longer)-1);longer[0]='-';
    GameFix two[]={{GAME_FIX_ARGS,"","","-a"},{GAME_FIX_ARGS,"","",longer}};
    bits=game_fixes_words(two,2,&c,words,sizeof(words));CHECK((bits&GAME_FIXES_LEFT_OUT)&&!strcmp(words,"-a"));
    bits=game_fixes_words(two+1,1,&c,words,sizeof(words));CHECK(bits==(GAME_FIXES_FOUND|GAME_FIXES_ARGS)&&strlen(words)==GAME_FIXES_ARGS_MAX-1);
    /* Registry, env and DLL rows are not this call's business; a value with a line break is never taken; bad calls. */
    static const GameFix other[]={{GAME_FIX_REG_USER,"Software\\\\Wine","Version","\"win7\""},{GAME_FIX_ENV,"PW_A","","1"},
                                  {GAME_FIX_DLL,"winmm","","b"},{GAME_FIX_ARGS,"","","-a\n-b"}};
    CHECK(game_fixes_words(other,4,&c,words,sizeof(words))==GAME_FIXES_FOUND&&!words[0]);
    CHECK(game_fixes_words(NULL,1,&c,words,sizeof(words))==0&&!words[0]&&game_fixes_words(rows,3,&c,words,0)==0);
    CHECK(game_fixes_words(rows,GAME_FIXES_PER_GAME+1,&c,words,sizeof(words))==0&&game_fixes_words(rows,3,NULL,words,sizeof(words))==0);
}
/* The profile the generator renders from a spec with the rows: the graphics table first, then the rows, ddraw=b last. */
static void scenario_render(void)
{
    static const GameFix rows[]={{GAME_FIX_DLL,"ddraw","","n,b"},{GAME_FIX_DLL,"winmm","","n,b"},{GAME_FIX_ENV,"MESA_EXTENSION_MAX_YEAR","","2003"}};
    RuntimeLaunchSpec s;char out[16384];size_t n;GameFixContext c={0};
    spec_for(&s,RUNTIME_GFX_DXVK);(void)game_fixes_spec(rows,3,&c,&s);
    CHECK(runtime_profile_render(&s,0,out,sizeof(out),&n)==RUNTIME_OK);
    CHECK(strstr(out,"dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;ddraw=n,b;winmm=n,b\n")!=NULL);
    CHECK(!strstr(out,"MESA_EXTENSION_MAX_YEAR"));
    spec_for(&s,RUNTIME_GFX_DXVK);(void)game_fixes_spec(rows,3,&c,&s);s.ddraw_builtin=1;
    CHECK(runtime_profile_render(&s,0,out,sizeof(out),&n)==RUNTIME_OK&&strstr(out,"dll_overrides = d3d8,d3d9,d3d10core,d3d11,dxgi=n;winmm=n,b;ddraw=b\n"));
    spec_for(&s,RUNTIME_GFX_OPENGL);(void)game_fixes_spec(rows,3,&c,&s);
    CHECK(runtime_profile_render(&s,0,out,sizeof(out),&n)==RUNTIME_OK&&strstr(out,"MESA_EXTENSION_MAX_YEAR=2003")&&strstr(out,"dll_overrides = ddraw=n,b;winmm=n,b\n"));
    /* Direct3D 12's table, the longest, with the largest room the rows may take: still a profile the generator writes. */
    spec_for(&s,RUNTIME_GFX_D3D12);memset(s.extra_dll_overrides,'a',GAME_FIXES_DLL_ROOM);s.extra_dll_overrides[GAME_FIXES_DLL_ROOM]=0;
    s.extra_dll_overrides[1]='=';s.extra_dll_overrides[2]='n';s.extra_dll_overrides[3]=';';
    CHECK(runtime_profile_render(&s,RUNTIME_CAP_VKD3D,out,sizeof(out),&n)==RUNTIME_OK);
    memset(s.extra_dll_overrides+GAME_FIXES_DLL_ROOM,'a',206-GAME_FIXES_DLL_ROOM);s.extra_dll_overrides[206]=0;   /* 51 + ";" + 206 = 258: past 256 */
    CHECK(runtime_profile_render(&s,RUNTIME_CAP_VKD3D,out,sizeof(out),&n)==RUNTIME_E_DLL_OVERRIDES);
    /* The full room through game_fixes_spec, with the player's Wine ddraw and Wine's amd_ags_x64 the renderer appends itself
     * (review 2026-11-16: a 200-byte room made such a launch fail with RUNTIME_E_DLL_OVERRIDES). */
    {static char names[8][32];GameFix big[8];size_t used;unsigned bits;
     for(unsigned k=0;k<8;++k){snprintf(names[k],sizeof(names[k]),"fixlongdllname%u_abcdefghij",k);big[k]=(GameFix){GAME_FIX_DLL,names[k],"","n,b"};}
     spec_for(&s,RUNTIME_GFX_D3D12);bits=game_fixes_spec(big,8,&c,&s);used=strlen(s.extra_dll_overrides);
     CHECK((bits&GAME_FIXES_DLL)&&(bits&GAME_FIXES_LEFT_OUT)&&used<=GAME_FIXES_DLL_ROOM);
     s.ddraw_builtin=1;s.ags_builtin=1;
     CHECK(runtime_profile_render(&s,RUNTIME_CAP_VKD3D|RUNTIME_CAP_AMD_AGS,out,sizeof(out),&n)==RUNTIME_OK&&strstr(out,";ddraw=b;amd_ags_x64=b\n"));
     /* exactly GAME_FIXES_DLL_ROOM bytes (the most game_fixes_spec leaves) still renders with both appended */
     spec_for(&s,RUNTIME_GFX_D3D12);memset(s.extra_dll_overrides,'a',GAME_FIXES_DLL_ROOM);s.extra_dll_overrides[GAME_FIXES_DLL_ROOM]=0;
     s.extra_dll_overrides[1]='=';s.extra_dll_overrides[2]='n';s.extra_dll_overrides[3]=';';s.ddraw_builtin=1;s.ags_builtin=1;
     CHECK(runtime_profile_render(&s,RUNTIME_CAP_VKD3D|RUNTIME_CAP_AMD_AGS,out,sizeof(out),&n)==RUNTIME_OK&&strstr(out,";ddraw=b;amd_ags_x64=b\n"));
     /* no AGS shipped: Wine's own off (2, "=d"), in the same room; 3 is refused */
     s.ags_builtin=2;CHECK(runtime_profile_render(&s,RUNTIME_CAP_VKD3D|RUNTIME_CAP_AMD_AGS,out,sizeof(out),&n)==RUNTIME_OK&&strstr(out,";ddraw=b;amd_ags_x64=d\n"));
     s.ags_builtin=3;CHECK(runtime_profile_render(&s,RUNTIME_CAP_VKD3D|RUNTIME_CAP_AMD_AGS,out,sizeof(out),&n)==RUNTIME_E_DLL_OVERRIDES);}
}
static int write_file(const char *path,const char *text){FILE *f=fopen(path,"wb");if(!f)return -1;int ok=fputs(text,f)>=0;return fclose(f)||!ok?-1:0;}
static char *read_file(const char *path){static char buf[65536];FILE *f=fopen(path,"rb");if(!f)return NULL;size_t n=fread(buf,1,sizeof(buf)-1,f);fclose(f);buf[n]=0;return buf;}
static void scenario_prefix(const char *work)
{
    static const GameFix rows[]={{GAME_FIX_REG_USER,"Software\\\\Wine","Version","\"winxp\""},
                                 {GAME_FIX_REG_SYSTEM,"Software\\\\Wow6432Node\\\\Ubisoft","",""},
                                 {GAME_FIX_REG_SYSTEM,"Software\\\\Wow6432Node\\\\Ubisoft\\\\Beyond Good & Evil","InstallLanguage","dword:00000001"},
                                 {GAME_FIX_DLL,"winmm","","n,b"},{GAME_FIX_ARGS,"","","-x"}};
    char sys[1024],user[1024],*t;
    snprintf(sys,sizeof(sys),"%s/system.reg",work);snprintf(user,sizeof(user),"%s/user.reg",work);
    CHECK(write_file(sys,"WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n[Software\\\\Wine] 1\n\"a\"=\"b\"\n")==0);
    CHECK(game_fixes_prefix(rows,5,work)==GAME_FIXES_REGISTRY);
    t=read_file(user);CHECK(t&&strstr(t,"[Software\\\\Wine]")&&strstr(t,"\"Version\"=\"winxp\""));
    t=read_file(sys);CHECK(t&&strstr(t,"[Software\\\\Wow6432Node\\\\Ubisoft]")&&strstr(t,"\"InstallLanguage\"=dword:00000001")&&strstr(t,"\"a\"=\"b\""));
    /* Again: nothing changes, still reported as taken. */
    char before[65536];snprintf(before,sizeof(before),"%s",read_file(sys));
    CHECK(game_fixes_prefix(rows,5,work)==GAME_FIXES_REGISTRY&&!strcmp(before,read_file(sys)));
    /* A recipe written after the rows wins on the same value (game_launch writes the rows first). */
    RuntimeRegValue recipe={"Software\\\\Wine","Version","\"win7\""};
    CHECK(runtime_prefix_reg_set(work,"user.reg",&recipe,1)>=0);t=read_file(user);CHECK(t&&strstr(t,"\"Version\"=\"win7\"")&&!strstr(t,"winxp"));
    /* No system.reg (a prefix not made yet): the user hive is still written, the failure is reported with its errno. */
    CHECK(remove(sys)==0);errno=0;unsigned bits=game_fixes_prefix(rows,5,work);
    CHECK(bits==(GAME_FIXES_REGISTRY|GAME_FIXES_FAILED)&&errno==ENOENT);
    /* No registry rows, bad calls. */
    CHECK(game_fixes_prefix(rows+3,2,work)==0&&game_fixes_prefix(rows,5,"relative")==0&&game_fixes_prefix(NULL,1,work)==0);
}
int main(int argc,char **argv)
{
    if(argc<2) return 2;
    const char *c=argv[1];
    if(!strcmp(c,"table")) scenario_table();
    else if(!strcmp(c,"lookup")) scenario_lookup();
    else if(!strcmp(c,"env")) scenario_env();
    else if(!strcmp(c,"dll")) scenario_dll();
    else if(!strcmp(c,"args")) scenario_args();
    else if(!strcmp(c,"render")) scenario_render();
    else if(!strcmp(c,"prefix")&&argc>=3) scenario_prefix(argv[2]);
    else return 2;
    MemoryStats m;memory_stats(&m);
    printf("{\"ok\":%s,\"failed\":\"",failed?"false":"true");
    for(const char *p=failed?failed:"";*p;++p) putchar(*p=='"'||*p=='\\'?'\'':*p);
    printf("\",\"line\":%d,\"managed_end\":%llu}\n",failed_line,(unsigned long long)m.current);
    return 0;
}
