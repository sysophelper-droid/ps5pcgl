"""Exercise checked paths with PFS-style zero link counts on regular files."""
import errno
import unittest
from tests import test_lan_ftp, test_lan_web

FLAGS = ('-DLAN_FS_TEST_PATHS=1', '-include', str(test_lan_web.ROOT / 'tests/lan_fs_faults.h'))


def load_tests(loader, tests, pattern):
    class ConsoleWeb(test_lan_web.LanWebTests):
        fs_flags = FLAGS
        accepts_zero_links = True

        def filesystem(self):
            srv = test_lan_web.Server(self.exe)
            self.addCleanup(srv.abort)
            srv.cmd('roots', self.data, self.mnt)
            srv.cmd('paths', self.private, self.local)
            return srv

        def test_zero_links_on_staging_publication_and_listing(self):
            srv = self.filesystem()
            self.assertEqual(srv.cmd('create', 'ok'), {'errno': 0, 'published': 1})
            self.assertTrue((self.local / 'game').is_file())
            self.finish(srv)

        def test_failed_exclusive_create_only_removes_its_own_file(self):
            srv = self.filesystem()
            self.assertEqual(srv.cmd('create', 'fail')['errno'], errno.ESTALE)
            self.assertFalse((self.local / 'part').exists())
            self.assertEqual(srv.cmd('create', 'swap')['errno'], errno.ESTALE)
            self.assertTrue((self.local / 'part').is_file())
            self.finish(srv)

        def test_probe_directory_open_and_read_errors(self):
            srv = self.filesystem()
            for fault, error in [('open', errno.EMFILE), ('read', errno.EIO)]:
                srv.cmd('fail-dir', fault)
                result = srv.cmd('probe', 0)
                self.assertEqual((result['104'], result['105'], result['115']), (0, error, error))
            self.finish(srv)

    class ConsoleFtp(test_lan_ftp.LanFtpTests):
        fs_flags = FLAGS

    for case in (ConsoleWeb, ConsoleFtp):
        tests.addTests(loader.loadTestsFromTestCase(case))
    return tests
