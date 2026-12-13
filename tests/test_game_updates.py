"""Updates over the production download queue, with each provider in isolation."""
import struct
import time
import unittest
import zlib

from tests import test_download_manager as steam
from tests import test_epic_install as epic
from tests import test_gog_install as gog


class SteamUpdates(steam.DownloadManagerTests):
    def test_fake_cm_offline_estimate_is_unknown_and_auto_checks_are_throttled(self):
        cfg = self.config('metadata-only', [(20, 2, 'Game', [(self.v2, 0, '-', '')])], [])
        local = (3 << 28) | 9
        rows = self.run_dm(cfg, 'seedinstall:20:201:1111', f'seedinstall:{local}:401:4444', 'start',
                           'login', 'check:0', 'waitcheck', 'end')
        row, = self.find(rows, 'updates')['games']
        self.assertEqual((row['appid'], row['download_known'], row['disk_known']), (20, 0, 0))
        rows = self.run_dm(cfg, 'start', 'signin', 'waitcheck', 'calls', 'end')
        self.assertEqual(self.find(rows, 'calls')['appinfo'], 0)
        self.assertEqual(self.find(rows, 'updates')['games'][0]['appid'], 20)

    def test_check_persists_results_and_throttle_then_queues_selected(self):
        cdn = self.cdn(self.v1, self.v2)
        versions = [self.config('v%d' % build, [(20, build, 'Game', [(depot, 0, '-', '')])], [cdn.port])
                    for build, depot in ((1, self.v1), (2, self.v2))]
        self.run_dm(versions[0], 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        previous_chunks = cdn.chunk_requests()
        rows = self.run_dm(versions[1], 'start', 'login', 'check:0', 'waitcheck', 'end')
        row, = self.find(rows, 'updates')['games']
        old_chunks = set(self.v1.bodies)
        expected = sum(len(data) for sha, data in self.v2.bodies.items() if sha not in old_chunks)
        self.assertEqual((row['appid'], row['download_known'], row['download']), (20, 1, expected))
        self.assertEqual((row['disk_known'], row['delta']), (1, self.v2.size - self.v1.size))
        self.assertEqual(cdn.chunk_requests(), previous_chunks)
        rows = self.run_dm(versions[1], 'start', 'signin', 'waitcheck', 'calls', 'selectupdate:20', 'updates',
                           'queueupdates:0', 'wait:20:4:60000', 'updates', 'end')
        self.assertEqual(self.find(rows, 'calls')['appinfo'], 0)
        self.assertEqual(self.find(rows, 'updates', 1)['games'][0]['selected'], 1)
        self.assertEqual(self.find(rows, 'wait')['op'], steam.UPDATE)
        self.assertEqual(self.find(rows, 'updates', 2)['games'], [])

    def test_cancel_before_slow_manifest_finishes(self):
        cdn = self.cdn(self.v1, self.v2)
        v1 = self.config('v1', [(20, 1, 'Game', [(self.v1, 0, '-', '')])], [cdn.port])
        v2 = self.config('v2', [(20, 2, 'Game', [(self.v2, 0, '-', '')])], [cdn.port])
        self.run_dm(v1, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        cdn.delay = 2
        rows = self.run_dm(v2, 'start', 'login', 'check:0', 'sleep:200', 'stopcheck', 'waitcheck', 'end')
        self.assertEqual(self.find(rows, 'updates')['games'], [])
        self.assertEqual(self.find(rows, 'updates')['checking'], 0)


    def write_check_times(self, steam_at):
        # game-updates.bin (download_manager.c): header with the per-provider check times, no entries.
        data = bytearray(b'PS5UPD1\0' + struct.pack('<III', 1, 0, 0) + bytes(4) + struct.pack('<QQQ', steam_at, 0, 0))
        struct.pack_into('<I', data, 16, zlib.crc32(bytes(data)))
        path = self.work / 'state/game-updates.bin'; path.write_bytes(bytes(data)); path.chmod(0o600)

    def test_check_time_in_the_future_counts_as_expired(self):
        # F4: a check time saved while the clock was wrong (a year ahead) must not block the start-up check until then.
        cfg = self.config('metadata-only', [(20, 2, 'Game', [(self.v2, 0, '-', '')])], [])
        now = int(time.time())
        for at, expected, seed in ((now + 365 * 86400, 1, ['seedinstall:20:201:1111']), (now - 60, 0, [])):
            self.write_check_times(at)
            rows = self.run_dm(cfg, *seed, 'start', 'login', 'sleep:300', 'waitcheck', 'calls', 'end')
            self.assertEqual(self.find(rows, 'calls')['appinfo'], expected, at)

    def test_manual_check_gets_a_turn_between_two_downloads(self):
        # F3: a check asked for during a download shows "waiting" and runs right after that job, before the next queued one.
        # (One game: after job 30, Check now would also list game 30 itself, whose check takes the turn after job 40.)
        c = self.cdn(self.v1, self.many)
        cfg = self.config('c.txt', [(20, 1, 'Game', [(self.v1, 0, '-', '')]), (30, 7, 'Big', [(self.many, 0, '-', '')]),
                                    (40, 8, 'Big2', [(self.many, 0, '-', '')])], [c.port])
        self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
        c.delay = 0.03
        rows = self.run_dm(cfg, 'start', 'login', 'sleep:300', 'waitcheck', 'install:30:1', 'install:40:1', 'sleep:300',
                           'check:20', 'updates', 'waitcheck', 'status', 'wait:40:4:60000', 'end', env={'DM_CONNECTIONS': '1'})
        waiting = self.find(rows, 'updates', 1)
        self.assertEqual((waiting['checking'], waiting['waiting']), (1, 1))
        states = {e['appid']: e['state'] for e in self.find(rows, 'status')['entries']}
        self.assertEqual(states[30], steam.DONE)
        self.assertIn(states[40], (steam.QUEUED, steam.RUNNING))   # the check did not wait for the whole queue
        self.assertEqual(self.find(rows, 'wait')['state'], steam.DONE)


class EpicUpdates(epic.EpicInstallTests):
    def test_epic_only_lists_transfer_bytes_without_using_steam(self):
        srv = self.server(self.v1, self.dlc1)
        self.run_dm('epicready:1', 'start', f'install:{epic.GAME}:1', f'wait:{epic.GAME}:4:60000', 'end')
        srv.builds['Sugar'] = self.v2
        needed = set(self.v2.chunk_of['Bin/Game.exe']) | set(self.v2.chunk_of['Content/new.pak'])
        rows = self.run_dm('epicready:1', 'start', 'check:0', 'waitcheck', 'queueupdates:1',
                           f'wait:{epic.GAME}:4:60000', 'calls', 'end')
        status = self.find(rows, 'updates')
        row, = status['games']
        self.assertEqual((status['ready'], row['appid'], row['download_known']), (2, epic.GAME, 1))
        self.assertEqual(row['download'], sum(len(self.v2.chunks[c]) for c in needed))
        self.assertEqual(self.find(rows, 'wait')['op'], steam.UPDATE)
        self.assertEqual(self.find(rows, 'calls')['appinfo'], 0)


class GogUpdates(gog.GogInstallTests):
    def test_gog_only_lists_transfer_bytes_and_queues_update(self):
        srv = self.server()
        self.run_dm('gogready:1', 'start', f'install:{gog.GAME}:1', f'wait:{gog.GAME}:4:60000', 'end')
        srv.build = self.v2
        srv.old = [self.v1]
        previous = len(srv.chunk_gets())
        rows = self.run_dm('gogready:1', 'start', 'check:0', 'waitcheck', 'queueupdates:1',
                           f'wait:{gog.GAME}:4:60000', 'calls', 'end')
        status = self.find(rows, 'updates')
        row, = status['games']
        transferred = {path.rsplit('/', 1)[1] for path in srv.chunk_gets()[previous:]}
        self.assertEqual((status['ready'], row['appid'], row['download_known']), (4, gog.GAME, 1))
        self.assertEqual(row['download'], sum(len(self.v2.base.chunks[chunk]) for chunk in transferred))
        self.assertEqual(self.find(rows, 'wait')['op'], steam.UPDATE)
        self.assertEqual(self.find(rows, 'calls')['appinfo'], 0)


def load_tests(loader, tests, pattern):
    # Reuse fixtures without running their existing cases twice.
    return unittest.TestSuite(cls(name) for cls in (SteamUpdates, EpicUpdates, GogUpdates)
                              for name in cls.__dict__ if name.startswith('test_'))
