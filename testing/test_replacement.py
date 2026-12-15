#!/usr/bin/env python3
"""
Regression tests for the replacement policies of DONUTS
(common/crash_consistency/donuts/cache/replacement_policy).

testing/replacement/replacement_harness.cc runs inside the simulator and drives the cache sets. Without
dirty blocks, each policy has to evict what the original one does, and to count the same statistics. With
dirty blocks, it has to follow an independent oracle, never evict a dirty block and commit exactly when
the set reaches its threshold. The simulated application does not run.

Usage:
  python3 testing/test_replacement.py                    # all cases
  python3 testing/test_replacement.py --case dirty-lru   # one case
  python3 testing/test_replacement.py --time             # cost of an insertion, original and DONUTS
  python3 testing/test_replacement.py --build-dir build/x86-sde-debug
"""

import argparse
import os
import pathlib
import subprocess
import sys
import tempfile
import time

from common.failfast import add_argument as add_failfast
from common.runlog import RunLog
from test_epoch import build_harness

SNIPER_ROOT = pathlib.Path(__file__).resolve().parent.parent
HARNESS = SNIPER_ROOT / 'testing' / 'replacement' / 'replacement_harness.cc'
TIMEOUT_S = 1200

POLICIES = ('lru', 'lru_qbs', 'mru', 'nmru', 'nru', 'plru', 'srrip', 'srrip_qbs', 'random', 'round_robin', 'mplru', 'chirp')

CASES = (
    *(f'clean-{policy}' for policy in POLICIES if policy != 'random'),
    *(f'dirty-{policy}' for policy in POLICIES),
    *(f'all-dirty-{policy}' for policy in POLICIES),
    *(f'only-clean-is-newest-{policy}' for policy in POLICIES if not policy.endswith('_qbs')),
    'mplru-policies', 'thesis-figure', 'inserted-after-commit', 'plru-other-half', 'random-draw',
    'round-robin-free-way', 'threshold', 'threshold-default',
)

# Configurations and errors that have to end the simulation, with this message
ERRORS = {
    'error-threshold-zero': 'cache_set_threshold: 0 (expected: more than 0, up to 1)',
    'error-threshold-negative': 'cache_set_threshold: -0.5 (expected: more than 0, up to 1)',
    'error-threshold-large': 'cache_set_threshold: 1.01 (expected: more than 0, up to 1)',
    'error-policy': 'Unknown replacement policy lrur',
    'error-plru-16': 'PLRU not implemented for associativity 16',
    'error-srrip-bits': 'Invalid srrip/bits: 0',
    'error-srrip-ways': 'srrip/bits = 3 needs more than 7 ways',
    'error-qbs-without-controller': 'QBS needs the cache controller',
    'error-without-commit': 'Insertion in set 0, with 8 dirty blocks, without the commit of the epoch',
    'error-all-upgrading': 'all of them are being upgraded',
}


def run(build: pathlib.Path, workdir: pathlib.Path, case: str) -> tuple[int, str, list[str]]:
    """The exit code, the output of the simulator and the lines of the log."""
    log = workdir / f'{case}.log'
    proc = subprocess.run([str(SNIPER_ROOT / 'run-sniper'), '-d', str(workdir / f'out-{case}'), '-n', '1', '-c', 'gainestown',
                           f'--build-dir={build}', '--', '/bin/true'], cwd=workdir, text=True, timeout=TIMEOUT_S,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          env={**os.environ, 'REPLACEMENT_LOG': str(log), 'REPLACEMENT_CASE': case})
    return proc.returncode, proc.stdout, log.read_text().splitlines() if log.exists() else []


def check_error(result: tuple[int, str, list[str]], message: str) -> str | None:
    code, output, lines = result
    if lines:
        return ' '.join(lines)
    if code == 0 or message not in output:
        return f'exit code {code}, without {message!r}:\n{output[-2000:]}'
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=[*CASES, *ERRORS], help='run a single case')
    ap.add_argument('--time', action='store_true', help='measure the cost of an insertion instead')
    ap.add_argument('--build-dir', type=pathlib.Path, default=SNIPER_ROOT / 'build' / 'default',
                    help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    names = [name for name in (*CASES, *ERRORS) if args.case in (None, name)]
    log = RunLog('replacement')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-replacement-', delete=not args.failfast) as tmp:
        work = pathlib.Path(tmp)
        build = build_harness(args.build_dir.resolve(), work, HARNESS)
        if args.time:
            print('\n'.join(line for line in run(build, work, 'time')[2] if line.startswith('TIME')))
            return 0

        # The cases that end normally share one simulation
        started = time.time()
        reasons: dict[str, str | None] = {}
        if normal := [name for name in names if name in CASES]:
            code, output, lines = run(build, work, 'all' if len(normal) > 1 else normal[0])
            if not lines or lines[-1] != 'END':
                print(f'the harness did not finish (exit code {code}):\n{output[-3000:]}')
            for line in lines:
                status, _, rest = line.partition(' ')
                name, _, reason = rest.partition(': ')
                if status in ('PASS', 'FAIL'):
                    reasons[name] = None if status == 'PASS' else reason

        for i, name in enumerate(names, 1):
            if name in ERRORS:
                started = time.time()
                reason = check_error(run(build, work, name), ERRORS[name])
            else:
                reason = reasons.get(name, 'did not run')
            status = 'FAIL' if reason else 'PASS'
            log.record(name, time.time() - started, status)
            started = time.time()
            print(f'[{i}/{len(names)}] {status} {name}' + (f': {reason}' if reason else ''), flush=True)
            failures += reason is not None
            if reason and args.failfast:
                print(f'FAILFAST: work directory kept in {tmp}')
                break
        log.finish()
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
