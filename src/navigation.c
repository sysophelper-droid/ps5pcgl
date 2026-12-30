/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Navigation state machine: views, history, focus and the button map | Maszyna stanów nawigacji: widoki, historia, fokus i mapa przycisków */
#include "navigation.h"
#include "i18n.h"
#include <stdlib.h>
#include <string.h>

/* Two controller models share one state machine (docs/UI_2.md section 2):
 * the legacy renderer.c model (ui2 == 0, nav_init default and the fallback
 * when the UI 2.0 resources cannot be created) and the UI 2.0 model (Start
 * tiles + carousel, library grid, list views, full button map). Views,
 * history, focus memory, edge detection, stick hysteresis and repeat are
 * common to both. */

void nav_init(Navigation *state) { memset(state, 0, sizeof(*state)); state->grid_columns = 1; }
void nav_set_ui2(Navigation *s,int enabled)
{
    if(!s)return;
    uint32_t connected=s->connected,armed=s->armed,ever=s->ever_connected,native=s->network_native;
    nav_init(s);
    s->connected=connected;s->armed=armed;s->ever_connected=ever;s->network_native=native;s->ui2=enabled?1u:0u;
}

const char *nav_title(unsigned view)
{
    static const unsigned names[NAV_VIEW_COUNT]={I18N_NAV_VIEW_START,I18N_NAV_VIEW_HELP,I18N_NAV_VIEW_EXIT,I18N_NAV_VIEW_NETWORK,
        I18N_NAV_VIEW_SETTINGS,I18N_NAV_VIEW_STEAM,I18N_NAV_VIEW_LIBRARY,I18N_NAV_VIEW_LOGOUT,I18N_NAV_VIEW_CONNECTION,I18N_NAV_VIEW_DETAILS,
        I18N_NAV_VIEW_STORAGE,I18N_NAV_VIEW_SEARCH,I18N_NAV_VIEW_MENU,I18N_NAV_VIEW_OPTIONS,I18N_NAV_VIEW_INSTALL,I18N_NAV_VIEW_DOWNLOADS,
        I18N_NAV_VIEW_CONFIRM,I18N_NAV_VIEW_CONTROLS,I18N_NAV_VIEW_KEY_PICK,I18N_NAV_VIEW_CLOUD,I18N_NAV_VIEW_LAUNCH,I18N_NAV_VIEW_GAME_PROFILE,
        I18N_NAV_VIEW_PICK,I18N_NAV_VIEW_RUNTIME,I18N_NAV_VIEW_TEXT,I18N_NAV_VIEW_COVER,I18N_NAV_VIEW_EPIC,I18N_NAV_VIEW_ACCOUNTS,
        I18N_NAV_VIEW_META,I18N_NAV_VIEW_GOG,I18N_UPDATES_TITLE,I18N_CDN_TITLE,I18N_NAV_VIEW_SETTINGS_GROUP,I18N_NAV_VIEW_HELP_PAGE,
        [NAV_CONFIG_FILES]=I18N_SYS_CONFIG_TITLE,[NAV_CONFIG_LINES]=I18N_SYS_CONFIG_TITLE};
    _Static_assert(sizeof(names)/sizeof(names[0])==NAV_VIEW_COUNT,"one title per view");
    return i18n_text(view<NAV_VIEW_COUNT?names[view]:I18N_NAV_VIEW_START);
}
int nav_view_is_v2(unsigned view){return view<NAV_VIEW_COUNT;}
int nav_view_is_overlay(unsigned view)
{
    return view==NAV_MAIN_MENU||view==NAV_CONTEXT||view==NAV_INSTALL||view==NAV_CONFIRM||view==NAV_EXIT||view==NAV_LOGOUT||
           view==NAV_KEYS||view==NAV_CLOUD;
}
unsigned nav_parent_view(const Navigation *s)
{
    if(!s||!s->depth)return NAV_MENU;
    unsigned view=s->history[s->depth-1].view;
    return view<NAV_VIEW_COUNT?view:NAV_MENU;
}
/* UI 2.0 list views (row count from nav_list); NAV_SETTINGS and NAV_DETAIL (Pomoc: its topics) are lists only in UI 2.0. */
static int list_view(unsigned view)
{
    return view==NAV_MAIN_MENU||view==NAV_CONTEXT||view==NAV_INSTALL||view==NAV_GAME||view==NAV_DOWNLOADS||
           view==NAV_SETTINGS||view==NAV_PROFILE||view==NAV_CLOUD||view==NAV_LAUNCH||view==NAV_GAME_PROFILE||view==NAV_PICK||
           view==NAV_RUNTIME||view==NAV_COVER||view==NAV_EPIC||view==NAV_ACCOUNTS||view==NAV_META||view==NAV_GOG||view==NAV_UPDATES||view==NAV_CDN||
           view==NAV_SETTINGS_GROUP||view==NAV_DETAIL||view==NAV_HELP_PAGE||view==NAV_CONFIG_FILES||view==NAV_CONFIG_LINES;
}
static unsigned current_focus(const Navigation *s){return s->view==NAV_MENU?s->selected:s->exit_choice;}
unsigned nav_current_focus(const Navigation *s){return s?current_focus(s):0;}
unsigned nav_diagnostic_focus(const Navigation *s)
{
    if(!s||s->view==NAV_SEARCH||s->view==NAV_TEXT)return 0;   /* keys would tell what is typed */
    unsigned focus=current_focus(s);
    return focus>NAV_DIAGNOSTIC_FOCUS_MAX?NAV_DIAGNOSTIC_FOCUS_MAX:focus;
}
static void remember(Navigation *s){if(s->view<NAV_VIEW_COUNT){s->focus[s->view]=current_focus(s);s->visited|=1ull<<s->view;}}
static unsigned key_count(const Navigation *s){return s->key_count>NAV_KEY_COUNT&&s->key_count<=NAV_KEY_MAX?s->key_count:NAV_KEY_COUNT;}
static unsigned clamp_focus(const Navigation *s,unsigned view,unsigned focus)
{
    if(!s->ui2){
        if(view==NAV_MENU)return focus<6?focus:0;
        return focus;
    }
    if(view==NAV_LICENSES)return s->grid_count?(focus<s->grid_count?focus:s->grid_count-1):0;
    if(view==NAV_MENU){
        if(focus>=NAV_CAROUSEL_FOCUS)return focus-NAV_CAROUSEL_FOCUS<s->carousel_count?focus:
            s->carousel_count?NAV_CAROUSEL_FOCUS+s->carousel_count-1:NAV_TILE_LIBRARY;
        return focus<NAV_START_TILES?focus:NAV_TILE_LIBRARY;
    }
    /* A list's row count is known only for the view that reported it: a view
     * entered from another list keeps its focus until its own nav_list. */
    if(list_view(view)&&s->list_owner==view)return s->list_count?(focus<s->list_count?focus:s->list_count-1):0;
    if(view==NAV_KEYS){unsigned k=key_count(s);return focus<k?focus:k-1;}
    return focus;
}
static void enter(Navigation *s,unsigned view,unsigned focus)
{
    focus=clamp_focus(s,view,focus);
    s->view=view;if(view==NAV_MENU){s->selected=focus;if(s->ui2&&focus>=NAV_CAROUSEL_FOCUS)s->carousel_focus=focus-NAV_CAROUSEL_FOCUS;}
    else s->exit_choice=focus;
    s->held_direction=0;s->repeat_at=0;
}
static int fresh_focus(const Navigation *s,unsigned view)
{
    /* Dialogs, menus and per-game screens always start at their first (safe) entry. */
    if(view==NAV_EXIT||view==NAV_LOGOUT)return 1;
    return s->ui2&&(view==NAV_CONFIRM||view==NAV_MAIN_MENU||view==NAV_CONTEXT||view==NAV_INSTALL||view==NAV_GAME||
                    view==NAV_PROFILE||view==NAV_KEYS||view==NAV_CLOUD||view==NAV_LAUNCH||view==NAV_GAME_PROFILE||view==NAV_PICK||
                    view==NAV_RUNTIME||view==NAV_TEXT||view==NAV_COVER||view==NAV_META||view==NAV_SETTINGS_GROUP||view==NAV_HELP_PAGE||
                    view==NAV_CONFIG_FILES||view==NAV_CONFIG_LINES);
}
void nav_open(Navigation *s,unsigned view)
{
    if(!s||view>=NAV_VIEW_COUNT||view==s->view)return;
    remember(s);
    for(unsigned i=0;i<s->depth;++i)if(s->history[i].view==view){unsigned f=s->history[i].focus;s->depth=i;enter(s,view,f);return;}
    if(s->depth==NAV_HISTORY_LIMIT){
        /* Legacy: ignored (unchanged). UI 2.0: the oldest frame is dropped so
         * Options, dialogs and the screens that open by themselves (Cloud
         * decision, launch) always open; back from the bottom reaches Start. */
        if(!s->ui2)return;
        memmove(&s->history[0],&s->history[1],sizeof(NavFrame)*(NAV_HISTORY_LIMIT-1));
        --s->depth;
    }
    s->history[s->depth++]=(NavFrame){s->view,current_focus(s)};
    unsigned focus=(s->visited&(1ull<<view))?s->focus[view]:!s->ui2&&view==NAV_LICENSES&&s->library_rows?4:0;
    if(fresh_focus(s,view))focus=0;
    enter(s,view,focus);
}
void nav_replace(Navigation *s,unsigned view)
{
    if(!s||view>=NAV_VIEW_COUNT||view==s->view)return;
    for(unsigned i=0;i<s->depth;++i)if(s->history[i].view==view){nav_open(s,view);return;}
    remember(s);
    unsigned focus=(s->visited&(1ull<<view))?s->focus[view]:0;
    if(s->ui2&&fresh_focus(s,view))focus=0;
    enter(s,view,focus);
}
void nav_back(Navigation *s)
{
    if(!s)return;remember(s);
    if(s->depth){NavFrame f=s->history[--s->depth];enter(s,f.view,f.focus);}
    else if(s->view!=NAV_MENU)enter(s,NAV_MENU,s->selected);
}
/* Page size of the legacy renderer.c library list (rows 4..11). */
void nav_library_rows(Navigation *s,unsigned count)
{
    if(!s)return;s->library_rows=count>8?8:count;
    if(!s->ui2&&s->view==NAV_LICENSES&&s->exit_choice>=4&&s->exit_choice<12&&s->exit_choice>=4+s->library_rows)s->exit_choice=0;
}
void nav_grid(Navigation *s,unsigned count,unsigned columns)
{
    if(!s)return;
    s->grid_count=count>NAV_GRID_LIMIT?NAV_GRID_LIMIT:count;
    s->grid_columns=columns<1?1:columns>16?16:columns;
    if(s->ui2&&s->view==NAV_LICENSES)s->exit_choice=clamp_focus(s,NAV_LICENSES,s->exit_choice);
}
void nav_carousel(Navigation *s,unsigned count)
{
    if(!s)return;
    s->carousel_count=count>NAV_CAROUSEL_LIMIT?NAV_CAROUSEL_LIMIT:count;
    if(s->carousel_focus>=s->carousel_count)s->carousel_focus=s->carousel_count?s->carousel_count-1:0;
    if(s->ui2&&s->view==NAV_MENU)s->selected=clamp_focus(s,NAV_MENU,s->selected);
}
void nav_keys(Navigation *s,unsigned count)
{
    if(!s)return;
    s->key_count=count<NAV_KEY_COUNT?NAV_KEY_COUNT:count>NAV_KEY_MAX?NAV_KEY_MAX:count;
    if(s->ui2&&s->view==NAV_KEYS)s->exit_choice=clamp_focus(s,NAV_KEYS,s->exit_choice);
}
void nav_list(Navigation *s,unsigned count)
{
    if(!s)return;
    unsigned limit=s->view==NAV_UPDATES||s->view==NAV_CDN||s->view==NAV_CONFIG_FILES||s->view==NAV_CONFIG_LINES?NAV_GRID_LIMIT:NAV_LIST_LIMIT;
    s->list_count=count>limit?limit:count;
    s->list_owner=s->view;
    if(s->ui2&&list_view(s->view))s->exit_choice=clamp_focus(s,s->view,s->exit_choice);
    if(s->ui2&&s->view==NAV_LOGIN&&s->list_count&&s->exit_choice>=s->list_count)s->exit_choice=2;   /* the sync row left (signed out) */
}
void nav_focus(Navigation *s,unsigned focus)
{
    if(!s)return;
    focus=clamp_focus(s,s->view,focus);
    if(s->view==NAV_MENU){s->selected=focus;if(s->ui2&&focus>=NAV_CAROUSEL_FOCUS)s->carousel_focus=focus-NAV_CAROUSEL_FOCUS;}
    else s->exit_choice=focus;
}
void nav_focus_view(Navigation *s,unsigned view,unsigned focus)
{
    if(!s||view>=NAV_VIEW_COUNT)return;
    if(view==s->view){nav_focus(s,focus);return;}
    if(view==NAV_LICENSES&&s->ui2&&s->grid_count&&focus>=s->grid_count)focus=s->grid_count-1;
    s->focus[view]=focus;s->visited|=1ull<<view;
    for(unsigned i=0;i<s->depth;++i)if(s->history[i].view==view)s->history[i].focus=focus;
}

static unsigned direction(uint32_t *axis, const InputSample *sample)
{
    unsigned d = sample->buttons & NAV_DIRECTION_MASK;
    if ((d & (NAV_UP|NAV_DOWN)) == (NAV_UP|NAV_DOWN)) d &= ~(unsigned)(NAV_UP|NAV_DOWN);
    if ((d & (NAV_LEFT|NAV_RIGHT)) == (NAV_LEFT|NAV_RIGHT)) d &= ~(unsigned)(NAV_LEFT|NAV_RIGHT);
    if (d) return d & NAV_UP ? NAV_UP : d & NAV_DOWN ? NAV_DOWN : d & NAV_LEFT ? NAV_LEFT : NAV_RIGHT;
    /* The stick uses a dominant axis and hysteresis: enter at 64/128,
     * release at 40/128. Noise near the threshold cannot generate presses. */
    int x = (int)sample->x - 128, y = (int)sample->y - 128;
    if (abs(x) <= 40 && abs(y) <= 40) *axis = 0;
    else if (abs(x) >= 64 || abs(y) >= 64)
        *axis = abs(x) > abs(y) ? (x < 0 ? NAV_LEFT : NAV_RIGHT) : (y < 0 ? NAV_UP : NAV_DOWN);
    return *axis;
}

int nav_sample_active(const Navigation *s, const InputSample *sample)
{
    uint32_t axis = s->axis_direction;
    return sample->connected && ((sample->buttons & NAV_BUTTON_MASK) || direction(&axis, sample));
}

/* ---------- UI 2.0 movement ---------- */
/* Grid: no wrapping; down from a short last row lands on the last entry. */
static int grid_move(Navigation *s,unsigned d)
{
    unsigned n=s->grid_count,c=s->grid_columns?s->grid_columns:1,f=s->exit_choice;
    if(!n)return 0;
    if(f>=n)f=n-1;
    unsigned to=f;
    if(d==NAV_LEFT){if(f%c)to=f-1;}
    else if(d==NAV_RIGHT){if(f%c+1<c&&f+1<n)to=f+1;}
    else if(d==NAV_UP){if(f>=c)to=f-c;}
    else if(f+c<n)to=f+c;
    else if(f/c<(n-1)/c)to=n-1;
    if(to==s->exit_choice)return 0;
    s->exit_choice=to;return 1;
}
static int list_move(Navigation *s,unsigned d)
{
    unsigned n=s->list_count;
    if(!n||(d!=NAV_UP&&d!=NAV_DOWN))return 0;
    unsigned f=s->exit_choice<n?s->exit_choice:0,to=d==NAV_UP?(f+n-1)%n:(f+1)%n;
    if(to==s->exit_choice)return 0;
    s->exit_choice=to;return 1;
}
static int start_move(Navigation *s,unsigned d)
{
    unsigned f=s->selected,to=f;
    if(f>=NAV_CAROUSEL_FOCUS){
        unsigned i=f-NAV_CAROUSEL_FOCUS;
        if(d==NAV_LEFT&&i)to=f-1;
        else if(d==NAV_RIGHT&&i+1<s->carousel_count)to=f+1;
        else if(d==NAV_DOWN)to=NAV_TILE_LIBRARY;
    }else{
        if(d==NAV_LEFT&&f)to=f-1;
        else if(d==NAV_RIGHT&&f+1<NAV_START_TILES)to=f+1;
        else if(d==NAV_UP&&s->carousel_count)
            to=NAV_CAROUSEL_FOCUS+(s->carousel_focus<s->carousel_count?s->carousel_focus:s->carousel_count-1);
    }
    if(to==f)return 0;
    s->selected=to;if(to>=NAV_CAROUSEL_FOCUS)s->carousel_focus=to-NAV_CAROUSEL_FOCUS;
    return 1;
}
static int options_allowed(unsigned view)
{
    return view!=NAV_SEARCH&&view!=NAV_EXIT&&view!=NAV_LOGOUT&&view!=NAV_CONFIRM&&view!=NAV_CONTEXT&&view!=NAV_INSTALL&&
           view!=NAV_PROFILE&&view!=NAV_KEYS&&view!=NAV_CLOUD&&view!=NAV_LAUNCH&&view!=NAV_GAME_PROFILE&&view!=NAV_PICK&&
           view!=NAV_RUNTIME&&view!=NAV_TEXT&&view!=NAV_COVER&&view!=NAV_META&&view!=NAV_REPORT&&view!=NAV_CONFIG_FILES&&view!=NAV_CONFIG_LINES;
}
static void accept_ui2(Navigation *s)
{
    if(s->view==NAV_MENU){
        /* "Konta": the sign-in choice of every provider (item 15); Konto Steam / Konto Epic Games open from there. */
        static const unsigned tiles[NAV_START_TILES]={NAV_LICENSES,NAV_DOWNLOADS,NAV_ACCOUNTS,NAV_SETTINGS,NAV_DETAIL};   /* 1.4.3: Pomoc */
        if(s->selected<NAV_START_TILES)nav_open(s,tiles[s->selected]);
        /* Carousel entries open game details in app_shell (needs the AppID). */
    }else if(s->view==NAV_MAIN_MENU){
        static const unsigned targets[NAV_MAIN_COUNT]={NAV_LICENSES,NAV_DOWNLOADS,NAV_ACCOUNTS,NAV_CONNECTION,NAV_SETTINGS,NAV_DETAIL,NAV_EXIT};
        unsigned choice=s->exit_choice;
        if(choice<NAV_MAIN_COUNT){nav_back(s);if(targets[choice]!=s->view)nav_open(s,targets[choice]);}
    }else if(s->view==NAV_EXIT){if(s->exit_choice)s->exit_requested=1;else nav_back(s);
    }else if(s->view==NAV_LOGOUT){nav_back(s);
    }else if(s->view==NAV_CONFIRM){if(!s->exit_choice)nav_back(s); /* "Tak" is executed by app_shell */
    }else if(s->view==NAV_LOGIN&&s->exit_choice==3){nav_open(s,NAV_LOGOUT);
    }else if(s->view==NAV_CONNECTION&&s->exit_choice>=2){nav_open(s,s->exit_choice==2?NAV_LOGIN:NAV_NETWORK);
    }else if(s->view==NAV_ACCOUNTS&&s->exit_choice==0){nav_open(s,NAV_LOGIN);   /* "Konta": Konto Steam (row 1: app_shell) */
    }
    /* Grid, details, menus, dialogs, settings rows, profile editor, key
     * picker, Cloud dialog and the launch screen: app_shell. */
}
static int keyboard_move(Navigation *s,unsigned d)
{
    unsigned key=s->exit_choice;
    if(key<50){unsigned row=key/10,col=key%10;
        if(d==NAV_UP)s->exit_choice=row?key-10:50+col/2;
        else if(d==NAV_DOWN)s->exit_choice=row<4?key+10:50+col/2;
        else s->exit_choice=row*10+(col+(d==NAV_LEFT?9:1))%10;
    }else {unsigned col=key-50<5?key-50:0;
        if(d==NAV_UP)s->exit_choice=40+col*2;
        else if(d==NAV_DOWN)s->exit_choice=col*2;
        else s->exit_choice=50+(col+(d==NAV_LEFT?4:1))%5;
    }
    return 1;
}
static int two_column_move(Navigation *s,unsigned d)
{
    unsigned row=s->exit_choice/2,col=s->exit_choice%2;
    unsigned rows=s->view==NAV_NETWORK&&!s->network_native ? 4 : 2;
    if(d==NAV_UP) row=(row+rows-1)%rows;
    else if(d==NAV_DOWN) row=(row+1)%rows;
    else col^=1;
    s->exit_choice=row*2+col;
    return 1;
}
/* Konto Steam with "Synchronizuj bibliotekę" (focus 4, full width under the 2x2 buttons; nav_list count 5 from app_shell,
 * docs/STEAM_LIBRARY_SYNC.md): rows wrap as before, left/right on the sync row stay. */
static int login_move(Navigation *s,unsigned d)
{
    unsigned f=s->exit_choice,to=f;
    if(f>=4)to=d==NAV_UP?2:d==NAV_DOWN?0:4;
    else if(d==NAV_DOWN&&f>=2)to=4;
    else if(d==NAV_UP&&f<2)to=4;
    else return two_column_move(s,d);
    if(to==s->exit_choice)return 0;
    s->exit_choice=to;return 1;
}
/* Fixed grid without wrapping (key picker). */
static int fixed_grid_move(Navigation *s,unsigned d,unsigned n,unsigned c)
{
    unsigned f=s->exit_choice<n?s->exit_choice:0,to=f;
    if(d==NAV_LEFT){if(f%c)to=f-1;}
    else if(d==NAV_RIGHT){if(f%c+1<c&&f+1<n)to=f+1;}
    else if(d==NAV_UP){if(f>=c)to=f-c;}
    else if(f+c<n)to=f+c;
    else if(f/c<(n-1)/c)to=n-1;
    if(to==s->exit_choice)return 0;
    s->exit_choice=to;return 1;
}
static int move_ui2(Navigation *s,unsigned d)
{
    if(s->view==NAV_MENU)return start_move(s,d);
    if(s->view==NAV_LICENSES)return grid_move(s,d);
    if(s->view==NAV_KEYS)return fixed_grid_move(s,d,key_count(s),NAV_KEY_COLUMNS);
    if(list_view(s->view))return list_move(s,d);
    if(s->view==NAV_CONFIRM&&s->list_owner==NAV_CONFIRM&&s->list_count>2){
        /* Three buttons in a row ("Nie", "Usuń grę", "Usuń grę i dane"): left/up and right/down step, no wrap. */
        unsigned last=s->list_count-1,f=s->exit_choice>last?last:s->exit_choice,to=d==NAV_RIGHT||d==NAV_DOWN?(f<last?f+1:f):(f?f-1:f);
        if(to==s->exit_choice)return 0;
        s->exit_choice=to;return 1;
    }
    if(s->view==NAV_EXIT||s->view==NAV_LOGOUT||s->view==NAV_CONFIRM){
        unsigned choice=d==NAV_RIGHT||d==NAV_DOWN;
        if(choice==s->exit_choice)return 0;
        s->exit_choice=choice;return 1;
    }
    if(s->view==NAV_SEARCH||s->view==NAV_TEXT)return keyboard_move(s,d);
    if(s->view==NAV_LOGIN&&s->list_owner==NAV_LOGIN&&s->list_count>4)return login_move(s,d);
    if(s->view==NAV_NETWORK||s->view==NAV_SETTINGS||s->view==NAV_LOGIN||s->view==NAV_CONNECTION||s->view==NAV_STORAGE)
        return two_column_move(s,d);
    return 0;
}

/* ---------- legacy renderer.c movement (unchanged behaviour) ---------- */
static void accept_legacy(Navigation *s)
{
    if(s->view==NAV_MENU){
        static const unsigned targets[]={NAV_LICENSES,NAV_DETAIL,NAV_LOGIN,NAV_CONNECTION,NAV_SETTINGS,NAV_EXIT};
        if(s->selected<6)nav_open(s,targets[s->selected]);
    }else if(s->view==NAV_EXIT){if(s->exit_choice)s->exit_requested=1;else nav_back(s);
    }else if(s->view==NAV_LOGOUT){nav_back(s);
    }else if(s->view==NAV_LOGIN&&s->exit_choice==3){nav_open(s,NAV_LOGOUT);
    }else if(s->view==NAV_CONNECTION&&s->exit_choice>=2){nav_open(s,s->exit_choice==2?NAV_LOGIN:NAV_NETWORK);
    }else if(s->view==NAV_SETTINGS&&s->exit_choice==3){nav_open(s,NAV_STORAGE);
    }else if(s->view==NAV_GAME){nav_back(s);}
}
/* Returns 1 when the focus moved (counted as a move). */
static int move_legacy(Navigation *s,unsigned d)
{
    if (s->view == NAV_MENU) {
        unsigned row = s->selected / 2, col = s->selected % 2;
        if (d == NAV_UP) row = (row + 2) % 3;
        if (d == NAV_DOWN) row = (row + 1) % 3;
        if (d == NAV_LEFT || d == NAV_RIGHT) col ^= 1;
        s->selected = row * 2 + col;
        return 1;
    }
    if (s->view == NAV_EXIT || s->view==NAV_LOGOUT) {
        unsigned choice = d == NAV_RIGHT || d == NAV_DOWN;
        if (choice == s->exit_choice) return 0;
        s->exit_choice = choice; return 1;
    }
    if(s->view==NAV_SEARCH)return keyboard_move(s,d);
    if(s->view==NAV_LICENSES&&s->exit_choice>=12){
        unsigned col=s->exit_choice-12<3?s->exit_choice-12:0;
        if(d==NAV_UP)s->exit_choice=col==0?2:3;
        else if(d==NAV_DOWN)s->exit_choice=s->library_rows?4:col==0?0:1;
        else s->exit_choice=12+(col+(d==NAV_LEFT?2:1))%3;
        return 1;
    }
    if(s->view==NAV_LICENSES && s->library_rows && s->exit_choice>=4&&s->exit_choice<12){
        unsigned row=s->exit_choice-4;
        if(d==NAV_UP)s->exit_choice=row?row+3:12;
        else if(d==NAV_DOWN)s->exit_choice=row+1<s->library_rows?row+5:0;
        else s->exit_choice=d==NAV_RIGHT?14:12;
        return 1;
    }
    if (s->view == NAV_NETWORK || s->view == NAV_SETTINGS || s->view == NAV_LOGIN || s->view == NAV_LICENSES || s->view==NAV_CONNECTION || s->view==NAV_STORAGE) {
        unsigned row=s->exit_choice/2,col=s->exit_choice%2;
        unsigned rows=s->view==NAV_NETWORK&&!s->network_native ? 4 : 2;
        if(d==NAV_UP) row=(row+rows-1)%rows;
        else if(d==NAV_DOWN) row=(row+1)%rows;
        else col^=1;
        if(s->view==NAV_LICENSES&&d==NAV_UP&&s->exit_choice<2)s->exit_choice=s->library_rows?3+s->library_rows:12+s->exit_choice;
        else if(s->view==NAV_LICENSES&&d==NAV_DOWN&&s->exit_choice>=2)s->exit_choice=12+s->exit_choice%2;
        else s->exit_choice=row*2+col;
        return 1;
    }
    return 0;
}

int nav_update(Navigation *s, const InputSample *sample, uint64_t now)
{
    Navigation before = *s;
    s->pressed = 0;
    if (!sample->connected) {
        if (s->connected) ++s->disconnections;
        s->connected = s->armed = s->previous = s->held_direction = s->axis_direction = s->held_shoulder = 0;
        s->repeat_at = s->shoulder_at = 0;
        return memcmp(&before, s, sizeof(*s)) != 0;
    }
    if (!s->connected) {
        if (s->ever_connected) ++s->reconnections;
        s->ever_connected = s->connected = 1;
        s->armed = s->previous = s->held_direction = s->axis_direction = s->held_shoulder = 0;
    }
    /* The legacy controller knows only cross and circle. */
    unsigned mask = s->ui2 ? NAV_BUTTON_MASK : (unsigned)(NAV_ACCEPT|NAV_BACK);
    unsigned d = direction(&s->axis_direction, sample), buttons = sample->buttons & mask;
    if (!s->armed) {
        /* Ignore a button held while connecting or switching the active user. */
        if (!buttons && !d) s->armed = 1;
        s->previous = buttons;
        return memcmp(&before, s, sizeof(*s)) != 0;
    }
    unsigned pressed = buttons & ~s->previous;
    s->previous = buttons;
    if (s->ui2) {
        /* L2/R2 repeat while held (fast scrolling): 450 ms, then every 130 ms.
         * Both triggers held at once count as neither. */
        unsigned shoulder = buttons & (NAV_L2|NAV_R2);
        if (shoulder == (NAV_L2|NAV_R2)) shoulder = 0;
        if (!shoulder) s->held_shoulder = 0;
        else if (pressed & shoulder) { s->held_shoulder = shoulder; s->shoulder_at = now + 450; }
        else if (shoulder == s->held_shoulder && now >= s->shoulder_at) { pressed |= shoulder; s->shoulder_at = now + 130; ++s->repeats; }
        else if (shoulder != s->held_shoulder) { s->held_shoulder = shoulder; s->shoulder_at = now + 450; }
        pressed &= ~(unsigned)(NAV_L2|NAV_R2) | shoulder;
        s->pressed = pressed;
        if (pressed & ~(unsigned)(NAV_ACCEPT|NAV_BACK)) ++s->actions;
    }
    if (pressed & NAV_BACK) {
        ++s->backs;
        if(s->view==NAV_MENU)nav_open(s,NAV_EXIT);else nav_back(s);
    } else if (pressed & NAV_ACCEPT) {
        ++s->accepts;
        if (s->ui2) accept_ui2(s); else accept_legacy(s);
        s->held_direction=0;
    } else if (s->ui2 && (pressed & NAV_OPTIONS)) {
        if(s->view==NAV_MAIN_MENU)nav_back(s);
        else if(options_allowed(s->view))nav_open(s,NAV_MAIN_MENU);
        s->held_direction=0;
    } else {
        int moving = d && (d != s->held_direction || now >= s->repeat_at);
        if (moving) {
            int repeated = d == s->held_direction;
            s->repeat_at = now + (d != s->held_direction ? 450 : 130);
            if (s->ui2 ? move_ui2(s,d) : move_legacy(s,d)) { ++s->moves; if (repeated) ++s->repeats; }
            /* Left/right on a list row adjusts its value (app_shell), with repeat. */
            else if (s->ui2 && list_view(s->view) && (d == NAV_LEFT || d == NAV_RIGHT)) { s->pressed |= d; if (repeated) ++s->repeats; }
        }
        s->held_direction = d;
    }
    return memcmp(&before, s, sizeof(*s)) != 0;
}
