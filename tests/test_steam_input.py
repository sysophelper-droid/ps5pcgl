"""Steam Input map for gbe_fork (PEERS_2026-11-16 item 33a): steam_input_manifest.vdf -> controller configuration ->
steam_settings/controller/<set>.txt text (src/steam_input.c under ASan/UBSan; managed memory back to 0 after every run).

The configurations below are synthetic, written to the structure of Steam's "controller_mappings" files (actions,
action_layers, group, preset/group_source_bindings, Full_Press activators). Expected lines follow gbe_fork
release-2026_09_27 README.release.md "Controller" (ACTION=BUTTON[,BUTTON][=source mode])."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
FIXTURE = ROOT / 'tests/fixtures/steam_input'
MAP, NONE, LOST, BAD = range(4)
OFF, AUTO, FULL = range(3)


def press(action_set, action):
    return '{ "activators" { "Full_Press" { "bindings" { "binding" "game_action %s %s, %s" } } } }' % (action_set, action, action)


def group(gid, mode, inputs=None, gameactions=None):
    body = '"id" "%s" "mode" "%s"' % (gid, mode)
    if inputs:
        body += ' "inputs" { %s }' % ' '.join('"%s" %s' % (name, value) for name, value in inputs)
    if gameactions:
        body += ' "gameactions" { %s }' % ' '.join('"%s" "%s"' % kv for kv in gameactions)
    return '\t"group" { %s }\n' % body


def preset(pid, name, sources):
    return '\t"preset" { "id" "%s" "name" "%s" "group_source_bindings" { %s } }\n' % (
        pid, name, ' '.join('"%s" "%s"' % kv for kv in sources))


def config(look_source='"2" "right_joystick active"', extra_presets=''):
    """InGame + Menu action sets, an action layer, a long press, a key binding and a mouse group (9, inactive by default)."""
    text = '"controller_mappings"\n{\n\t"version" "3"\n\t"controller_type" "controller_xboxone"\n'
    text += ('\t"actions" { "InGame" { "title" "#InGame" "StickPadGyro" { "Move" { "title" "#Move" "input_mode" "joystick_move" }'
             ' "Look" { "title" "#Look" "input_mode" "absolute_mouse" } } "AnalogTrigger" { "Accelerate" "#A" "Brake" "#B" }'
             ' "Button" { "Jump" "#J" "Pause" "#P" "Interact" "#I" "Sprint" "#S" "HoldMenu" "#H" } }'
             ' "Menu" { "title" "#Menu" "Button" { "Up" "#U" "Down" "#D" "Select" "#S" "Back" "#B" } } }\n')
    text += '\t"action_layers" { "Vehicle" { "title" "#V" "legacy_set" "0" "set_layer" "1" "parent_set_name" "InGame" } }\n'
    long_press = ('{ "activators" { "Full_Press" { "bindings" { "binding" "game_action InGame Interact, Interact" } }'
                  ' "Long_Press" { "bindings" { "binding" "game_action InGame HoldMenu, Hold" } } } }')
    key = '{ "activators" { "Full_Press" { "bindings" { "binding" "key_press SPACE, Space" } } } }'
    text += group(0, 'four_buttons', [('button_a', press('InGame', 'Jump')), ('button_x', long_press), ('button_y', key)])
    text += group(1, 'joystick_move', [('click', press('InGame', 'Sprint'))], [('InGame', 'Move')])
    text += group(2, 'joystick_move', None, [('InGame', 'Look')])
    text += group(3, 'trigger', [('click', press('InGame', 'Brake'))], [('InGame', 'Brake')])
    text += group(4, 'trigger', None, [('InGame', 'Accelerate')])
    text += group(5, 'switches', [('button_escape', press('InGame', 'Pause')), ('left_bumper', press('InGame', 'Jump'))])
    text += group(6, 'dpad', [('dpad_north', press('Menu', 'Up')), ('dpad_south', press('Menu', 'Down'))])
    text += group(7, 'four_buttons', [('button_a', press('Menu', 'Select')), ('button_b', press('Menu', 'Back'))])
    text += group(8, 'dpad', [('dpad_north', press('Menu', 'Up')), ('dpad_south', press('Menu', 'Down'))])
    text += group(9, 'absolute_mouse', None, [('InGame', 'Look')])
    text += '\t"preset" { "id" "0" "name" "InGame" "group_source_bindings" { "0" "button_diamond active" "1" "joystick active" %s' \
            ' "3" "left_trigger active" "4" "right_trigger active" "5" "switch active" "9" "right_joystick inactive" } }\n' % look_source
    text += preset(1, 'Menu', [('6', 'dpad active'), ('7', 'button_diamond active'), ('8', 'joystick active')])
    text += preset(2, 'Vehicle', [('0', 'button_diamond active')])
    text += extra_presets
    return text + '}\n'


INGAME = ('Jump=A,LBUMPER\nInteract=X\nMove=LJOY=joystick_move\nSprint=LSTICK\nLook=RJOY=joystick_move\n'
          'Brake=LTRIGGER,DLTRIGGER=trigger\nAccelerate=RTRIGGER=trigger\nPause=START\n')
MENU = 'Up=DUP,DLJOYUP\nDown=DDOWN,DLJOYDOWN\nSelect=A\nBack=B\n'
MANIFEST = ('"Action Manifest"\n{\n\t"configurations"\n\t{\n\t\t"controller_ps4" { "0" { "path" "ps4.vdf" } }\n'
            '\t\t"controller_xboxone" { "0" { "path" "%s" } "1" { "path" "second.vdf" } }\n\t}\n'
            '\t"localization" { "english" { "title" "Say \\"hi\\"" } }\n}\n')


class SteamInputTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.harness = Path(cls.tmp.name) / 'steam_input_harness'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-fno-sanitize-recover=undefined', '-I', str(ROOT / 'src'), str(FIXTURE / 'harness.c'),
                        str(ROOT / 'src/steam_input.c'), str(ROOT / 'src/steam_vdf.c'), str(ROOT / 'src/steam_wire.c'),
                        str(ROOT / 'src/memory_budget.c'), '-o', str(cls.harness)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def setUp(self):
        self.t = tempfile.TemporaryDirectory()
        self.w = Path(self.t.name)

    def tearDown(self):
        self.t.cleanup()

    def run_h(self, *lines):
        p = subprocess.run([str(self.harness)], input='\n'.join(lines) + '\nend\n', capture_output=True, text=True, timeout=120,
                           env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0'})
        self.assertEqual(p.returncode, 0, p.stderr[-3000:])
        out = [json.loads(x) for x in p.stdout.splitlines()]
        self.assertEqual(out[-1]['memory'], 0)
        return out

    def file(self, name, text, encoding='utf-8'):
        path = self.w / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text if isinstance(text, bytes) else text.encode(encoding))
        return path

    def convert(self, text, full=0):
        return self.run_h('convert\t%s\t%d' % (self.file('c.vdf', text), full))[0]

    def test_presets_of_action_sets_become_gbe_lines(self):
        """Each action set's preset -> one file text; layers, long presses and key bindings stay out; a stick's click, a
        trigger's click (DLTRIGGER) and a joystick in dpad mode (DLJOY*) map as gbe names them; actions merge buttons."""
        r = self.convert(config())
        self.assertEqual((r['rc'], r['status'], r['lost']), (0, MAP, 0))
        self.assertEqual(r['sets'], [['InGame', INGAME], ['Menu', MENU]])

    def test_a_mouse_stick_empties_the_auto_map_and_full_keeps_the_rest(self):
        """Euro Truck Simulator 2's case: the right stick moves a mouse (absolute_mouse) - AUTO writes nothing (the game keeps
        its XInput pad), FULL writes the sets without that action; the lost action is named set/action."""
        text = config(look_source='"9" "right_joystick active"')
        auto, full = self.convert(text, 0), self.convert(text, 1)
        self.assertEqual((auto['rc'], auto['status'], auto['count'], auto['lost'], auto['lost_names']), (0, LOST, 0, 1, ['InGame/Look']))
        self.assertEqual((full['status'], full['lost']), (MAP, 1))
        self.assertEqual(full['sets'][0], ['InGame', INGAME.replace('Look=RJOY=joystick_move\n', '')])
        self.assertEqual(full['sets'][1], ['Menu', MENU])

    def test_trigger_in_button_mode_and_unknown_sources_do_not_count_as_lost(self):
        extra = group(10, 'single_button', [('click', press('Extra', 'Fire'))]) + group(11, 'absolute_mouse', None, [('Extra', 'Aim')])
        text = config().replace('"Menu" { "title" "#Menu"', '"Extra" { "Button" { "Fire" "#F" } } "Menu" { "title" "#Menu"')
        text = text.replace('\t"preset" { "id" "0"', extra + '\t"preset" { "id" "0"')
        text = text[:-2] + preset(3, 'Extra', [('10', 'right_trigger active'), ('11', 'gyro active'), ('11', 'right_trackpad active')]) + '}\n'
        r = self.convert(text)
        self.assertEqual((r['status'], r['lost']), (MAP, 0))
        self.assertEqual(r['sets'][2], ['Extra', 'Fire=DRTRIGGER\n'])

    def test_modeshift_inactive_duplicate_ids_and_bad_names(self):
        text = config()
        text = text.replace('"5" "switch active"', '"5" "switch active modeshift"')
        text = text.replace('\t"preset" { "id" "0"', group(0, 'four_buttons', [('button_b', press('InGame', 'Ignored'))]) +
                            group(12, 'four_buttons', [('button_b', press('InGame', 'bad.name'))]) + '\t"preset" { "id" "0"')
        text = text.replace('"9" "right_joystick inactive"', '"9" "right_joystick inactive" "12" "button_diamond active"')
        r = self.convert(text)
        ingame = dict(r['sets'])['InGame']
        self.assertNotIn('Pause', ingame)          # modeshift group
        self.assertIn('Jump=A\n', ingame)          # left bumper was in the modeshift group
        self.assertNotIn('Ignored', ingame)        # second group with id 0: the first wins
        self.assertNotIn('bad', ingame)            # not a plain name

    def test_not_a_configuration_malformed_and_bom(self):
        self.assertEqual(self.convert(MANIFEST % 'x.vdf')['status'], NONE)          # another root: nothing
        bad = self.convert('"controller_mappings" { "group" { "id" "1" ')
        self.assertEqual((bad['rc'], bad['errno'], bad['status'], bad['count']), (-1, 22, BAD, 0))
        bom = self.convert(b'\xef\xbb\xbf' + config().encode() + b'\0\0')
        self.assertEqual((bom['status'], bom['count']), (MAP, 2))
        legacy = self.convert('"controller_mappings" { "actions" { "Set" { "Button" { "A" "#A" } } } ' + group(0, 'four_buttons', [('button_a', press('Set', 'A'))]) +
                              preset(0, 'Default', [('0', 'button_diamond active')]) + '}')
        self.assertEqual((legacy['status'], legacy['count']), (NONE, 0))          # legacy "Default" preset without its set

    def test_limits_refuse_instead_of_cutting(self):
        sets = ' '.join('"S%d" { "Button" { "A" "#A" } }' % i for i in range(33))
        groups = ''.join(group(i, 'four_buttons', [('button_a', press('S%d' % i, 'A'))]) for i in range(33))
        presets = ''.join(preset(i, 'S%d' % i, [(str(i), 'button_diamond active')]) for i in range(33))
        r = self.convert('"controller_mappings" { "actions" { %s } %s%s}' % (sets, groups, presets))
        self.assertEqual((r['rc'], r['errno'], r['status'], r['count']), (-1, 7, BAD, 0))
        many = ''.join(group(i, 'four_buttons') for i in range(1025))
        r = self.convert('"controller_mappings" { %s }' % many)
        self.assertEqual((r['rc'], r['errno']), (-1, 7))
        thirty_two = '"controller_mappings" { "actions" { %s } %s%s}' % (
            ' '.join('"S%d" { "Button" { "A" "#A" } }' % i for i in range(32)),
            ''.join(group(i, 'four_buttons', [('button_a', press('S%d' % i, 'A'))]) for i in range(32)),
            ''.join(preset(i, 'S%d' % i, [(str(i), 'button_diamond active')]) for i in range(32)))
        self.assertEqual(self.convert(thirty_two)['count'], 32)

    def test_manifest_picks_xbox_then_playstation_and_fixes_backslashes(self):
        a = self.file('m1.vdf', MANIFEST % 'Controller\\Xbox_Config.vdf')       # a bare '\' as Steam writes it
        b = self.file('m2.vdf', MANIFEST % 'Controller\\\\Xbox.vdf')            # an escaped one
        c = self.file('m3.vdf', MANIFEST.replace('controller_xboxone', 'controller_steamcontroller_gordon') % 'x.vdf')
        d = self.file('m4.vdf', '"Action Manifest" { "actions" { } }')
        e = self.file('m5.vdf', '"Action Manifest" { "configurations" ')
        out = self.run_h(*['path\t%s' % x for x in (a, b, c, d, e)], 'path\t%s\t5' % a)
        self.assertEqual([(x['rc'], x['path']) for x in out[:6]],
                         [(0, 'Controller/Xbox_Config.vdf'), (0, 'Controller/Xbox.vdf'), (0, 'ps4.vdf'), (1, ''), (-1, ''), (-1, '')])

    def test_manifest_search_order_depth_hidden_and_links(self):
        g = self.w / 'game'
        self.file('game/b/steam_input_manifest.vdf', 'x')
        self.file('game/a/deep/STEAM_INPUT_MANIFEST.VDF', 'x')
        self.file('game/.hidden/steam_input_manifest.vdf', 'x')
        out = self.run_h('find\t%s' % g)
        self.assertEqual((out[0]['rc'], out[0]['rel']), (0, 'a/deep/STEAM_INPUT_MANIFEST.VDF'))
        self.file('game/Steam_Input_Manifest.vdf', 'x')                       # the folder's own file before its subfolders
        self.assertEqual(self.run_h('find\t%s' % g)[0]['rel'], 'Steam_Input_Manifest.vdf')
        h = self.w / 'h'
        self.file('h/1/2/3/4/5/6/7/steam_input_manifest.vdf', 'x')            # deeper than STEAM_INPUT_DEPTH_MAX
        (self.w / 'h/link').symlink_to(self.w / 'game')
        os.symlink(self.w / 'game/b/steam_input_manifest.vdf', self.w / 'h/steam_input_manifest.vdf.lnk')
        os.symlink(self.w / 'game/b/steam_input_manifest.vdf', self.w / 'h/1/steam_input_manifest.vdf')
        out = self.run_h('find\t%s' % h, 'find\t%s' % (self.w / 'missing'))
        self.assertEqual((out[0]['rc'], out[1]['rc'], out[1]['errno']), (1, -1, 2))

    def test_load_whole_chain_with_case_insensitive_path(self):
        g = self.w / 'game'
        self.file('game/Data/steam_input_manifest.vdf', MANIFEST % 'Controller\\Xbox_Config.vdf')
        self.file('game/Data/controller/XBOX_CONFIG.vdf', config())
        out = self.run_h('load\t%s\t%d' % (g, AUTO), 'load\t%s\t%d' % (g, OFF), 'load\t%s\t%d' % (self.w / 'none', AUTO))
        self.assertEqual((out[0]['rc'], out[0]['count']), (MAP, 2))
        self.assertEqual(out[0]['sets'], [['InGame', INGAME], ['Menu', MENU]])
        self.assertEqual((out[1]['rc'], out[1]['count']), (NONE, 0))
        self.assertEqual(out[2]['rc'], BAD)                                     # no such folder
        # one diag line per load that ran (off: none): 5110 + status, value count / errno
        self.assertEqual([d[1] for d in out[-1]['diag']], [5110, 5113])
        self.assertEqual(out[-1]['diag'][0][2], 2)

    def test_load_refuses_escape_missing_config_and_reports_lost(self):
        g = self.w / 'game'
        self.file('outside.vdf', config())
        self.file('game/steam_input_manifest.vdf', MANIFEST % '../outside.vdf')
        self.assertEqual(self.run_h('load\t%s\t1' % g)[0]['rc'], BAD)
        self.file('game/steam_input_manifest.vdf', MANIFEST % 'missing.vdf')
        self.assertEqual(self.run_h('load\t%s\t1' % g)[0]['rc'], BAD)
        self.file('game/steam_input_manifest.vdf', '"Action Manifest" { "actions" { } }')
        self.assertEqual(self.run_h('load\t%s\t1' % g)[0]['rc'], NONE)
        self.file('game/steam_input_manifest.vdf', MANIFEST % 'cfg/x.vdf')
        self.file('game/cfg/x.vdf', config(look_source='"9" "right_joystick active"'))
        out = self.run_h('load\t%s\t1' % g, 'load\t%s\t2' % g)
        self.assertEqual((out[0]['rc'], out[0]['lost'], out[1]['rc'], out[1]['count']), (LOST, 1, MAP, 2))
        self.assertEqual([d[1:] for d in out[-1]['diag']], [[5112, 1], [5110, 2]])
        os.remove(g / 'cfg/x.vdf')
        (g / 'cfg/x.vdf').symlink_to(self.w / 'outside.vdf')
        self.assertEqual(self.run_h('load\t%s\t1' % g)[0]['rc'], BAD)            # a link is never followed

    def test_policy_and_names(self):
        out = self.run_h('policy\t275850\t-', 'policy\t275850\toff', 'policy\t1\tfull', 'policy\t1\tAUTO', 'policy\t1\t2',
                         'policy\t1\tyes', 'policy\t1\t-', 'name\tIn-Game_1', 'name\tbad name', 'name\t' + 'x' * 63, 'name\t' + 'x' * 64,
                         'null')
        self.assertEqual([x['policy'] for x in out[:7]], [AUTO, OFF, FULL, AUTO, FULL, OFF, OFF])
        self.assertEqual([x['ok'] for x in out[7:11]], [1, 0, 1, 0])
        self.assertEqual(out[11]['r'], [-1, -1, BAD, -1, -1])


if __name__ == '__main__':
    unittest.main()
