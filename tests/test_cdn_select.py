"""Bounded CDN samples, ranking, manual preference and mirror fallback."""
import struct
import time
import unittest
import zlib

from tests import test_download_manager as steam
from tests import test_epic_install as epic
from tests import test_gog_install as gog
from tests import test_steam_cdn as cdn


class ProbeTests(cdn.CdnTests):
    def test_range_has_byte_limit_and_accepts_partial_response(self):
        def handle(server, tls, request, conn, index):
            if index == 1:
                tls.sendall(cdn.response(206, b'x' * 4096, ['Content-Range: bytes 0-4095/4096']))
            else:
                tls.sendall(cdn.response(200, b'', ['Content-Length: 2097153'], length=False))

        server = cdn.FakeCdn(handle)
        results, stats = self.run_ops(server, 'probe:500:' + cdn.PATH, 'probe:500:' + cdn.PATH)
        self.assertGreater(results[0]['rate'], 0)
        self.assertEqual(results[1]['rate'], 0)
        self.assertEqual(stats['body_bytes'], 4096)
        self.assertTrue(all(b'Range: bytes=0-2097151\r\n' in request for request in server.requests))

    def test_sample_deadline_and_cancel(self):
        def handle(server, tls, request, conn, index):
            cdn.time.sleep(.5)
            tls.sendall(cdn.response(200, b'x' * 4096))

        server = cdn.FakeCdn(handle)
        results, _ = self.run_ops(server, 'probe:120:' + cdn.PATH, 'cancel:40', 'probe:1000:' + cdn.PATH)
        self.assertEqual([x['rate'] for x in results], [0, 0])
        self.assertLess(results[0]['ms'], 300)
        self.assertLess(results[1]['ms'], 300)


    def test_slow_link_is_rated_from_the_bytes_received_by_the_deadline(self):
        # F1 (review): a sample cut off by the deadline still gives a rate when enough bytes arrived; a trickle does not.
        def handle(server, tls, request, conn, index):
            tls.sendall(cdn.response(206, b'', ['Content-Length: 2097152'], length=False))
            tls.sendall(b'x' * (256 * 1024 if index == 1 else 4096))
            cdn.time.sleep(1.2)
            return False

        server = cdn.FakeCdn(handle)
        results, stats = self.run_ops(server, 'probe:500:' + cdn.PATH, 'probe:500:' + cdn.PATH)
        self.assertGreater(results[0]['rate'], 0)
        self.assertLess(results[0]['ms'], 900)
        self.assertEqual(results[1]['rate'], 0)
        self.assertEqual(stats['body_bytes'], 256 * 1024 + 4096)


    def test_small_bodies_are_asked_again_on_the_same_connection(self):
        # 1.4.3: one small chunk measures the round trip; the sample repeats it on its keep-alive connection (at most 8 requests
        # or 256 KiB), and stops at once when the server closes the connection.
        def handle(server, tls, request, conn, index):
            closing = conn == 2
            tls.sendall(cdn.response(200, b'x' * 4096, ['Connection: close'] if closing else []))
            return not closing

        server = cdn.FakeCdn(handle)
        results, stats = self.run_ops(server, 'probe:2000:' + cdn.PATH, 'probe:2000:' + cdn.PATH)
        self.assertTrue(all(x['rate'] > 0 for x in results), results)
        self.assertEqual(server.connections, 2)
        self.assertEqual(stats['requests'], 8 + 1)
        self.assertEqual(stats['body_bytes'], 9 * 4096)
        self.assertTrue(all(b'Connection: keep-alive\r\n' in request for request in server.requests))

    def test_stalled_repeat_keeps_the_fast_first_measurement(self):
        # Review fix: a fast complete 128 KiB response, then the keep-alive repeat stalls without a byte. The sample is the
        # first response's rate - the same as when the server closes after it - not its bytes spread over the whole timeout.
        seen = {}
        def handle(server, tls, request, conn, index):
            seen[conn] = seen.get(conn, 0) + 1
            if seen[conn] == 1:                                 # index counts the server's requests, not the connection's
                tls.sendall(cdn.response(200, b'x' * (128 * 1024), ['Connection: close'] if conn == 2 else []))
                return conn != 2
            time.sleep(2.5)
            return False

        server = cdn.FakeCdn(handle)
        results, stats = self.run_ops(server, 'probe:1500:' + cdn.PATH, 'probe:1500:' + cdn.PATH)
        stalled, closed = results[0]['rate'], results[1]['rate']
        self.assertGreater(stalled, 1000000, results)          # bug: 128 KiB / 1,5 s = ~87 KB/s
        self.assertGreater(closed, 1000000, results)


def cdn_state(providers):
    """cdn-speeds.bin (download_manager.c): per provider (tested, winner, [(host, bytes per second, seen)])."""
    body = b''
    for tested, winner, hosts in providers:
        body += struct.pack('<IIQ', len(hosts), 0, tested) + winner.encode().ljust(128, b'\0')
        for host, rate, seen in hosts:
            body += struct.pack('<QII', seen, rate, 0) + host.encode().ljust(128, b'\0')
    data = bytearray(b'PS5CDN1\0' + struct.pack('<III', 1, 24 + len(body), 0) + bytes(4) + body)
    struct.pack_into('<I', data, 16, zlib.crc32(bytes(data)))
    return bytes(data)


def write_state(work, name, data):
    path = work / 'state' / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.parent.chmod(0o700)                  # the private store accepts only a 0700 folder
    path.write_bytes(data)
    path.chmod(0o600)


class SteamServerChoice(steam.DownloadManagerTests):
    def test_full_host_list_replaces_the_oldest_and_bad_files_are_ignored(self):
        # F2: 60 remembered hosts; the one Steam offers now takes the slot of the oldest that is not the winner.
        # F7: the state file is a versioned, checked record; a damaged or newer one is ignored.
        c = self.cdn(self.v1)
        cfg = self.config('c.txt', [(20, 1, 'Game', [(self.v1, 0, '-', '')])], [c.port])
        hosts = [('h%d.example' % i, 1000 + i, 1000 + i) for i in range(60)]
        good = cdn_state([(int(time.time()), 'h0.example', hosts), (0, '', []), (0, '', [])])
        broken = bytearray(good); broken[-1] ^= 1
        newer = bytearray(good); struct.pack_into('<I', newer, 8, 2); struct.pack_into('<I', newer, 16, 0)
        struct.pack_into('<I', newer, 16, zlib.crc32(bytes(newer)))
        for bad in (b'garbage', bytes(broken), bytes(newer)):
            write_state(self.work, 'cdn-speeds.bin', bad)
            self.assertEqual(self.find(self.run_dm(cfg, 'start', 'cdnview:0', 'end'), 'cdnview')['hosts'], {})
        write_state(self.work, 'cdn-speeds.bin', good)
        rows = self.run_dm(cfg, 'start', 'cdnview:0', 'login', 'install:20:1', 'wait:20:4:60000', 'cdnview:0', 'end')
        self.assertEqual(len(self.find(rows, 'cdnview')['hosts']), 60)
        after = self.find(rows, 'cdnview', 1)
        self.assertEqual(self.find(rows, 'wait')['state'], steam.DONE)
        self.assertEqual(len(after['hosts']), 60)
        self.assertIn('127.0.0.1', after['hosts'])
        self.assertIn('h0.example', after['hosts'])           # the winner is kept
        self.assertNotIn('h1.example', after['hosts'])        # the oldest other host made room
        self.assertEqual(after['winner'], 'h0.example')
        again = self.find(self.run_dm(cfg, 'start', 'cdnview:0', 'end'), 'cdnview')
        self.assertEqual(again['hosts'], after['hosts'])      # saved in the same format

    def test_steam_test_servers_measures_a_large_chunk_not_the_first_tiny_one(self):
        # 1.4.3 console: "Test servers" showed 0,00 MB/s for every Steam server while Epic and GOG were right. The Steam test
        # sampled chunk 0 - the first file's first chunk, here like on real depots a few dozen bytes - so one round trip of a
        # tiny body was the "speed". The fake content server answers like Steam's: /depot/<id>/chunk/<sha1>, the whole chunk
        # with 200 + Content-Length (Range ignored), keep-alive, and a time to first byte (cache lookup) on every request.
        import random
        big = random.Random('prof143-big').randbytes(512 * 1024)
        depot = steam.Depot(self.crypt, 205, 2050, steam.KEY201, [('a/readme.txt', b'tiny readme\n'), ('data/big.pak', big, 512 * 1024)])
        small = min(depot.bodies, key=lambda sha: len(depot.bodies[sha])); large = max(depot.bodies, key=lambda sha: len(depot.bodies[sha]))
        self.assertLess(len(depot.bodies[small]), 256)
        c = self.cdn(depot); c.delay = .03
        cfg = self.config('c.txt', [(20, 1, 'Game', [(depot, 0, '-', '')])], [c.port])
        for installed in (False, True):
            with self.subTest(installed=installed):
                if installed:
                    rows = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'end')
                    self.assertEqual(self.find(rows, 'wait')['state'], steam.DONE)
                c.reset()
                rows = self.run_dm(cfg, 'start', 'login', 'cdntest:0', 'cdnwait:0', 'end')
                view = self.find(rows, 'cdnview')
                rate = view['hosts']['127.0.0.1']
                self.assertGreater(rate, 1000000, view)          # > 1,00 MB/s on loopback (was ~0,00 with the tiny chunk)
                self.assertEqual(view['winner'], '127.0.0.1')
                with c.lock: probed = [p for p in c.counts if '/chunk/' in p]
                self.assertEqual(probed, ['/depot/205/chunk/' + large])

    def test_steam_test_servers_sample_discovery_has_one_deadline(self):
        # Review fix: without an installed game the test looks through up to three manifests for a chunk of >= 64 KiB. A slow
        # later manifest must not hold the queue: discovery shares one budget (the harness: the 2 s CDN timeout) and, when it
        # runs out, the best chunk already found (here the small depot's largest) is measured.
        import random
        small = steam.Depot(self.crypt, 206, 2060, steam.KEY201, [('a/one.txt', b'one\n' * 300), ('a/two.txt', b'two\n' * 2000)])
        big = steam.Depot(self.crypt, 207, 2070, steam.KEY201, [('data/big.pak', random.Random('prof143-deadline').randbytes(512 * 1024), 512 * 1024)])
        c = self.cdn(small, big)
        plain = c.handle
        def handle(server, tls, request, conn_no, req_no):
            if b'/depot/207/manifest/' in request: time.sleep(5)   # within the 6 s body timeout: before the fix it was waited for
            return plain(server, tls, request, conn_no, req_no)
        c.server.handler = handle
        cfg = self.config('d.txt', [(20, 1, 'Game', [(small, 0, '-', ''), (big, 0, '-', '')])], [c.port])
        started = time.monotonic()
        rows = self.run_dm(cfg, 'start', 'login', 'cdntest:0', 'cdnwait:0', 'end')
        took = time.monotonic() - started
        view = self.find(rows, 'cdnview')
        with c.lock: probed = [p for p in c.counts if '/chunk/' in p]
        best = max(small.bodies, key=lambda sha: len(small.bodies[sha]))
        self.assertEqual(probed, ['/depot/206/chunk/' + best], view)
        self.assertGreater(view['hosts'].get('127.0.0.1', 0), 0, view)
        self.assertLess(took, 4.5)

    def test_hosts_without_https_are_never_offered_or_preferred(self):
        # F5: a manual choice of a host that declared no HTTPS never goes first, and such hosts are not offered.
        c = self.cdn(self.v1)
        cfg = self.config('c.txt', [(20, 1, 'Game', [(self.v1, 0, '-', '')])], [],
                          ['server plain.invalid 9 nohttps', 'server 127.0.0.1 %d' % c.port])
        write_state(self.work, 'cdn-hosts-v1.bin', b'plain.invalid'.ljust(128, b'\0') + bytes(256))
        rows = self.run_dm(cfg, 'start', 'login', 'install:20:1', 'wait:20:4:60000', 'cdnview:0', 'end')
        self.assertEqual((self.find(rows, 'wait')['state'], self.find(rows, 'wait')['error']), (steam.DONE, 0))
        view = self.find(rows, 'cdnview')
        self.assertEqual(view['manual'], 'plain.invalid')
        self.assertEqual(set(view['hosts']), {'127.0.0.1'})

    def test_failed_state_write_keeps_the_choice_for_the_next_save(self):
        # F6: a write that fails (read-only state folder) leaves the manual choice dirty; it is saved once writes work.
        write_state(self.work, 'cdn-speeds.bin', cdn_state([(0, '', [('a.example', 0, 1), ('b.example', 0, 2)]), (0, '', []), (0, '', [])]))
        cfg = self.config('c.txt', [], [])
        rows = self.run_dm(cfg, 'start', 'sleep:300', 'statemode:500', 'cdnpick:0:2', 'sleep:1500', 'statemode:700', 'cdnview:0', 'end')
        self.assertEqual(self.find(rows, 'cdnpick')['rc'], 0)
        self.assertEqual(self.find(rows, 'cdnview')['manual'], 'b.example')
        rows = self.run_dm(cfg, 'start', 'cdnview:0', 'end')
        self.assertEqual(self.find(rows, 'cdnview')['manual'], 'b.example')


class EpicServerChoice(epic.EpicInstallTests):
    def test_manual_persists_and_falls_back_to_measured_winner(self):
        srv = self.server(self.v1, self.dlc1)
        srv.probe_delay[epic.CDN_A] = .15
        self.run_dm('epicready:1', 'start', f'install:{epic.GAME}:1', f'wait:{epic.GAME}:4:60000', 'end')
        rows = self.run_dm('epicready:1', 'start', 'cdntest:1', 'cdnwait:1', 'cdnpick:1:1', 'cdnview:1', 'end')
        tested = self.find(rows, 'cdnview')
        self.assertEqual(tested['winner'], epic.CDN_B)
        self.assertGreater(tested['hosts'][epic.CDN_B], tested['hosts'][epic.CDN_A])
        host = self.find(rows, 'cdnview', 1)['manual']
        self.assertEqual(host, epic.CDN_A)
        srv.old = [self.v1]
        srv.builds['Sugar'] = self.v2
        srv.cdn_faults = [(epic.CDN_A, '/Builds/Org/o-test/Sugar/default/Chunks', 503)] * 32
        before = len(srv.requests)
        rows = self.run_dm('epicready:1', 'start', 'cdnview:1', f'update:{epic.GAME}', f'wait:{epic.GAME}:4:60000', 'end')
        self.assertEqual(self.find(rows, 'cdnview')['manual'], epic.CDN_A)
        self.assertTrue(any('/Chunks' in path and h == epic.CDN_A for h, _, path, _, _ in srv.requests[before:]))
        self.assertTrue(any('/Chunks' in path and h == epic.CDN_B for h, _, path, _, _ in srv.requests[before:]))
        self.assertEqual(self.find(rows, 'wait')['state'], epic.DONE)


class GogServerChoice(gog.GogInstallTests):
    def test_secure_link_measurements_expose_only_hostnames(self):
        srv = self.server()
        self.run_dm('gogready:1', 'start', f'install:{gog.GAME}:1', f'wait:{gog.GAME}:4:60000', 'end')
        rows = self.run_dm('gogready:1', 'start', 'cdntest:2', 'cdnwait:2', 'end')
        hosts = self.find(rows, 'cdnview')['hosts']
        self.assertEqual(set(hosts), {gog.CDN_A, gog.CDN_B})
        self.assertTrue(all(speed > 0 for speed in hosts.values()))
        self.assertTrue(any('/token=' in path for _, path, _, _ in srv.probes))


class EpicTestBounds(epic.EpicInstallTests):
    def test_installed_current_package_is_measured_without_a_manifest_download(self):
        # F8: Test servers reads the stored manifest of an installed, current package instead of downloading it.
        srv = self.server(self.v1, self.dlc1)
        self.run_dm('epicready:1', 'start', f'install:{epic.GAME}:1', f'wait:{epic.GAME}:4:60000', 'end')
        before = len(srv.requests)
        rows = self.run_dm('epicready:1', 'start', 'cdntest:1', 'cdnwait:1', 'end')
        hosts = self.find(rows, 'cdnview')['hosts']
        self.assertTrue(any(speed > 0 for speed in hosts.values()), hosts)
        self.assertEqual([p for _, _, p, _, _ in srv.requests[before:] if p.endswith('.manifest')], [])


def load_tests(loader, tests, pattern):
    return unittest.TestSuite(cls(name) for cls in (ProbeTests, SteamServerChoice, EpicServerChoice, EpicTestBounds, GogServerChoice)
                              for name in cls.__dict__ if name.startswith('test_'))
