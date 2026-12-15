"""Host proof of the PSDS guest OS service layer.

Builds tests/runtime/ against the shipping runtime/ sources and runs the
C++ suite. The binary prints one line per test; these tests pin the pass
count and the required behaviors: the service dispatch table with defined
errors for unknown services and commands, MMIO handlers for LCD / GPU
framebuffer / HID shared page / timer, the SVC table with fake threads and
thread-safe request queues, and the syscall trace log in the shared CPU
trace format.
"""

import subprocess
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAKE = ['make', '-C', str(HERE), '-f', 'Makefile.runtime']

EXPECTED_TESTS = 70

REQUIRED_TESTS = [
    'formats one canonical line',
    'cpu and svc lines share one envelope',
    'header packing matches the published command headers',
    'rejects a bad guest pointer before dispatch',
    'normalizes safe relative paths',
    'open read write seek round trip',
    'partial reads report fewer bytes at EOF',
    'unmapped access reports failure without crashing',
    'LCD fill color and backlight fields',
    'SetBufferSwap drives the GPU framebuffer registers',
    'HID pad reports fill the shared page ring',
    'timers follow the virtual clock and reload on overflow',
    'unknown service names and commands return defined errors',
    'the command table records response states per command',
    'APT startup flow: lock, initialize, enable, finalize',
    'APT sleep and wake deliver parameters to the guest',
    'GSP SetBufferSwap flips through the MMIO map',
    'HID GetIPCHandles hands out the shared page and events',
    'FS open/read/write/seek/close through IPC on an in-memory mount',
    'GTS/PTM time, battery and shell state',
    'SOC sockets talk over the in-memory loopback',
    'create_thread validates priority and hands out handles',
    'ExitThread marks the thread exited and wakes joiners',
    'SleepThread parks until the virtual clock advances',
    'oneshot events wake one wait and clear themselves',
    'mutexes track their owner',
    'WaitSynchronizationN returns the lowest signaled index',
    'ConnectToPort and SendSyncRequest route through the SVC table',
    'the request queue serves producers and consumers on host threads',
    'concurrent service calls all get their own replies',
    'trace lines from concurrent threads stay well-formed',
]


class RuntimeNativeTests(unittest.TestCase):
    output = ''
    returncode = -1

    @classmethod
    def setUpClass(cls):
        build = subprocess.run(MAKE, capture_output=True, text=True)
        if build.returncode != 0:
            raise AssertionError(f'runtime build failed:\n{build.stdout}\n{build.stderr}')
        binary = (HERE / '..' / '..' / 'build' / 'host' / 'runtime-tests').resolve()
        run = subprocess.run([str(binary)], capture_output=True, text=True)
        cls.output = run.stdout + run.stderr
        cls.returncode = run.returncode

    def test_suite_passes(self):
        self.assertEqual(self.returncode, 0, self.output)

    def test_reports_the_expected_test_count(self):
        self.assertIn(f'# all {EXPECTED_TESTS} tests passed', self.output)

    def test_covers_the_required_behaviors(self):
        for name in REQUIRED_TESTS:
            with self.subTest(name=name):
                self.assertIn(f'- {name}\n', self.output)


if __name__ == '__main__':
    unittest.main()
