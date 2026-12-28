"""Aggregated library (item 66, docs/LIBRARY_PROVIDERS.md): library_merge.c joins per-provider parts into one array
ascending by the tagged game id (provider in the top 4 bits), removes duplicates only within a provider, enforces the
Epic (5 000) and total (20 000) limits explicitly, and LibraryIndex selects by a provider mask (platform tabs).
Compared with an independent Python reference; the memory budget returns to zero."""
import ctypes as C
from pathlib import Path
import random
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_library_sort import App  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
STEAM, EPIC, GOG, LOCAL = range(4)
ALL = 0xF


def gid(provider, local):
    return (provider << 28) | local


class Part(C.Structure):
    _fields_ = [('provider', C.c_uint), ('apps', C.POINTER(App)), ('count', C.c_uint32)]


class Stats(C.Structure):
    _fields_ = [('count', C.c_uint32), ('dropped', C.c_uint32), ('duplicates', C.c_uint32), ('counts', C.c_uint32 * 6),
                ('missing_names', C.c_uint32), ('playtime_counts', C.c_uint32 * 3), ('provider_apps', C.c_uint32 * 4),
                ('provider_games', C.c_uint32 * 4), ('mask', C.c_uint)]


class Memory(C.Structure):
    _fields_ = [(n, C.c_uint64) for n in ['current', 'peak', 'allocations', 'rejections']]


class LibraryMergeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        lib = Path(cls.tmp.name) / 'merge.dylib'
        subprocess.run(['/usr/bin/clang', '-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-dynamiclib',
                        '-I', str(ROOT / 'src'), *[str(ROOT / 'src' / n) for n in
                                                   ['library_merge.c', 'library_index.c', 'memory_budget.c', 'library_search.c', 'library_sort.c','i18n.c', 'i18n_plural.c']],
                        '-o', str(lib)], check=True)
        cls.lib = l = C.CDLL(str(lib), use_errno=True)
        l.library_merge.argtypes = [C.POINTER(Part), C.c_uint, C.POINTER(C.POINTER(App)), C.POINTER(C.c_uint32), C.POINTER(Stats)]
        l.library_merge_range.argtypes = [C.POINTER(App), C.c_uint32, C.c_uint, C.POINTER(C.c_uint32)]
        l.library_merge_range.restype = C.c_uint32
        l.library_provider_limit.argtypes = [C.c_uint]
        l.library_provider_limit.restype = C.c_uint32
        l.library_merge_stats.argtypes = [C.POINTER(App), C.c_uint32, C.POINTER(Stats)]
        l.library_index_build.argtypes = [C.POINTER(App), C.c_uint32]
        l.library_index_build.restype = C.c_void_p
        l.library_index_destroy.argtypes = [C.c_void_p]
        l.library_index_select_providers.argtypes = [C.c_void_p, C.c_char_p, C.c_int, C.c_uint, C.c_int]
        l.library_index_select.argtypes = [C.c_void_p, C.c_char_p, C.c_int, C.c_int]
        l.library_index_count.argtypes = [C.c_void_p]
        l.library_index_count.restype = C.c_uint32
        l.library_index_window.argtypes = [C.c_void_p, C.c_uint32, C.c_uint32, C.POINTER(App)]
        l.library_index_window.restype = C.c_uint32
        l.memory_free.argtypes = [C.c_void_p]
        l.memory_stats.argtypes = [C.POINTER(Memory)]

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def tearDown(self):
        m = Memory()
        self.lib.memory_stats(C.byref(m))
        self.assertEqual(m.current, 0)

    @staticmethod
    def apps(provider, locals_, kind=lambda i: 0 if i % 4 else 1, named=True):
        return (App * max(len(locals_), 1))(*[App(gid(provider, n), kind(i), i % 3 == 0, i * 7 if i % 3 == 0 else 0,
                                                   (f'{provider}-{n}' if named or i % 5 else '').encode(), b'game')
                                               for i, n in enumerate(locals_)])

    def merge(self, parts):
        array = (Part * max(len(parts), 1))(*[Part(p, a, n) for p, a, n in parts])
        out, count, stats = C.POINTER(App)(), C.c_uint32(), Stats()
        rc = self.lib.library_merge(array, len(parts), C.byref(out), C.byref(count), C.byref(stats))
        if rc:
            return rc, C.get_errno(), None, stats
        rows = [(out[i].appid, out[i].app_type, out[i].name) for i in range(count.value)]
        self.lib.memory_free(out)
        return rc, 0, rows, stats

    def test_family_filter_retention_and_priority_across_providers(self):
        l=self.lib
        personal=self.apps(STEAM,[20,90],lambda _:0)
        prior=self.apps(STEAM,[10,20,30,40,80,100],lambda _:0)
        for i in [0,1,2,3,5]:prior[i].entitlement=3
        out,count=C.POINTER(App)(),C.c_uint32()
        self.assertEqual(l.library_merge(C.byref(Part(STEAM,personal,2)),1,C.byref(out),C.byref(count),None),0)
        try:
            self.assertEqual(l.library_retain_family(C.byref(out),C.byref(count),prior,len(prior),0,None,0),4)
            self.assertEqual([(a.appid,a.entitlement,a.has_playtime) for a in out[:count.value]],
                             [(10,3,0),(20,0,1),(30,3,0),(40,3,0),(90,0,0),(100,3,0)])
            index=l.library_index_build(out,count)
            try:
                for mask,want in [(ALL,6),(ALL|65536,2),(1|65536,2),(1,6)]:
                    self.assertEqual(l.library_index_select_providers(index,b'',0,mask,0),0)
                    self.assertEqual(l.library_index_count(index),want)
            finally:l.library_index_destroy(index)
        finally:l.memory_free(out)
        allowed=(C.c_uint32*1)(40)
        out,count=C.POINTER(App)(),C.c_uint32()
        try:
            self.assertEqual(l.library_retain_family(C.byref(out),C.byref(count),prior,len(prior),0,allowed,1),1)
            self.assertEqual(out[0].appid,40)
        finally:l.memory_free(out)
        duplicates=self.apps(STEAM,[5,5]);duplicates[0].entitlement=3;duplicates[1].name=b'personal'
        self.assertEqual(self.merge([(STEAM,duplicates,2)])[2][0][2],b'personal')
        full=self.apps(STEAM,range(1,20001));full[0].entitlement=3
        _,_,rows,stats=self.merge([(STEAM,full,20000),(GOG,self.apps(GOG,[5]),1)])
        self.assertEqual((rows[0][0],rows[-1][0],stats.dropped),(2,gid(GOG,5),1))

    def test_parts_in_any_order_become_one_ascending_array_with_contiguous_provider_ranges(self):
        rng = random.Random(66)
        locals_ = {p: sorted(rng.sample(range(1, 50000), n)) for p, n in [(STEAM, 900), (EPIC, 300), (GOG, 40), (LOCAL, 5)]}
        arrays = {p: self.apps(p, v) for p, v in locals_.items()}
        rc, _, rows, stats = self.merge([(LOCAL, arrays[LOCAL], 5), (EPIC, arrays[EPIC], 300), (STEAM, arrays[STEAM], 900), (GOG, arrays[GOG], 40)])
        self.assertEqual(rc, 0)
        expected = [gid(p, n) for p in range(4) for n in locals_[p]]
        self.assertEqual([r[0] for r in rows], expected)
        self.assertEqual((stats.count, stats.dropped, stats.duplicates, stats.mask), (1245, 0, 0, 0xF))
        self.assertEqual(list(stats.provider_apps), [900, 300, 40, 5])
        self.assertEqual(list(stats.provider_games), [sum(1 for i in range(n) if i % 4) for n in (900, 300, 40, 5)])
        self.assertEqual(sum(stats.counts), 1245)
        self.assertEqual(stats.playtime_counts[0] + stats.playtime_counts[2], 1245)
        # Ranges by binary search over the merged array.
        merged = (App * len(rows))(*[App(r[0], r[1], 0, 0, r[2], b'') for r in rows])
        first = C.c_uint32()
        for p, start, n in [(STEAM, 0, 900), (EPIC, 900, 300), (GOG, 1200, 40), (LOCAL, 1240, 5)]:
            self.assertEqual(self.lib.library_merge_range(merged, len(rows), p, C.byref(first)), n)
            self.assertEqual(first.value, start)
        self.assertEqual(self.lib.library_merge_range(merged, len(rows), 4, C.byref(first)), 0)
        self.assertEqual(self.lib.library_merge_range(None, 0, EPIC, C.byref(first)), 0)

    def test_same_game_on_two_platforms_stays_two_entries_duplicates_only_within_a_provider(self):
        steam = self.apps(STEAM, [10, 20, 20, 30])
        epic = self.apps(EPIC, [10, 10, 20])
        rc, _, rows, stats = self.merge([(STEAM, steam, 4), (EPIC, epic, 3)])
        self.assertEqual(rc, 0)
        self.assertEqual([r[0] for r in rows], [10, 20, 30, gid(EPIC, 10), gid(EPIC, 20)])
        self.assertEqual((stats.duplicates, stats.dropped), (2, 0))

    def test_limits_epic_5000_and_total_20000_drop_explicitly_in_provider_order(self):
        self.assertEqual([self.lib.library_provider_limit(p) for p in range(5)], [20000, 5000, 20000, 20000, 0])
        epic = self.apps(EPIC, range(1, 5101), named=False)
        rc, _, rows, stats = self.merge([(EPIC, epic, 5100)])
        self.assertEqual((rc, len(rows), stats.dropped, stats.provider_apps[EPIC]), (0, 5000, 100, 5000))
        self.assertEqual(rows[-1][0], gid(EPIC, 5000))   # lowest ids kept
        steam = self.apps(STEAM, range(1, 19001))
        gog = self.apps(GOG, range(1, 2001))
        rc, _, rows, stats = self.merge([(GOG, gog, 2000), (STEAM, steam, 19000), (EPIC, epic, 5100)])
        self.assertEqual((rc, len(rows), stats.count), (0, 20000, 20000))
        self.assertEqual(list(stats.provider_apps), [19000, 1000, 0, 0])
        self.assertEqual(stats.dropped, 100 + 4000 + 2000)
        self.assertEqual(stats.mask, 0b11)

    def test_local_part_alone_and_with_epic(self):
        # docs/LOCAL_GAMES.md: the "Lokalne" part (local_games_to_apps: games only, no playtime) is a library on its own
        # (no account) and joins Epic's after it; the provider mask selects each platform.
        local = (App * 3)(*[App(gid(LOCAL, n), 0, 0, 0, f'Lokalna {n}'.encode(), b'game') for n in (7, 99, 268435455)])
        rc, _, rows, stats = self.merge([(LOCAL, local, 3)])
        self.assertEqual((rc, [r[0] for r in rows]), (0, [gid(LOCAL, 7), gid(LOCAL, 99), gid(LOCAL, 268435455)]))
        self.assertEqual((stats.mask, list(stats.provider_games), stats.playtime_counts[2]), (1 << LOCAL, [0, 0, 0, 3], 3))
        epic = self.apps(EPIC, [1, 2, 3, 4])
        rc, _, rows, stats = self.merge([(LOCAL, local, 3), (EPIC, epic, 4)])
        self.assertEqual(rc, 0)
        self.assertEqual([r[0] >> 28 for r in rows], [EPIC] * 4 + [LOCAL] * 3)
        self.assertEqual((stats.mask, stats.provider_apps[EPIC], stats.provider_games[LOCAL]), ((1 << EPIC) | (1 << LOCAL), 4, 3))
        merged = (App * len(rows))(*[App(r[0], r[1], 0, 0, r[2], b'') for r in rows])
        index = self.lib.library_index_build(merged, len(rows))
        self.assertTrue(index)
        window = (App * 8)()
        try:
            self.assertEqual(self.lib.library_index_select_providers(index, b'', -1, 1 << LOCAL, 0), 0)
            n = self.lib.library_index_window(index, 0, 8, window)
            self.assertEqual([window[i].name for i in range(n)], [b'Lokalna 7', b'Lokalna 99', b'Lokalna 268435455'])
        finally:
            self.lib.library_index_destroy(index)

    def test_invalid_parts_are_refused_without_output(self):
        steam = self.apps(STEAM, [5, 3])
        self.assertEqual(self.merge([(STEAM, steam, 2)])[:2], (-1, 22))          # descending
        foreign = self.apps(STEAM, [4])
        foreign[0].appid = gid(EPIC, 4)
        self.assertEqual(self.merge([(STEAM, foreign, 1)])[:2], (-1, 22))        # id of another provider
        zero = self.apps(EPIC, [1])
        zero[0].appid = gid(EPIC, 0)
        self.assertEqual(self.merge([(EPIC, zero, 1)])[:2], (-1, 22))            # local number 0
        one = self.apps(GOG, [1])
        self.assertEqual(self.merge([(GOG, one, 1), (GOG, one, 1)])[:2], (-1, 22))  # provider twice
        self.assertEqual(self.merge([(4, one, 1)])[:2], (-1, 22))
        self.assertEqual(self.merge([(EPIC, None, 3)])[:2], (-1, 22))
        out, count = C.POINTER(App)(), C.c_uint32()
        self.assertEqual(self.lib.library_merge(None, 0, C.byref(out), C.byref(count), None), 0)
        self.assertEqual(count.value, 0)
        self.lib.memory_free(out)
        self.assertEqual(self.lib.library_merge(None, 0, None, C.byref(count), None), -1)

    def test_index_selects_by_provider_mask_with_filters_queries_and_sorts(self):
        rng = random.Random(7)
        parts = []
        for p, n in [(STEAM, 4000), (EPIC, 1500), (GOG, 300)]:
            parts.append((p, self.apps(p, sorted(rng.sample(range(1, 100000), n)), kind=lambda i: rng.choice([0, 0, 0, 1, 4])), n))
        array = (Part * 3)(*[Part(p, a, n) for p, a, n in parts])
        out, count = C.POINTER(App)(), C.c_uint32()
        self.assertEqual(self.lib.library_merge(array, 3, C.byref(out), C.byref(count), None), 0)
        index = self.lib.library_index_build(out, count.value)
        self.assertTrue(index)
        rows = [(out[i].appid, out[i].app_type, out[i].name.decode()) for i in range(count.value)]
        window = (App * 6000)()
        try:
            for mask in [ALL, 1 << STEAM, 1 << EPIC, (1 << EPIC) | (1 << GOG), 1 << LOCAL]:
                for flt, query in [(-1, ''), (0, ''), (-2, ''), (0, '1-')]:
                    with self.subTest(mask=mask, filter=flt, query=query):
                        self.assertEqual(self.lib.library_index_select_providers(index, query.encode(), flt, mask, 0), 0)
                        want = [r[0] for r in rows if mask >> (r[0] >> 28) & 1 and (flt == -1 or (r[1] != 0 if flt == -2 else r[1] == flt))
                                and query in r[2]]
                        n = self.lib.library_index_window(index, 0, 6000, window)
                        self.assertEqual(self.lib.library_index_count(index), len(want))
                        self.assertEqual([window[i].appid for i in range(n)], want)   # sort 0 = by id
            # Unknown bits only: refused, the previous selection stays usable.
            self.assertEqual(self.lib.library_index_select_providers(index, b'', -1, 0x30, 0), -1)
            self.assertEqual(self.lib.library_index_select_providers(index, b'', -1, 0, 0), -1)
            self.assertEqual(self.lib.library_index_select(index, b'', -1, 0), 0)
            self.assertEqual(self.lib.library_index_count(index), count.value)
        finally:
            self.lib.library_index_destroy(index)
            self.lib.memory_free(out)


if __name__ == '__main__':
    unittest.main()
