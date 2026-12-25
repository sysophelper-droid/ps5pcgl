"""Exercise the PS5 checked-path backend on the same real sockets as the host backend."""
import unittest
from tests import test_lan_ftp, test_lan_web


def load_tests(loader, tests, pattern):
    class ConsoleWeb(test_lan_web.LanWebTests):
        fs_flags = ('-DLAN_FS_TEST_PATHS=1',)

    class ConsoleFtp(test_lan_ftp.LanFtpTests):
        fs_flags = ('-DLAN_FS_TEST_PATHS=1',)

    for case in (ConsoleWeb, ConsoleFtp):
        tests.addTests(loader.loadTestsFromTestCase(case))
    return tests
