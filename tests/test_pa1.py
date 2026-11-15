import collections
import os
from pathlib import Path
import re
import signal
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'src' if (ROOT / 'src').is_dir() else ROOT
TIMEOUT = 10


class PA1Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build_dir = tempfile.TemporaryDirectory(prefix='pa1-build-')
        cls.addClassCleanup(cls.build_dir.cleanup)
        cls.binaries = Path(cls.build_dir.name)
        flags = ['clang', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pedantic',
                 '-I' + str(SOURCE / 'starter'), '-I' + str(SOURCE / 'lab')]
        ipc = str(SOURCE / 'lab/ipc.c')
        driver = str(SOURCE / 'lab/pa1.c')
        builds = {
            'pa1': [ipc, driver],
            'probe': [ipc, driver, str(ROOT / 'tests/probe.c'),
                      '-Wl,--wrap=fopen,--wrap=fork,--wrap=receive,--wrap=waitpid'],
            'ipc': [ipc, str(ROOT / 'tests/test_ipc.c'), '-Wl,--wrap=read,--wrap=write'],
        }
        for name, inputs in builds.items():
            result = subprocess.run(flags + inputs + ['-o', str(cls.binaries / name)],
                                    capture_output=True, text=True, timeout=30)
            if result.returncode != 0 or result.stderr:
                raise AssertionError(f'{name} build failed:\n{result.stderr}')

    def setUp(self):
        self.work_dir = tempfile.TemporaryDirectory(prefix='pa1-run-')
        self.addCleanup(self.work_dir.cleanup)
        self.work = Path(self.work_dir.name)

    def run_program(self, binary='pa1', args=('-p', '3'), mode=None, cwd=None):
        env = dict(os.environ)
        env.pop('DC_TEST_MODE', None)
        if mode:
            env['DC_TEST_MODE'] = mode
        process = subprocess.Popen([str(self.binaries / binary), *args], cwd=cwd or self.work,
                                   env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                   text=True, start_new_session=True)
        try:
            stdout, stderr = process.communicate(timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate()
            self.fail(f'{binary} {args} mode={mode}: timeout')
        finally:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        self.assertEqual(stderr, '', (binary, args, mode, stderr))
        return process.pid, process.returncode, stdout

    def check_output(self, count, parent_pid, stdout):
        events = (self.work / 'events.log').read_text().splitlines()
        self.assertEqual(len(events), 4 * count)
        self.assertCountEqual(events, stdout.splitlines())
        ids = {parent_pid: 0}
        started_positions, done_positions = [], []
        all_started_positions, all_done_positions = [], []
        for child in range(1, count + 1):
            own = [(index, line) for index, line in enumerate(events)
                   if line.startswith(f'Process {child} ')]
            self.assertEqual(len(own), 4, own)
            started = re.fullmatch(rf'Process {child} \(pid\s+(\d+), parent\s+(\d+)\) has STARTED', own[0][1])
            self.assertIsNotNone(started, own)
            pid, ppid = map(int, started.groups())
            self.assertNotIn(pid, ids)
            self.assertEqual(ppid, parent_pid)
            ids[pid] = child
            self.assertEqual(own[1][1], f'Process {child} received all STARTED messages')
            self.assertEqual(own[2][1], f'Process {child} has DONE its work')
            self.assertEqual(own[3][1], f'Process {child} received all DONE messages')
            started_positions.append(own[0][0])
            all_started_positions.append(own[1][0])
            done_positions.append(own[2][0])
            all_done_positions.append(own[3][0])
        self.assertLess(max(started_positions), min(all_started_positions))
        self.assertLess(max(done_positions), min(all_done_positions))
        pipes = {}
        for line in (self.work / 'pipes.log').read_text().splitlines():
            match = re.fullmatch(r'Process (\d+): read fds:(.*); write fds:(.*)', line)
            self.assertIsNotNone(match, line)
            child = int(match[1])
            self.assertNotIn(child, pipes)
            reads = sorted(map(int, match[2].split()))
            writes = sorted(map(int, match[3].split()))
            self.assertEqual(len(reads), count if child == 0 else count - 1, line)
            self.assertEqual(len(writes), 0 if child == 0 else count, line)
            self.assertEqual(len(set(reads + writes)), len(reads + writes), line)
            pipes[child] = reads, writes
        self.assertEqual(set(pipes), set(range(count + 1)))
        return events, pipes, ids

    def check_reaped(self):
        spawned_path, reaped_path = self.work / 'spawned.log', self.work / 'reaped.log'
        spawned = spawned_path.read_text().splitlines() if spawned_path.exists() else []
        reaped = reaped_path.read_text().splitlines() if reaped_path.exists() else []
        self.assertEqual(collections.Counter(spawned), collections.Counter(reaped))
        for path in (spawned_path, reaped_path):
            path.unlink(missing_ok=True)

    def test_normal_runs(self):
        for count in range(1, 11):
            for repeat in range(3):
                with self.subTest(count=count, repeat=repeat):
                    pid, rc, stdout = self.run_program(args=('-p', str(count)))
                    self.assertEqual(rc, 0)
                    self.check_output(count, pid, stdout)

    def test_actual_topology_and_messages(self):
        for count in (1, 3, 10):
            with self.subTest(count=count):
                for name in ('fd-trace.log', 'packets.log'):
                    (self.work / name).unlink(missing_ok=True)
                pid, rc, stdout = self.run_program('probe', ('-p', str(count)), 'trace')
                self.assertEqual(rc, 0)
                events, logged, ids = self.check_output(count, pid, stdout)
                actual, readers, writers = {}, {}, {}
                for line in (self.work / 'fd-trace.log').read_text().splitlines():
                    process, reads, writes = line.split(';')
                    child = ids[int(process)]
                    self.assertNotIn(child, actual)
                    directions = []
                    for field, endpoints in ((reads, readers), (writes, writers)):
                        fds = []
                        for entry in field.split():
                            fd, inode = map(int, entry.split(':'))
                            self.assertNotIn(inode, endpoints)
                            endpoints[inode] = child
                            fds.append(fd)
                        directions.append(sorted(fds))
                    actual[child] = tuple(directions)
                self.assertEqual(actual, logged)
                self.assertEqual(set(readers), set(writers))
                self.assertEqual(len(writers), count * count)
                edges = collections.Counter((sender, readers[inode]) for inode, sender in writers.items())
                expected_edges = {(sender, receiver) for sender in range(1, count + 1)
                                  for receiver in range(count + 1) if receiver != sender}
                self.assertEqual(edges, collections.Counter(expected_edges))
                payloads = {}
                for event in events:
                    child = int(event.split()[1])
                    if 'has STARTED' in event:
                        payloads[child, 0] = (event + '\n').encode()
                    elif 'has DONE' in event:
                        payloads[child, 1] = (event + '\n').encode()
                packets = collections.Counter()
                for line in (self.work / 'packets.log').read_text().splitlines():
                    receiver, sender, kind, magic, clock, payload = line.split()
                    receiver, sender, kind, magic, clock = map(int, (receiver, sender, kind, magic, clock))
                    self.assertEqual(magic, 0xAFAF)
                    self.assertEqual(clock, 0)
                    self.assertIn((sender, kind), payloads)
                    self.assertEqual(bytes.fromhex(payload), payloads[sender, kind])
                    packets[sender, receiver, kind] += 1
                expected_packets = {(sender, receiver, kind) for sender, receiver in expected_edges for kind in (0, 1)}
                self.assertEqual(packets, collections.Counter(expected_packets))
                self.check_reaped()

    def test_failures(self):
        modes = ('event-reset', 'pipe-reset', 'event-append-child', 'pipe-append-child',
                 'event-append-parent', 'pipe-append-parent', 'child-exit', 'child-signal',
                 'wait-error', 'fork-error')
        for mode in modes:
            with self.subTest(mode=mode):
                _, rc, _ = self.run_program('probe', mode=mode)
                self.assertEqual(rc, 1)
                self.check_reaped()

    def test_interrupted_wait(self):
        pid, rc, stdout = self.run_program('probe', mode='wait-eintr')
        self.assertEqual(rc, 0)
        self.check_output(3, pid, stdout)
        self.check_reaped()

    def test_unwritable_logs(self):
        _, rc, _ = self.run_program(cwd='/proc')
        self.assertEqual(rc, 1)

    def test_invalid_arguments(self):
        cases = ((), ('-p',), ('-p', '0'), ('-p', '-1'), ('-p', '11'), ('-p', 'abc'))
        for args in cases:
            with self.subTest(args=args):
                _, rc, _ = self.run_program(args=args)
                self.assertNotEqual(rc, 0)

    def test_logs_are_reset(self):
        for name in ('events.log', 'pipes.log'):
            (self.work / name).write_text('stale data\n')
        pid, rc, stdout = self.run_program(args=('-p', '2'))
        self.assertEqual(rc, 0)
        self.check_output(2, pid, stdout)

    def test_ipc(self):
        _, rc, stdout = self.run_program('ipc', args=())
        self.assertEqual(rc, 0, stdout)
        self.assertIn('passed', stdout)


if __name__ == '__main__':
    unittest.main(verbosity=2)
