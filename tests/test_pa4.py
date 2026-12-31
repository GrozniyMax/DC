import os
import re
import subprocess
import tempfile
from collections import Counter
from pathlib import Path

APP = '/app/pa4'


def run_case(n, mutex, probe=False):
    env = os.environ.copy()
    if probe:
        env['LD_PRELOAD'] = '/app/tests/print_probe.so'
    with tempfile.TemporaryDirectory() as cwd:
        args = [APP, '-p', str(n)] + (['--mutexl'] if mutex else [])
        result = subprocess.run(args, cwd=cwd, env=env, capture_output=True,
                                text=True, timeout=45)
        assert result.returncode == 0, (args, result.returncode, result.stderr)
        events = Path(cwd, 'events.log').read_text()
        lines = events.splitlines(keepends=True)
        assert len(lines) == 4 * n, events
        if probe:
            assert not result.stderr, result.stderr
            output = result.stdout
            for line in lines:
                assert line in output, (line, output)
                output = output.replace(line, '', 1)
        else:
            assert Counter(result.stdout.splitlines(keepends=True)) == Counter(lines)
            output = result.stderr
        operations = re.findall(
            r'process (\d+) is doing (\d+) iteration out of (\d+)\n', output)
        if mutex or n == 1:
            assert len(operations) == 5 * n * (n + 1) // 2, (args, output)
            assert ''.join(f'process {pid} is doing {k} iteration out of {total}\n'
                           for pid, k, total in operations) == output
            for pid in range(1, n + 1):
                assert [(int(k), int(total)) for p, k, total in operations
                        if int(p) == pid] == [(k, pid * 5)
                                             for k in range(1, pid * 5 + 1)]
        for pid in range(1, n + 1):
            own = [line for line in lines
                   if re.match(rf'\d+: process {pid} ', line)]
            assert len(own) == 4, own
            for line, marker in zip(own, ('has STARTED', 'received all STARTED',
                                          'has DONE', 'received all DONE')):
                assert marker in line, own
            times = [int(line.split(':', 1)[0]) for line in own]
            assert times == sorted(times), own
        pipes = Path(cwd, 'pipes.log').read_text().splitlines()
        assert len(pipes) == n + 1
        for line in pipes:
            read, write = line.split('read fds:')[1].split('; write fds:')
            assert len(read.split()) == n
            assert len(write.split()) == n


checks = 0
for n in (1, 2, 3, 5, 9, 10):
    for mutex in (False, True):
        run_case(n, mutex)
        checks += 1
for _ in range(5):
    for n in (2, 5, 10):
        run_case(n, True, True)
        checks += 1
for args in ([], ['-p'], ['-p', '0'], ['-p', '11'], ['-p', '-1'],
             ['-p', '2x'], ['-p', ''], ['-p', '99999999999999999999999999'],
             ['-p', '2', '--unknown'], ['-p', '2', '-p', '3'],
             ['-p', '2', '--mutexl', '--mutexl']):
    result = subprocess.run([APP] + args, capture_output=True, timeout=5)
    assert result.returncode != 0 and not result.stderr, args
    checks += 1
result = subprocess.run([APP, '--mutexl', '-p', '1'], capture_output=True, timeout=10)
assert result.returncode == 0 and len(result.stderr.splitlines()) == 5
checks += 1
print(f'PASS: {checks} cases, including 15 overlap checks with delayed print()')
