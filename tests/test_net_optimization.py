"""O17 and O4 through production TLS and HTTP framing over inherited socket pairs."""
from email.utils import formatdate
import json
import os
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zlib

from tests.gog_fake import make_certs, read_request, trust_source
from tests.test_epic_install import Build

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'scripts'))
import network_deps

WAIT_FOR_CLOSE = object()
CATALOG = 'catalog-public-service-prod06.ol.epicgames.com'
GOG_HOSTS = ['gog-cdn-fastly.gog.com', 'cdn.gog.com']

def response(body=b'', status=200, fields=()):
    return (f'HTTP/1.1 {status} Test\r\nContent-Length: {len(body)}\r\n'
            + ''.join(field + '\r\n' for field in fields) + '\r\n').encode() + body


class NetworkOptimizationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        work = Path(cls.temp.name)
        make_certs(work, ['one.example', 'two.example', CATALOG, *GOG_HOSTS])
        trust = work / 'trust.c'
        trust.write_text(trust_source(work))
        cls.cert, cls.key = work / 'leaf.pem', work / 'leaf.key'
        source, archive = network_deps.build(host=True)
        cls.exe = work / 'net_optimization'
        modules = ['steam_transport.c', 'steam_cdn.c', 'steam_crypto.c', 'steam_lzma.c', 'steam_zstd.c',
                   'steam_inflate.c', 'steam_wire.c', 'memory_budget.c', 'tls_platform.c', 'epic_install.c',
                   'epic_manifest.c', 'epic_chunk.c', 'epic_store.c', 'install_store.c', 'storage_targets.c',
                   'app_paths.c', 'private_store.c', 'settings_store.c', 'settings_platform.c', 'contract_json.c',
                   'i18n.c', 'i18n_plural.c', 'gog_cdn.c', 'gog_json.c', 'steam_manifest.c',
                   'epic_library.c', 'html_text.c', 'gog_install.c', 'gog_manifest.c', 'gog_auth.c', 'gog_library.c', 'session_store.c', 'gog_task.c', 'gog_launch.c']
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=undefined', '-pthread',
                        '-DSTEAM_TRANSPORT_TEST=1', '-I', str(ROOT / 'src'), '-I', str(source / 'include'),
                        '-DMBEDTLS_CONFIG_FILE="tls_config.h"', str(trust), str(ROOT / 'tests/net_optimization_harness.c'),
                        *(str(ROOT / 'src' / name) for name in modules), str(archive), '-o', str(cls.exe)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def run_peers(self, scripts, *ops, allow_bad_certificate=False, request_times=None):
        """One sequence of responses per connection. None drops the socket after reading its request."""
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        ctx.load_cert_chain(self.cert, self.key)
        records, errors, peers, threads = [[] for _ in scripts], [], [], []
        names = {}
        ctx.sni_callback = lambda tls, name, _: names.__setitem__(tls, name)

        def server(index, peer, replies):
            try:
                with peer, ctx.wrap_socket(peer, server_side=True) as tls:
                    for reply in replies:
                        if reply is WAIT_FOR_CLOSE:
                            try:
                                self.assertEqual(tls.recv(1), b'')
                            except (BrokenPipeError, ConnectionResetError):
                                pass
                            return
                        raw = read_request(tls)
                        if request_times is not None:
                            request_times.append(time.monotonic())
                        self.assertIn(b'Connection: keep-alive\r\n', raw)
                        self.assertIn(('Host: ' + names[tls] + '\r\n').encode(), raw)
                        if names[tls] == CATALOG:
                            self.assertIn(b'Authorization: bearer fixture-token\r\n', raw)
                        records[index].append(names[tls])
                        if reply is None:
                            return
                        tls.sendall(reply)
            except ssl.SSLError as error:
                if not allow_bad_certificate:
                    errors.append(error)
            except Exception as error:
                errors.append(error)

        for i, replies in enumerate(scripts):
            client, peer = socket.socketpair()
            peer.settimeout(8)
            peers.append(client)
            threads.append(threading.Thread(target=server, args=(i, peer, replies), daemon=True))
        for thread in threads:
            thread.start()
        fds = [peer.fileno() for peer in peers]
        try:
            run = subprocess.Popen([str(self.exe), *(f'fd={fd}' for fd in fds), *ops],
                                   pass_fds=fds, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
                                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0', 'UBSAN_OPTIONS': 'halt_on_error=1'})
        finally:
            for peer in peers:
                peer.close()
        stdout, stderr = run.communicate(timeout=15)
        for thread in threads:
            thread.join(9)
            self.assertFalse(thread.is_alive())
        self.assertEqual(run.returncode, 0, stdout + stderr)
        self.assertEqual(errors, [])
        rows = [json.loads(row) for row in stdout.splitlines()]
        self.assertEqual(rows.pop(), {'memory_current': 0})
        return rows, records

    def test_content_length_chunked_trailers_and_second_response_stay_aligned(self):
        chunks = (b'HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n'
                  b'2;part=one\r\nab\r\n3\r\ncde\r\n0\r\nX-Checksum: 1\r\n\r\n')
        rows, peers = self.run_peers([[response(b'first'), chunks, response(b'last')]], *['get=one.example'] * 3)
        self.assertEqual([(r['rc'], r['status'], bytes.fromhex(r['body'])) for r in rows],
                         [(0, 200, b'first'), (0, 200, b'abcde'), (0, 200, b'last')])
        self.assertEqual(peers, [['one.example'] * 3])

    def test_epic_catalog_worker_reuses_tls_across_namespace_batches(self):
        rows, peers = self.run_peers([[response(b'{"game1":{"title":"First"}}'), response(b'{"game2":{"title":"Second"}}')]],
                                     'catalog')
        self.assertEqual(rows, [{'rc': 0, 'metadata': 2, 'connections': 1}])
        self.assertEqual(peers, [[CATALOG, CATALOG]])

    def test_connection_close_token_reconnects(self):
        rows, _ = self.run_peers([[response(b'one', fields=['Connection: keep-alive, CLOSE']), WAIT_FOR_CLOSE], [response(b'two')]],
                                 'get=one.example', 'get=one.example')
        self.assertEqual([r['connections'] for r in rows], [1, 2])

    def test_stale_connection_reopens_once_for_same_get(self):
        rows, records = self.run_peers([[response(b'one'), None], [response(b'two')]], 'get=one.example', 'get=one.example')
        self.assertEqual([r['rc'] for r in rows], [0, 0])
        self.assertEqual(records, [['one.example', 'one.example'], ['one.example']])

    def test_partial_body_is_discarded_and_next_request_reconnects(self):
        short = b'HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nx'
        rows, _ = self.run_peers([[response(b'one'), short], [response(b'last')]], *['get=one.example'] * 3)
        self.assertEqual([(r['rc'], r['connections'], bytes.fromhex(r['body'])) for r in rows],
                         [(0, 1, b'one'), (-1, 1, b''), (0, 2, b'last')])

    def test_different_hosts_keep_independent_connections(self):
        rows, records = self.run_peers([[response(b'one'), response(b'one again')], [response(b'two')]],
                                       'get=one.example', 'get=two.example', 'get=one.example')
        self.assertEqual([r['connections'] for r in rows], [1, 2, 2])
        self.assertEqual(records, [['one.example', 'one.example'], ['two.example']])

    def test_wrong_certificate_hostname_does_not_use_active_connection(self):
        rows, records = self.run_peers([[response()], []], 'get=one.example', 'get=wrong.example', allow_bad_certificate=True)
        self.assertEqual([r['rc'] for r in rows], [0, -3])
        self.assertEqual(records, [['one.example'], []])

    def test_idle_socket_expires(self):
        rows, _ = self.run_peers([[response(), WAIT_FOR_CLOSE], [response()]],
                                 'get=one.example', 'idle', 'clock=16000', 'idle', 'get=one.example')
        self.assertGreater(rows[1]['idle_ms'], 0)
        self.assertEqual(rows[2]['idle_ms'], 0)
        self.assertEqual(rows[3]['connections'], 2)

    def test_ambiguous_or_unbounded_responses_do_not_survive_for_reuse(self):
        fields = [
            (b'Content-Length: 0\r\nTransfer-Encoding: chunked\r\n', -6),
            (b'Content-Length: 0\r\nContent-Length: 0\r\n', -6),
            (b'Content-Length : 0\r\n', -6),
            (b'X-Test: foo\r\n Content-Length: 0\r\n', -6),
            (b'Content-Length: 0\x00junk\r\n', -6),
            (b'X-Large: ' + b'a' * 8192 + b'\r\n', -7),
            (b'Transfer-Encoding: chunked\r\n\r\n0\r\nContent-Length: 4\r\n', -6),
        ]
        for data, expected in fields:
            with self.subTest(field=data[:80]):
                bad = b'HTTP/1.1 200 OK\r\n' + data + b'\r\n'
                rows, _ = self.run_peers([[response(), bad], [response(b'last')]], *['get=one.example'] * 3)
                self.assertEqual([r['rc'] for r in rows], [0, expected, 0])
                self.assertEqual([r['connections'] for r in rows], [1, 1, 2])

    def test_bytes_after_a_framed_response_return_the_body_and_drop_the_socket(self):
        """Review fix: padding or an unsolicited second response ends reuse only; the framed body is returned."""
        for extra in (b'\r\n', b'  \r\n\r\n', b'HTTP/1.1 200 Fake\r\nContent-Length: 4\r\n\r\nfake'):
            with self.subTest(extra=extra[:24]):
                rows, records = self.run_peers([[response(b'one'), response(b'two') + extra], [response(b'last')]],
                                               *['get=one.example'] * 3)
                self.assertEqual([(r['rc'], r['connections'], bytes.fromhex(r['body'])) for r in rows],
                                 [(0, 1, b'one'), (0, 1, b'two'), (0, 2, b'last')])
                self.assertEqual(records, [['one.example'] * 2, ['one.example']])

    def test_retry_after_parser_handles_dates_duplicates_and_overflow(self):
        future = formatdate(time.time() + 90, usegmt=True)
        values = [('2', 2), (None, 0), ('9' * 400, 120), ('-1', 0), ('garbage', 0), ('9' * 400 + 'x', 0),
                  ('0', 1), ('Sun, 06 Nov 1994 08:49:37 GMT', 1), ('Sunday, 06-Nov-94 08:49:37 GMT', 1),
                  ('Sun Nov  6 08:49:37 1994', 1), ('Sun, 31 Feb 1994 08:49:37 GMT', 0),
                  ('2\r\nRetry-After: 3', 0)]
        replies = [response(status=429, fields=[] if v is None else ['Retry-After: ' + v]) for v, _ in values]
        replies.append(response(status=503, fields=['Retry-After: ' + future]))
        rows, _ = self.run_peers([replies], *['cdn'] * len(replies))
        self.assertEqual([r['rc'] for r in rows], [0] * len(replies))
        self.assertEqual([r['retry'] for r in rows[:-1]], [expected for _, expected in values])
        self.assertIn(rows[-1]['retry'], range(84, 91))

    def test_retry_wait_uses_header_and_backoff_and_is_cancelled(self):
        replies = [response(status=429, fields=['Retry-After: 2']), response(status=429),
                   response(status=503, fields=['Retry-After: 99999999999999999999'])]
        rows, _ = self.run_peers([replies], 'wait', 'wait', 'cancel=100', 'wait')
        self.assertEqual([(r['status'], r['retry'], r['wait_rc']) for r in rows], [(429, 2, 0), (429, 0, 0), (503, 120, -2)])
        self.assertGreaterEqual(rows[0]['ms'], 2000)
        self.assertGreaterEqual(rows[1]['ms'], 1000)
        self.assertLess(rows[1]['ms'], 1800)
        self.assertLess(rows[2]['ms'], 800)

    def install_fixture(self, provider):
        work = Path(tempfile.mkdtemp(dir=self.temp.name))
        (work / '.ps5steam').mkdir()
        payload = b'install fixture\n'
        if provider == 'epic':
            build = Build('Fixture', [('game.bin', payload)], exe='')
            (work / 'fixture').write_bytes(build.manifest)
            self.assertEqual(len(build.chunks), 1)
            return work, payload, next(iter(build.chunks.values()))
        encoded = zlib.compress(payload)
        (work / 'fixture').write_bytes(encoded)
        return work, payload, encoded

    def test_epic_and_gog_install_continue_after_throttling(self):
        for provider, status in (('epic', 429), ('gog', 503)):
            with self.subTest(provider=provider):
                work, payload, chunk = self.install_fixture(provider)
                times = []
                rows, records = self.run_peers([[response(status=status, fields=['Retry-After: 1']), response(chunk)]],
                                               f'{provider}={work}', request_times=times)
                self.assertEqual((rows[0]['rc'], rows[0]['chunks']), (0, 1))
                self.assertEqual(rows[0]['throttle_events'], 1)
                self.assertEqual(records, [['one.example', 'one.example']])
                self.assertGreaterEqual(times[1] - times[0], 0.99)
                self.assertEqual((work / 'game.bin').read_bytes(), payload)

    def test_gog_pause_interrupts_wait_before_requesting_the_chunk_again(self):
        work, _, _ = self.install_fixture('gog')
        rows, records = self.run_peers([[response(status=429, fields=['Retry-After: 120']), WAIT_FOR_CLOSE]], f'pause={work}')
        self.assertEqual((rows[0]['rc'], rows[0]['status'], rows[0]['chunks']), (2, 429, 0))
        self.assertLess(rows[0]['ms'], 2000)
        self.assertEqual(records, [['one.example']])

    def test_attempt_limit_is_unchanged_and_final_hint_reaches_queue_result(self):
        work, _, _ = self.install_fixture('epic')
        replies = [response(status=429, fields=['Retry-After: 1'])] * 2
        replies.append(response(status=503, fields=['Retry-After: 120']))
        rows, records = self.run_peers([replies], f'epic={work}')
        self.assertEqual((rows[0]['rc'], rows[0]['retry'], rows[0]['chunks']), (10, 120, 0))
        self.assertEqual(rows[0]['throttle_events'], 2)
        self.assertLess(rows[0]['ms'], 4000)
        self.assertEqual(records, [['one.example'] * 3])

    # ---- review fix: Retry-After describes the server that sent it, not the next mirror ----
    def test_epic_chunk_fails_over_to_another_mirror_without_waiting(self):
        work, payload, chunk = self.install_fixture('epic')
        rows, records = self.run_peers([[response(status=429, fields=['Retry-After: 120'])], [response(chunk)]], f'epic2={work}')
        self.assertEqual((rows[0]['rc'], rows[0]['chunks']), (0, 1))
        self.assertLess(rows[0]['ms'], 2000)
        self.assertEqual(records, [['one.example'], ['two.example']])
        self.assertEqual((work / 'game.bin').read_bytes(), payload)

    def test_epic_chunk_waits_for_the_smallest_hint_once_every_mirror_throttles(self):
        work, payload, chunk = self.install_fixture('epic')
        times = []
        rows, records = self.run_peers([[response(status=429, fields=['Retry-After: 3'])],
                                        [response(status=503, fields=['Retry-After: 1'])], [response(chunk)]],
                                       f'epic2={work}', request_times=times)
        self.assertEqual((rows[0]['rc'], rows[0]['chunks']), (0, 1))
        self.assertEqual(records, [['one.example'], ['two.example'], ['one.example']])
        self.assertLess(times[1] - times[0], 0.9)
        self.assertGreaterEqual(times[2] - times[1], 0.9)
        self.assertLess(times[2] - times[1], 2.5)
        self.assertEqual((work / 'game.bin').read_bytes(), payload)

    def test_epic_manifest_fails_over_at_once_and_keeps_the_final_hint(self):
        work, _, _ = self.install_fixture('epic')
        body = (work / 'fixture').read_bytes()
        rows, records = self.run_peers([[response(status=429, fields=['Retry-After: 120'])], [response(body)],
                                        [response(status=429, fields=['Retry-After: 120'])],
                                        [response(status=503, fields=['Retry-After: 7'])]],
                                       f'manifest={work}', f'manifest={work}')
        self.assertEqual([r['rc'] for r in rows], [0, 10])   # EPIC_INSTALL_E_CDN: every mirror refused
        self.assertEqual(rows[1]['retry'], 7)
        self.assertLess(rows[0]['ms'] + rows[1]['ms'], 2000)
        self.assertEqual(records, [['one.example'], ['two.example'], ['one.example'], ['two.example']])

    def test_gog_depot_manifest_fails_over_between_meta_hosts_at_once(self):
        rows, records = self.run_peers([[response(status=503, fields=['Retry-After: 120'])],
                                        [response(status=429, fields=['Retry-After: 9'])]], 'gogdeps')
        self.assertEqual((rows[0]['status'], rows[0]['retry']), (429, 9))
        self.assertNotEqual(rows[0]['rc'], 0)
        self.assertLess(rows[0]['ms'], 2000)
        self.assertEqual(records, [[GOG_HOSTS[0]], [GOG_HOSTS[1]]])


if __name__ == '__main__':
    unittest.main()
