import ctypes as C
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
UP, DOWN, LEFT, RIGHT, ACCEPT, BACK = 1, 2, 4, 8, 16, 32


VIEW_COUNT = 37  # NAV_VIEW_COUNT, including the configuration lists. Matched against the C layout.
TRIANGLE, SQUARE, L1, R1, L2, R2, L3, R3, OPTIONS, CREATE, TOUCHPAD = 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536
MENU, HELP, EXIT, NETWORK, SETTINGS, LOGIN, LICENSES, LOGOUT, CONNECTION, GAME, STORAGE, SEARCH, MAIN_MENU, CONTEXT, INSTALL, DOWNLOADS, CONFIRM, \
    PROFILE, KEYS, CLOUD, LAUNCH, GAME_PROFILE, PICK, RUNTIME, TEXT = range(25)
ACCOUNTS = 27  # "Konta" (item 15): sign-in choice of every provider
SETTINGS_GROUP, HELP_PAGE = 32, 33  # 1.4.3 UX round


class Frame(C.Structure):
    _fields_=[('view',C.c_uint32),('focus',C.c_uint32)]

class State(C.Structure):
    _fields_ = [(name, C.c_uint32) for name in
                'connected armed previous held_direction selected view exit_choice moves accepts backs disconnections reconnections exit_requested axis_direction ever_connected repeats'.split()] + \
               [('repeat_at', C.c_uint64),('focus',C.c_uint32*VIEW_COUNT)] + \
               [(name, C.c_uint32) for name in 'depth library_rows network_native'.split()] + [('visited', C.c_uint64)] + \
               [('history',Frame*8)] + \
               [(name, C.c_uint32) for name in 'pressed actions grid_count grid_columns carousel_count carousel_focus list_count held_shoulder'.split()] + \
               [('shoulder_at', C.c_uint64),('ui2',C.c_uint32),('list_owner',C.c_uint32),('key_count',C.c_uint32)]


class Sample(C.Structure):
    _fields_ = [('buttons', C.c_uint32), ('x', C.c_ubyte), ('y', C.c_ubyte), ('connected', C.c_int)]


class Pad(C.Structure):
    _fields_ = [(n, C.c_int) for n in 'handle user owned initialized service_owned last_error'.split()] + \
               [('retry_at', C.c_uint64), ('user_check_at', C.c_uint64)] + \
               [(n, C.c_uint32) for n in 'raw_last raw_union raw_unknown raw_changes analog_seen triggers'.split()] + \
               [(n, C.c_ubyte) for n in 'rx ry l2 r2'.split()]


class NavigationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        work = Path(cls.tmp.name)
        (work/'pad_stub.c').write_text('''
#include <stdint.h>
#include <string.h>
int fake_user=10, fake_open=42, fake_read=0, closes=0, opens=0;
static unsigned char data[120];
void fake_data(unsigned buttons, unsigned x, unsigned y, int connected) {
 memset(data,0,sizeof(data));memcpy(data,&buttons,4);data[4]=x;data[5]=y;data[6]=128;data[7]=128;data[76]=connected;
}
int sceUserServiceInitialize(void *p){(void)p;return 0;}
int sceUserServiceGetForegroundUser(int *u){*u=fake_user;return 0;}
int sceUserServiceTerminate(void){return 0;}
int scePadInit(void){return 0;}
int scePadOpen(int u,int t,int i,void*p){(void)u;(void)t;(void)i;(void)p;++opens;return fake_open;}
int scePadGetHandle(int u,int t,int i){(void)u;(void)t;(void)i;return 42;}
int scePadReadState(int h,void*p){(void)h;memcpy(p,data,sizeof(data));return fake_read;}
int scePadClose(int h){(void)h;++closes;return 0;}
int scePadSetLightBar(int h,const void*p){(void)h;(void)p;return 0;}
int scePadResetLightBar(int h){(void)h;return 0;}
int diag_events[64][3]; int diag_count=0;
int diag_limits=0,diag_masks=0;
void diag_emit(int a,int b,int c){if(b==5)++diag_limits;if(b==1)++diag_masks;if(diag_count<64){diag_events[diag_count][0]=a;diag_events[diag_count][1]=b;diag_events[diag_count][2]=c;}++diag_count;}
void fake_axes(unsigned rx,unsigned ry,unsigned l2,unsigned r2){data[6]=rx;data[7]=ry;data[8]=l2;data[9]=r2;}
''')
        (work/'layout.c').write_text('''
#include <stddef.h>
#include "navigation.h"
#include "input_ps5.h"
unsigned layout_size(void){return (unsigned)sizeof(Navigation);}
unsigned layout_views(void){return NAV_VIEW_COUNT;}
unsigned layout_sample(void){return (unsigned)sizeof(InputSample);}
unsigned layout_pad(void){return (unsigned)sizeof(PadContext);}
unsigned layout_offset(int i){
 static const size_t o[]={offsetof(Navigation,focus),offsetof(Navigation,history),offsetof(Navigation,pressed),offsetof(Navigation,shoulder_at),offsetof(Navigation,ui2)};
 return (unsigned)o[i];}
''')
        library=work/'input.dylib'
        subprocess.run(['/usr/bin/clang','-std=c11','-O2','-Wall','-Wextra','-Werror','-dynamiclib',
                        '-I',str(ROOT/'src'),str(ROOT/'src/navigation.c'),str(ROOT/'src/i18n.c'),str(ROOT/'src/i18n_plural.c'),str(ROOT/'src/input_ps5.c'),
                        str(work/'pad_stub.c'),str(work/'layout.c'),'-o',str(library)],check=True)
        cls.lib=C.CDLL(str(library))
        cls.lib.nav_init.argtypes=[C.POINTER(State)]
        cls.lib.nav_update.argtypes=[C.POINTER(State),C.POINTER(Sample),C.c_uint64]
        cls.lib.nav_open.argtypes=[C.POINTER(State),C.c_uint]
        cls.lib.nav_replace.argtypes=[C.POINTER(State),C.c_uint]
        cls.lib.nav_back.argtypes=[C.POINTER(State)]
        cls.lib.nav_library_rows.argtypes=[C.POINTER(State),C.c_uint]
        cls.lib.pad_init.argtypes=[C.POINTER(Pad)]
        cls.lib.pad_poll.argtypes=[C.POINTER(Pad),C.POINTER(Sample),C.c_uint64]
        cls.lib.pad_close.argtypes=[C.POINTER(Pad)]
        cls.lib.nav_set_ui2.argtypes=[C.POINTER(State),C.c_int]
        for name in ['nav_grid']:getattr(cls.lib,name).argtypes=[C.POINTER(State),C.c_uint,C.c_uint]
        for name in ['nav_carousel','nav_list','nav_focus','nav_keys']:getattr(cls.lib,name).argtypes=[C.POINTER(State),C.c_uint]
        for name in ['nav_diagnostic_focus','nav_current_focus','nav_parent_view']:getattr(cls.lib,name).argtypes=[C.POINTER(State)]
        cls.lib.nav_title.restype=C.c_char_p
        cls.lib.pad_map_buttons.restype=C.c_uint32
        cls.lib.pad_map_buttons.argtypes=[C.c_uint32,C.c_uint,C.c_uint,C.POINTER(C.c_uint32)]
        cls.lib.pad_known_mask.restype=C.c_uint32
        cls.lib.pad_proven_mask.restype=C.c_uint32
        cls.lib.pad_raw_observe.argtypes=[C.POINTER(Pad),C.c_uint32,C.c_uint,C.c_uint,C.c_uint,C.c_uint]
        # The ctypes mirrors must match the C layout exactly (nav_init memsets sizeof(Navigation)).
        assert cls.lib.layout_views()==VIEW_COUNT
        assert cls.lib.layout_size()==C.sizeof(State),(cls.lib.layout_size(),C.sizeof(State))
        assert [cls.lib.layout_offset(i) for i in range(5)]==[State.focus.offset,State.history.offset,State.pressed.offset,State.shoulder_at.offset,State.ui2.offset]
        assert cls.lib.layout_sample()==C.sizeof(Sample) and cls.lib.layout_pad()==C.sizeof(Pad)

    @classmethod
    def tearDownClass(cls): cls.tmp.cleanup()

    def setUp(self):
        self.s=State(); self.lib.nav_init(C.byref(self.s)); self.update()

    def update(self,buttons=0,t=0,connected=1,x=128,y=128):
        sample=Sample(buttons,x,y,connected)
        self.lib.nav_update(C.byref(self.s),C.byref(sample),t)

    def press(self,b,t=0):
        self.update(0,t); self.update(b,t)

    def test_all_directions_and_wrapping(self):
        for button,expected in [(RIGHT,1),(DOWN,3),(LEFT,2),(UP,0),(UP,4),(DOWN,0)]:
            self.press(button); self.assertEqual(self.s.selected,expected)

    def test_repeat_delay_and_no_burst_after_stall(self):
        self.update(DOWN,0); self.assertEqual(self.s.selected,2)
        self.update(DOWN,449); self.assertEqual(self.s.moves,1)
        self.update(DOWN,450); self.assertEqual(self.s.selected,4)
        self.update(DOWN,579); self.assertEqual(self.s.moves,2)
        self.update(DOWN,580); self.assertEqual(self.s.selected,0)
        self.update(DOWN,10000); self.assertEqual(self.s.moves,4)
        self.assertEqual(self.s.repeats,3)

    def test_accept_back_edges_and_safe_exit(self):
        self.press(ACCEPT); self.assertEqual(self.s.view,6)
        self.update(ACCEPT,2000); self.assertEqual(self.s.accepts,1)
        self.press(BACK); self.assertEqual(self.s.view,0)
        self.press(BACK); self.assertEqual(self.s.view,2)
        self.press(ACCEPT); self.assertEqual(self.s.exit_requested,0)
        self.assertEqual(self.s.view,0)
        self.press(BACK); self.press(RIGHT); self.press(ACCEPT)
        self.assertEqual(self.s.exit_requested,1)

    def test_disconnect_preserves_screen_and_requires_release(self):
        self.press(RIGHT); self.press(ACCEPT)
        self.update(connected=0,t=500)
        self.assertEqual((self.s.selected,self.s.view,self.s.disconnections),(1,1,1))
        self.update(BACK,t=1000); self.assertEqual(self.s.view,1)
        self.assertEqual(self.s.armed,0)
        self.update(BACK,t=1200); self.assertEqual(self.s.backs,0)
        self.update(t=1300); self.press(BACK,t=1400)
        self.assertEqual((self.s.view,self.s.reconnections,self.s.backs),(0,1,1))

    def test_stick_dead_zone_hysteresis_and_opposing_dpad(self):
        self.update(x=165); self.assertEqual(self.s.moves,0)
        self.update(x=192,t=10); self.assertEqual(self.s.selected,1)
        self.update(x=183,t=50); self.assertEqual(self.s.moves,1)
        self.update(x=165,t=60); self.update(x=192,t=70)
        self.assertEqual(self.s.moves,2)
        self.update(UP|DOWN,t=100); self.assertEqual(self.s.moves,2)

    def test_settings_screen_navigation_and_back(self):
        self.s.selected=4
        self.press(ACCEPT);self.assertEqual(self.s.view,4)
        self.press(RIGHT);self.assertEqual(self.s.exit_choice,1)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,3)
        self.press(ACCEPT);self.assertEqual(self.s.view,10)
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(4,3))
        self.press(BACK);self.assertEqual((self.s.view,self.s.selected),(0,4))

    def test_connection_and_diagnostic_navigation_preserve_parent_focus(self):
        self.press(DOWN);self.press(RIGHT);self.assertEqual(self.s.selected,3)
        self.press(ACCEPT);self.assertEqual(self.s.view,8)
        self.press(RIGHT);self.press(DOWN);self.assertEqual(self.s.exit_choice,3)
        self.press(ACCEPT);self.assertEqual((self.s.view,self.s.exit_choice),(3,0))
        self.press(RIGHT);self.press(DOWN);self.assertEqual(self.s.exit_choice,3)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,5)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,7)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,1)
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(8,3))
        self.press(BACK);self.assertEqual((self.s.view,self.s.selected),(0,3))

    def test_login_screen_reuses_controller_grid_and_back(self):
        self.press(DOWN);self.assertEqual(self.s.selected,2)
        self.press(ACCEPT);self.assertEqual(self.s.view,5)
        self.press(RIGHT);self.assertEqual(self.s.exit_choice,1)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,3)
        self.press(LEFT);self.assertEqual(self.s.exit_choice,2)
        self.press(ACCEPT);self.assertEqual(self.s.exit_requested,0)
        self.press(BACK);self.assertEqual((self.s.view,self.s.selected),(0,2))

    def test_logout_confirmation_defaults_to_stay_and_back_preserves_login(self):
        self.s.view=5;self.s.exit_choice=3;self.press(ACCEPT)
        self.assertEqual((self.s.view,self.s.exit_choice),(7,0))
        self.update(ACCEPT,1000);self.assertEqual((self.s.view,self.s.exit_choice),(7,0))
        self.press(ACCEPT);self.assertEqual((self.s.view,self.s.exit_choice),(5,3))
        self.press(ACCEPT);self.press(RIGHT);self.assertEqual((self.s.view,self.s.exit_choice),(7,1))
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(5,3))
        self.press(ACCEPT);self.press(RIGHT);self.press(ACCEPT)
        self.assertEqual((self.s.view,self.s.exit_choice,self.s.exit_requested),(5,3,0))

    def test_licenses_grid_and_back(self):
        self.s.view=6;self.s.exit_choice=0
        self.press(RIGHT);self.assertEqual(self.s.exit_choice,1)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,3)
        self.press(LEFT);self.assertEqual(self.s.exit_choice,2)
        self.press(BACK);self.assertEqual(self.s.view,0)

    def test_nested_back_restores_exact_focus(self):
        self.s.selected=3;self.press(ACCEPT);self.s.exit_choice=2;self.press(ACCEPT)
        self.assertEqual((self.s.view,self.s.depth),(5,2))
        self.s.exit_choice=2;self.lib.nav_open(C.byref(self.s),6)
        self.lib.nav_library_rows(C.byref(self.s),8);self.s.exit_choice=7
        self.lib.nav_open(C.byref(self.s),9);self.press(BACK)
        self.assertEqual((self.s.view,self.s.exit_choice),(6,7))
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(5,2))
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(8,2))
        self.press(BACK);self.assertEqual((self.s.view,self.s.selected),(0,3))

    def test_reenter_screen_remembers_its_own_focus(self):
        self.s.selected=2;self.press(ACCEPT);self.s.exit_choice=1;self.press(BACK)
        self.s.selected=4;self.press(ACCEPT);self.s.exit_choice=2;self.press(BACK)
        self.s.selected=2;self.press(ACCEPT);self.assertEqual(self.s.exit_choice,1)

    def test_library_rows_and_actions_are_one_controller_loop(self):
        self.lib.nav_library_rows(C.byref(self.s),3);self.press(ACCEPT)
        self.assertEqual((self.s.view,self.s.exit_choice),(6,4))
        for expected in [5,6,0,2,12,4]:self.press(DOWN);self.assertEqual(self.s.exit_choice,expected)
        self.press(UP);self.assertEqual(self.s.exit_choice,12)
        self.s.exit_choice=0;self.press(UP);self.assertEqual(self.s.exit_choice,6)
        self.lib.nav_library_rows(C.byref(self.s),1);self.assertEqual(self.s.exit_choice,0)

    def test_return_to_existing_ancestor_does_not_create_cycles(self):
        for view in [8,5,6,9]:self.lib.nav_open(C.byref(self.s),view)
        self.assertEqual(self.s.depth,4);self.lib.nav_open(C.byref(self.s),5)
        self.assertEqual((self.s.view,self.s.depth),(5,2));self.press(BACK)
        self.assertEqual((self.s.view,self.s.depth),(8,1));self.press(BACK)
        self.assertEqual((self.s.view,self.s.depth),(0,0))

    def test_confirmation_always_starts_at_stay(self):
        for _ in range(3):
            self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(2,0))
            self.press(RIGHT);self.press(BACK);self.assertEqual(self.s.view,0)

    def test_disconnect_preserves_nested_history_and_row(self):
        self.lib.nav_library_rows(C.byref(self.s),8);self.press(ACCEPT);self.s.exit_choice=9
        self.lib.nav_open(C.byref(self.s),9);self.update(connected=0)
        self.assertEqual((self.s.view,self.s.depth),(9,2));self.update(BACK);self.assertEqual(self.s.view,9)
        self.update();self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(6,9))

    def test_replace_preserves_origin_and_no_double_back(self):
        self.press(ACCEPT);self.lib.nav_replace(C.byref(self.s),8)
        self.assertEqual((self.s.view,self.s.depth),(8,1));self.press(BACK)
        self.assertEqual((self.s.view,self.s.selected,self.s.depth),(0,0,0))

    def backend_reset(self):
        for name,value in [('fake_user',10),('fake_open',42),('fake_read',0),('closes',0),('opens',0)]:
            C.c_int.in_dll(self.lib,name).value=value
        self.lib.fake_data(0x4010,128,128,1)

    def test_backend_maps_abi_and_recovers_from_read_failure(self):
        self.backend_reset(); p=Pad(); sample=Sample()
        self.assertEqual(self.lib.pad_init(C.byref(p)),0)
        self.lib.pad_poll(C.byref(p),C.byref(sample),0)  # user transition
        self.lib.pad_poll(C.byref(p),C.byref(sample),10)
        self.assertEqual((sample.connected,sample.buttons),(1,UP|ACCEPT))
        C.c_int.in_dll(self.lib,'fake_read').value=-5
        self.lib.pad_poll(C.byref(p),C.byref(sample),20)
        self.assertEqual(sample.connected,0); self.assertEqual(p.handle,-1)
        C.c_int.in_dll(self.lib,'fake_read').value=0
        self.lib.pad_poll(C.byref(p),C.byref(sample),100)
        self.assertEqual(sample.connected,0)
        self.lib.pad_poll(C.byref(p),C.byref(sample),520)
        self.assertEqual(sample.connected,1)
        self.lib.pad_close(C.byref(p))
        self.assertEqual(C.c_int.in_dll(self.lib,'closes').value,2)

    def test_backend_borrowed_handle_and_user_change(self):
        self.backend_reset(); C.c_int.in_dll(self.lib,'fake_open').value=-2137915388 # 0x80920004
        p=Pad(); sample=Sample(); self.lib.pad_init(C.byref(p))
        self.lib.pad_poll(C.byref(p),C.byref(sample),0)
        self.lib.pad_poll(C.byref(p),C.byref(sample),10)
        self.assertEqual((p.handle,p.owned),(42,0))
        C.c_int.in_dll(self.lib,'fake_user').value=11
        self.lib.pad_poll(C.byref(p),C.byref(sample),500)
        self.assertEqual(sample.connected,0)
        self.lib.pad_close(C.byref(p))
        self.assertEqual(C.c_int.in_dll(self.lib,'closes').value,0)



    def test_keyboard_all_character_and_action_keys_are_reachable_and_bounded(self):
        self.lib.nav_open(C.byref(self.s),11);seen={self.s.exit_choice};todo=[self.s.exit_choice]
        while todo:
            key=todo.pop()
            for direction in [UP,DOWN,LEFT,RIGHT]:
                self.s.exit_choice=key;self.press(direction);new=self.s.exit_choice
                self.assertLess(new,55)
                if new not in seen:seen.add(new);todo.append(new)
        self.assertEqual(seen,set(range(55)))

    def test_empty_result_still_reaches_search_and_clear_controls(self):
        self.lib.nav_library_rows(C.byref(self.s),0);self.press(ACCEPT);self.press(UP)
        self.assertEqual(self.s.exit_choice,12);self.press(RIGHT);self.assertEqual(self.s.exit_choice,13)
        self.lib.nav_library_rows(C.byref(self.s),0);self.assertEqual(self.s.exit_choice,13)

    def test_keyboard_focus_is_redacted_from_diagnostics(self):
        self.s.view=11
        for key in range(55):
            self.s.exit_choice=key
            self.assertEqual(self.lib.nav_diagnostic_focus(C.byref(self.s)),0)
        self.s.view=6;self.s.exit_choice=13
        self.assertEqual(self.lib.nav_diagnostic_focus(C.byref(self.s)),13)

    def test_library_sort_control_reachable_with_and_without_results(self):
        self.s.view=6;self.s.exit_choice=4;self.lib.nav_library_rows(C.byref(self.s),8)
        self.press(UP);self.press(RIGHT);self.press(RIGHT);self.assertEqual(self.s.exit_choice,14)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,4)
        self.s.exit_choice=14;self.lib.nav_library_rows(C.byref(self.s),0);self.assertEqual(self.s.exit_choice,14)
        self.press(DOWN);self.assertEqual(self.s.exit_choice,1)

    # ---------------- UI 2.0 controller (docs/UI_2.md section 2) ----------------
    def ui2(self):
        self.lib.nav_set_ui2(C.byref(self.s),1);self.update()
        self.assertEqual((self.s.ui2,self.s.view,self.s.selected),(1,MENU,0))

    def test_ui2_start_tiles_and_carousel(self):
        self.ui2();self.lib.nav_carousel(C.byref(self.s),3)
        # five tiles since 1.4.3 (Pomoc last)
        for button,expected in [(RIGHT,1),(RIGHT,2),(RIGHT,3),(RIGHT,4),(RIGHT,4),(LEFT,3),(LEFT,2),(UP,16),(RIGHT,17),(RIGHT,18),(RIGHT,18),(DOWN,0),(UP,18)]:
            self.press(button);self.assertEqual(self.s.selected,expected,(button,expected))
        self.lib.nav_carousel(C.byref(self.s),1);self.assertEqual(self.s.selected,16)
        self.lib.nav_carousel(C.byref(self.s),0);self.assertEqual(self.s.selected,0)
        self.press(UP);self.assertEqual(self.s.selected,0)
        for tile,view in [(0,LICENSES),(1,DOWNLOADS),(2,ACCOUNTS),(3,SETTINGS),(4,HELP)]:
            self.s.selected=tile;self.press(ACCEPT);self.assertEqual(self.s.view,view);self.press(BACK)
            self.assertEqual((self.s.view,self.s.selected),(MENU,tile))
        self.lib.nav_carousel(C.byref(self.s),2);self.s.selected=17;self.press(ACCEPT)
        self.assertEqual(self.s.view,MENU)  # carousel accept is app_shell's job

    def test_ui2_settings_groups_and_help_topics_are_lists(self):
        # 1.4.3 UX round: Ustawienia -> group (fresh focus each time), Pomoc -> topic page (paragraph rows), back returns with the focus
        self.ui2();self.s.selected=3;self.press(ACCEPT);self.assertEqual(self.s.view,SETTINGS)
        self.lib.nav_list(C.byref(self.s),5);self.press(DOWN);self.press(DOWN);self.assertEqual(self.s.exit_choice,2)
        self.lib.nav_open(C.byref(self.s),SETTINGS_GROUP);self.assertEqual((self.s.view,self.s.exit_choice),(SETTINGS_GROUP,0))
        self.lib.nav_list(C.byref(self.s),6);self.press(UP);self.assertEqual(self.s.exit_choice,5)   # lists wrap
        before=self.s.pressed;self.press(RIGHT);self.assertTrue(self.s.pressed&RIGHT)               # a value row's left/right
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(SETTINGS,2))
        self.lib.nav_open(C.byref(self.s),SETTINGS_GROUP);self.assertEqual(self.s.exit_choice,0)
        self.press(BACK);self.press(BACK);self.s.selected=4;self.press(ACCEPT);self.assertEqual(self.s.view,HELP)
        self.lib.nav_list(C.byref(self.s),12);self.press(DOWN);self.press(DOWN);self.press(DOWN);self.assertEqual(self.s.exit_choice,3)
        self.lib.nav_open(C.byref(self.s),HELP_PAGE);self.assertEqual((self.s.view,self.s.exit_choice),(HELP_PAGE,0))
        self.lib.nav_list(C.byref(self.s),4);self.press(DOWN);self.assertEqual(self.s.exit_choice,1)
        self.press(LEFT);self.assertTrue(self.s.pressed&LEFT);self.assertEqual(self.s.exit_choice,1)
        self.press(BACK);self.assertEqual((self.s.view,self.s.exit_choice),(HELP,3))
        self.assertTrue(self.s.visited>>SETTINGS_GROUP&1 and self.s.visited>>HELP_PAGE&1)   # views 32, 33: the 64-bit mask

    def test_ui2_grid_moves_without_wrapping_and_clamps(self):
        self.ui2();self.lib.nav_grid(C.byref(self.s),20000,6);self.press(ACCEPT);self.assertEqual(self.s.view,LICENSES)
        self.assertEqual(self.s.exit_choice,0)
        self.press(LEFT);self.press(UP);self.assertEqual((self.s.exit_choice,self.s.moves),(0,0))
        self.press(RIGHT);self.press(DOWN);self.assertEqual(self.s.exit_choice,7)
        self.lib.nav_focus(C.byref(self.s),19998);self.press(RIGHT);self.assertEqual(self.s.exit_choice,19999)
        self.press(RIGHT);self.press(DOWN);self.assertEqual(self.s.exit_choice,19999)
        self.lib.nav_grid(C.byref(self.s),10,6);self.assertEqual(self.s.exit_choice,9)
        self.lib.nav_focus(C.byref(self.s),2);self.press(DOWN);self.assertEqual(self.s.exit_choice,8)
        self.lib.nav_focus(C.byref(self.s),5);self.press(DOWN);self.assertEqual(self.s.exit_choice,9)  # short last row
        self.lib.nav_grid(C.byref(self.s),0,6);self.assertEqual(self.s.exit_choice,0);self.press(DOWN)
        self.assertEqual(self.s.exit_choice,0)
        self.lib.nav_grid(C.byref(self.s),25000,40);self.assertEqual((self.s.grid_count,self.s.grid_columns),(20000,16))
        self.lib.nav_grid(C.byref(self.s),5,0);self.assertEqual(self.s.grid_columns,1)
        self.lib.nav_focus(C.byref(self.s),4095);self.assertEqual(self.s.exit_choice,4)

    def test_ui2_focus_diagnostics_are_bounded(self):
        self.ui2();self.lib.nav_grid(C.byref(self.s),20000,6);self.press(ACCEPT)
        self.lib.nav_focus(C.byref(self.s),19000)
        self.assertEqual(self.lib.nav_current_focus(C.byref(self.s)),19000)
        self.assertEqual(self.lib.nav_diagnostic_focus(C.byref(self.s)),4095)
        for view in range(VIEW_COUNT):self.assertTrue(self.lib.nav_title(view))
        self.assertEqual(self.lib.nav_title(999),b'Start')

    def test_ui2_buttons_reported_once_per_press(self):
        self.ui2()
        for button in [TRIANGLE,SQUARE,L1,R1,L3,R3,CREATE,TOUCHPAD]:
            self.update(button,0);self.assertEqual(self.s.pressed,button)
            self.update(button,1000);self.assertEqual(self.s.pressed,0)
            self.update(0,1001);self.assertEqual(self.s.pressed,0)
        self.assertEqual(self.s.actions,8)

    def test_ui2_l2_r2_repeat_for_fast_scrolling(self):
        self.ui2()
        self.update(R2,0);self.assertEqual(self.s.pressed,R2)
        self.update(R2,449);self.assertEqual(self.s.pressed,0)
        self.update(R2,450);self.assertEqual(self.s.pressed,R2)
        self.update(R2,579);self.assertEqual(self.s.pressed,0)
        self.update(R2,580);self.assertEqual(self.s.pressed,R2)
        self.update(R2|L2,700);self.assertEqual(self.s.pressed,0)   # both: neither
        self.update(L2,800);self.assertEqual(self.s.pressed,0)      # switch: new delay
        self.update(L2,1250);self.assertEqual(self.s.pressed,L2)
        self.update(0,1300);self.update(L2,1310);self.assertEqual(self.s.pressed,L2)

    def test_ui2_options_main_menu_targets_and_toggle(self):
        self.ui2();self.press(OPTIONS);self.assertEqual(self.s.view,MAIN_MENU)
        self.press(OPTIONS);self.assertEqual(self.s.view,MENU)
        targets=[LICENSES,DOWNLOADS,ACCOUNTS,CONNECTION,SETTINGS,HELP,EXIT]
        for index,view in enumerate(targets):
            self.press(OPTIONS);self.lib.nav_list(C.byref(self.s),7);self.assertEqual(self.s.exit_choice,0)
            for _ in range(index):self.press(DOWN)
            self.press(ACCEPT);self.assertEqual(self.s.view,view)
            self.assertEqual(self.s.depth,1);self.press(BACK);self.assertEqual(self.s.view,MENU if view!=EXIT else MENU)
        # Options from a nested view returns to it after Back.
        self.s.selected=0;self.press(ACCEPT);self.press(OPTIONS);self.assertEqual(self.s.view,MAIN_MENU)
        self.press(BACK);self.assertEqual(self.s.view,LICENSES)
        # Not available on dialogs or the keyboard.
        for view in [SEARCH,CONFIRM,CONTEXT,INSTALL,EXIT,LOGOUT]:
            self.s.view=view;self.press(OPTIONS);self.assertEqual(self.s.view,view)

    def test_ui2_lists_wrap_and_dialogs_start_safe(self):
        self.ui2();self.lib.nav_open(C.byref(self.s),GAME);self.lib.nav_list(C.byref(self.s),4)
        for expected in [1,2,3,0]:self.press(DOWN);self.assertEqual(self.s.exit_choice,expected)
        self.press(UP);self.assertEqual(self.s.exit_choice,3)
        self.lib.nav_list(C.byref(self.s),2);self.assertEqual(self.s.exit_choice,1)
        self.lib.nav_list(C.byref(self.s),99);self.assertEqual(self.s.list_count,40)
        self.lib.nav_open(C.byref(self.s),CONFIRM);self.press(RIGHT);self.assertEqual(self.s.exit_choice,1)
        self.press(BACK);self.lib.nav_open(C.byref(self.s),CONFIRM);self.assertEqual(self.s.exit_choice,0)
        self.press(ACCEPT);self.assertEqual(self.s.view,GAME)   # "Nie" closes
        self.lib.nav_open(C.byref(self.s),CONFIRM);self.press(RIGHT);self.press(ACCEPT)
        self.assertEqual(self.s.view,CONFIRM)                  # "Tak": app_shell executes and closes
        self.assertEqual(self.lib.nav_parent_view(C.byref(self.s)),GAME)

    def test_verifier_ui2_full_history_drops_oldest_instead_of_ignoring(self):
        # A long walk through the Options menu fills the 8-frame history; the
        # Options menu and the dialogs that open by themselves (Cloud decision,
        # launch screen) must still open (UI 2.0 drops the oldest frame).
        self.ui2()
        for view in [LICENSES,GAME,CONNECTION,NETWORK,SETTINGS,STORAGE,LOGIN,HELP]:
            self.lib.nav_open(C.byref(self.s),view)
        self.assertEqual((self.s.view,self.s.depth),(HELP,8))
        self.press(OPTIONS);self.assertEqual((self.s.view,self.s.depth),(MAIN_MENU,8))
        self.assertEqual(self.s.history[7].view,HELP);self.assertEqual(self.s.history[0].view,LICENSES)
        self.press(BACK);self.assertEqual((self.s.view,self.s.depth),(HELP,7))
        self.lib.nav_open(C.byref(self.s),CLOUD);self.lib.nav_open(C.byref(self.s),LAUNCH)
        self.assertEqual((self.s.view,self.s.depth),(LAUNCH,8))
        for _ in range(8):self.press(BACK)
        self.assertEqual((self.s.view,self.s.depth),(GAME,0))   # oldest kept frame
        self.press(BACK);self.assertEqual((self.s.view,self.s.depth),(MENU,0))
        # The legacy controller keeps its old rule (ignored at the limit).
        self.lib.nav_set_ui2(C.byref(self.s),0);self.update()
        for view in [LICENSES,GAME,CONNECTION,NETWORK,SETTINGS,STORAGE,LOGIN,HELP]:
            self.lib.nav_open(C.byref(self.s),view)
        self.lib.nav_open(C.byref(self.s),LOGOUT);self.assertEqual((self.s.view,self.s.depth),(HELP,8))

    def test_ui2_switch_back_to_legacy_restores_old_controller(self):
        self.ui2();self.lib.nav_set_ui2(C.byref(self.s),0)
        self.press(TRIANGLE);self.assertEqual((self.s.pressed,self.s.actions),(0,0))
        self.press(OPTIONS);self.assertEqual(self.s.view,MENU)
        for button,expected in [(RIGHT,1),(DOWN,3)]:self.press(button);self.assertEqual(self.s.selected,expected)

    # ---------------- WP-J2 views (docs/UI_2.md section 2a) ----------------
    def test_j2_views_titles_overlays_and_v2(self):
        for view in range(VIEW_COUNT):self.assertTrue(self.lib.nav_view_is_v2(view),view)
        self.assertFalse(self.lib.nav_view_is_v2(VIEW_COUNT))
        overlays={MAIN_MENU,CONTEXT,INSTALL,CONFIRM,EXIT,LOGOUT,KEYS,CLOUD}
        for view in range(VIEW_COUNT):self.assertEqual(bool(self.lib.nav_view_is_overlay(view)),view in overlays,view)
        self.assertEqual([self.lib.nav_title(v).decode() for v in (PROFILE,KEYS,CLOUD,LAUNCH,GAME_PROFILE,PICK,RUNTIME,TEXT)],
                         ['Sterowanie','Wybór klawisza','Steam Cloud','Uruchamianie','Profil gry','Wybór z instalacji','Opcje runtime',
                          'Edycja tekstu'])

    def test_profil_gry_views_lists_keyboard_and_no_options_menu(self):
        """"Profil gry": the hub, the picker and the runtime options are lists (left/right adjust values), the text editor
        is the search keyboard's grid with its focus redacted from diagnostics; Options never leaves an editor."""
        self.ui2()
        for view in (GAME_PROFILE,PICK,RUNTIME):
            self.lib.nav_open(C.byref(self.s),view);self.lib.nav_list(C.byref(self.s),4)
            self.assertEqual(self.s.exit_choice,0)
            self.press(DOWN);self.press(DOWN);self.assertEqual(self.s.exit_choice,2)
            self.update(RIGHT,10_000);self.assertEqual(self.s.pressed,RIGHT);self.update(0,10_100)
            self.press(OPTIONS);self.assertEqual(self.s.view,view)
        self.lib.nav_open(C.byref(self.s),TEXT);self.assertEqual(self.s.exit_choice,0)
        for button,expected in [(RIGHT,1),(DOWN,11),(UP,1),(UP,50),(RIGHT,51)]:
            self.press(button);self.assertEqual(self.s.exit_choice,expected)
        self.assertEqual(self.lib.nav_diagnostic_focus(C.byref(self.s)),0)
        self.press(OPTIONS);self.assertEqual(self.s.view,TEXT)
        self.press(BACK);self.assertEqual(self.s.view,RUNTIME)

    def test_j2_key_picker_is_a_fixed_grid_without_wrapping(self):
        self.ui2();self.lib.nav_open(C.byref(self.s),PROFILE);self.lib.nav_open(C.byref(self.s),KEYS)
        self.assertEqual((self.s.view,self.s.exit_choice),(KEYS,0))
        for button,expected in [(LEFT,0),(UP,0),(RIGHT,1),(LEFT,0),(DOWN,11),(DOWN,22),(RIGHT,23)]:
            self.press(button);self.assertEqual(self.s.exit_choice,expected,(button,expected))
        self.lib.nav_focus(C.byref(self.s),999);self.assertEqual(self.s.exit_choice,65)
        self.press(DOWN);self.press(RIGHT);self.assertEqual(self.s.exit_choice,65)
        self.lib.nav_focus(C.byref(self.s),60);self.press(DOWN);self.assertEqual(self.s.exit_choice,60)
        self.press(UP);self.assertEqual(self.s.exit_choice,49)
        self.lib.nav_focus(C.byref(self.s),50);self.press(DOWN);self.assertEqual(self.s.exit_choice,61)
        self.press(ACCEPT);self.assertEqual(self.s.view,KEYS)        # assignment is app_shell's job
        self.press(BACK);self.assertEqual(self.s.view,PROFILE)

    def test_key_picker_mouse_row_of_runtime_06(self):
        """nav_keys: 66 keys, or 72 with the runtime .6 mouse row (side buttons, wheel); the count is clamped to 66..72 and
        the focus follows it; nav_init / nav_set_ui2 go back to 66."""
        self.ui2();self.lib.nav_open(C.byref(self.s),PROFILE);self.lib.nav_open(C.byref(self.s),KEYS)
        self.lib.nav_keys(C.byref(self.s),72);self.assertEqual(self.s.key_count,72)
        self.lib.nav_focus(C.byref(self.s),999);self.assertEqual(self.s.exit_choice,71)
        self.press(RIGHT);self.press(DOWN);self.assertEqual(self.s.exit_choice,71)
        self.press(UP);self.assertEqual(self.s.exit_choice,60)
        self.lib.nav_focus(C.byref(self.s),65);self.press(DOWN);self.assertEqual(self.s.exit_choice,71)   # "Brak" -> last mouse key
        self.lib.nav_focus(C.byref(self.s),55);self.press(DOWN);self.assertEqual(self.s.exit_choice,66)
        self.lib.nav_keys(C.byref(self.s),66);self.assertEqual(self.s.exit_choice,65)                   # row gone: focus clamped
        self.lib.nav_keys(C.byref(self.s),3);self.assertEqual(self.s.key_count,66)
        self.lib.nav_keys(C.byref(self.s),1000);self.assertEqual(self.s.key_count,72)
        self.lib.nav_set_ui2(C.byref(self.s),1);self.assertEqual(self.s.key_count,0)                    # 0 = the 66 keys

    def test_j2_list_rows_report_left_right_with_repeat(self):
        self.ui2();self.lib.nav_open(C.byref(self.s),SETTINGS);self.lib.nav_list(C.byref(self.s),5)
        self.update(RIGHT,0);self.assertEqual((self.s.pressed,self.s.exit_choice),(RIGHT,0))
        self.update(RIGHT,449);self.assertEqual(self.s.pressed,0)
        self.update(RIGHT,450);self.assertEqual(self.s.pressed,RIGHT)
        self.update(0,500);self.update(LEFT,510);self.assertEqual(self.s.pressed,LEFT)
        self.assertEqual(self.s.moves,0)
        self.update(0,520);self.update(DOWN,530);self.assertEqual((self.s.exit_choice,self.s.pressed),(1,0))
        # the grid moves instead (no value change there)
        self.lib.nav_grid(C.byref(self.s),20,6);self.press(BACK);self.s.selected=0;self.press(ACCEPT)
        self.assertEqual(self.s.view,LICENSES);self.press(RIGHT);self.assertEqual((self.s.exit_choice,self.s.pressed),(1,0))

    def test_j2_settings_list_in_ui2_two_column_grid_in_legacy(self):
        self.lib.nav_open(C.byref(self.s),SETTINGS);self.press(DOWN);self.assertEqual(self.s.exit_choice,2)
        self.s.exit_choice=3;self.press(ACCEPT);self.assertEqual(self.s.view,STORAGE)   # legacy keeps its grid
        self.ui2();self.lib.nav_open(C.byref(self.s),SETTINGS);self.lib.nav_list(C.byref(self.s),5)
        for expected in [1,2,3,4,0]:self.press(DOWN);self.assertEqual(self.s.exit_choice,expected)
        self.s.exit_choice=3;self.press(ACCEPT);self.assertEqual(self.s.view,SETTINGS)  # rows run in app_shell
        self.press(BACK);self.assertEqual(self.s.view,MENU)

    def test_j2_editor_dialogs_and_launch_block_options_and_start_safe(self):
        self.ui2()
        for view in [PROFILE,KEYS,CLOUD,LAUNCH]:
            self.s.view=view;self.press(OPTIONS);self.assertEqual(self.s.view,view)
        self.s.view=MENU;self.s.depth=0
        self.lib.nav_open(C.byref(self.s),GAME);self.lib.nav_list(C.byref(self.s),6);self.lib.nav_focus(C.byref(self.s),4)
        for view in [PROFILE,CLOUD,LAUNCH]:
            self.lib.nav_open(C.byref(self.s),view);self.assertEqual(self.s.exit_choice,0,view);self.press(BACK)
        self.assertEqual((self.s.view,self.s.exit_choice),(GAME,4))
        # Exit and logout are dialogs above the screen they were opened from.
        self.press(BACK);self.press(BACK);self.assertEqual(self.s.view,EXIT)
        self.assertEqual(self.lib.nav_parent_view(C.byref(self.s)),MENU)

    # ---------------- input mapping and input.raw ----------------
    def test_pad_map_covers_every_button(self):
        triggers=C.c_uint32(0)
        cases={0x10:UP,0x40:DOWN,0x80:LEFT,0x20:RIGHT,0x4000:ACCEPT,0x2000:BACK,0x1000:TRIANGLE,0x8000:SQUARE,
               0x400:L1,0x800:R1,0x100:L2,0x200:R2,0x2:L3,0x4:R3,0x8:OPTIONS,0x1:CREATE,0x100000:TOUCHPAD}
        for raw,nav in cases.items():
            self.assertEqual(self.lib.pad_map_buttons(raw,0,0,C.byref(triggers)),nav,hex(raw))
        self.assertEqual(self.lib.pad_known_mask(),sum(cases))
        self.assertEqual(self.lib.pad_proven_mask(),0x10|0x40|0x80|0x20|0x4000|0x2000)
        self.assertEqual(self.lib.pad_map_buttons(0x80000000|0x4000,0,0,C.byref(triggers)),ACCEPT)
        # analog triggers with hysteresis
        self.assertEqual(self.lib.pad_map_buttons(0,200,0,C.byref(triggers)),L2)
        self.assertEqual(self.lib.pad_map_buttons(0,120,0,C.byref(triggers)),L2)
        self.assertEqual(self.lib.pad_map_buttons(0,90,255,C.byref(triggers)),R2)
        self.assertEqual(self.lib.pad_map_buttons(0,0,0,C.byref(triggers)),0)
        self.assertEqual(self.lib.pad_map_buttons(0x4000,255,0,None),ACCEPT|L2)

    def diag(self):
        count=C.c_int.in_dll(self.lib,'diag_count').value
        events=(C.c_int*192).in_dll(self.lib,'diag_events')
        return [tuple(events[i*3:i*3+3]) for i in range(min(count,64))],count

    def test_input_raw_reports_aggregated_masks_only(self):
        C.c_int.in_dll(self.lib,'diag_count').value=0
        p=Pad()
        self.lib.pad_raw_observe(C.byref(p),0x4000,0,0,128,128)
        self.lib.pad_raw_observe(C.byref(p),0x4000,0,0,128,128)   # unchanged: nothing
        self.lib.pad_raw_observe(C.byref(p),0,0,0,128,128)
        self.lib.pad_raw_observe(C.byref(p),0x40000000,255,0,10,128)
        events,count=self.diag()
        raw=[e for e in events if e[0]==events[0][0]]
        codes=[(e[1],e[2]) for e in raw]
        self.assertEqual(codes,[(1,0x4000),(2,0x4000),(1,0),(1,0x40000000),(2,0x40004000),(3,0x40000000),(4,5)])
        self.assertEqual(p.raw_union,0x40004000)
        C.c_int.in_dll(self.lib,'diag_limits').value=0;C.c_int.in_dll(self.lib,'diag_masks').value=0
        for i in range(400):self.lib.pad_raw_observe(C.byref(p),i&3,0,0,128,128)
        # PAD_RAW_EVENT_LIMIT (256) mask events per run in total, then exactly one PAD_RAW_LIMIT.
        self.assertEqual(C.c_int.in_dll(self.lib,'diag_masks').value,256-3)
        self.assertEqual(C.c_int.in_dll(self.lib,'diag_limits').value,1)
        C.c_int.in_dll(self.lib,'diag_count').value=0
        for i in range(10):self.lib.pad_raw_observe(C.byref(p),i&1,0,0,128,128)
        events,count=self.diag();self.assertEqual(count,0)

    def test_backend_reports_raw_and_analog_fields(self):
        self.backend_reset();p=Pad();sample=Sample()
        self.lib.fake_data(0x8000|0x100000,128,128,1);self.lib.fake_axes(30,220,180,0)
        self.lib.pad_init(C.byref(p));self.lib.pad_poll(C.byref(p),C.byref(sample),0);self.lib.pad_poll(C.byref(p),C.byref(sample),10)
        self.assertEqual((p.raw_last,sample.buttons,p.rx,p.ry,p.l2,p.r2),(0x108000,SQUARE|TOUCHPAD|L2,30,220,180,0))
        self.lib.pad_close(C.byref(p))

if __name__=='__main__': unittest.main()
