#!/usr/bin/env python3
"""
Regression tests for the watchdog: do its events happen at the configured
intervals?

A fixture script logs every barrier and every periodic instruction callback,
the only moments at which the watchdog can act, next to the events it raised.
The expected events are recomputed here from the former: one at the first check
at or after each multiple of the interval, a single one if a check jumps over
several multiples.  That also covers drift, because the multiples are absolute.

Usage:
  python3 testing/test_watchdog.py                  # all cases
  python3 testing/test_watchdog.py --case time      # one case
  python3 testing/test_watchdog.py --build-dir build/x86-sde-debug
"""

import argparse
import pathlib
import re
import subprocess
import sys
import tempfile
import time
from typing import NamedTuple

from common.failfast import FailFast, add_argument as add_failfast
from common.runlog import RunLog

HERE = pathlib.Path(__file__).resolve().parent
SNIPER_ROOT = HERE.parent
FIXTURE = HERE / 'scripts' / 'watchdog-log.py'
TIMEOUT_S = 600
FS_PER_NS = 10**6
QUANTUM_NS = 100
INS_GLOBAL = 10000
INS_PER_CORE = 1000
# A basic block is counted whole, so a core reports slightly after its period.
BLOCK_SLACK = 500


class Case(NamedTuple):
    name: str
    time_ns: int = 0
    instructions: int = 0
    cores: int = 1
    error: str | None = None        # text the run must abort with
    extra: tuple[str, ...] = ()     # further configuration settings


CASES = [
    Case('disabled'),
    Case('time', time_ns=10000),
    Case('time-quantum', time_ns=QUANTUM_NS),
    Case('time-not-multiple', time_ns=1050),
    Case('instructions', instructions=50000),
    Case('instructions-minimum', instructions=INS_GLOBAL),
    Case('instructions-not-multiple', instructions=25000),
    Case('both', time_ns=7000, instructions=30000),
    Case('multicore', time_ns=5000, instructions=50000, cores=8),
    Case('time-too-short', time_ns=QUANTUM_NS - 1, error='watchdog/interval_time'),
    Case('instructions-too-short', instructions=INS_GLOBAL - 1,
         error='watchdog/interval_instructions'),
    Case('time-negative', time_ns=-1, error='watchdog/interval_time'),
    Case('instructions-negative', instructions=-1, error='watchdog/interval_instructions'),
    Case('time-overflow', time_ns=2**62, error='watchdog/interval_time'),
    Case('time-without-barrier', time_ns=10000, error='watchdog/interval_time',
         extra=('clock_skew_minimization/scheme=none',)),
]


def expected_events(checks: list[int], interval: int) -> list[int]:
    """The checks that are the first at or after some multiple of interval."""
    events, periods = [], 0
    for now in checks:
        if now // interval > periods:
            periods = now // interval
            events.append(now)
    return events


def check_time(log: dict[str, list[int]], interval_ns: int) -> str | None:
    expected = expected_events(log['B'], interval_ns * FS_PER_NS)
    if len(expected) < 5:
        return f'workload too short: only {len(expected)} time events expected'
    if log['T'] != expected:
        return (f'time events differ: {len(log["T"])} raised, {len(expected)} expected; '
                f'first raised {log["T"][:5]}, first expected {expected[:5]}')
    return None


def check_instructions(log: dict[str, list[int]], interval: int, cores: int) -> str | None:
    if cores == 1:
        # The reported and the executed counts are the same: exact comparison
        expected = expected_events(log['I'], interval)
        if len(expected) < 5:
            return f'workload too short: only {len(expected)} instruction events expected'
        return None if log['N'] == expected else (
            f'instruction events differ: {len(log["N"])} raised, {len(expected)} expected; '
            f'first raised {log["N"][:5]}, first expected {expected[:5]}')
    # Each core can hold back up to INS_PER_CORE instructions from the report
    # that triggers the check, so an event is late by a bounded amount.
    lateness = INS_GLOBAL + cores * (INS_PER_CORE + BLOCK_SLACK)
    for i, icount in enumerate(log['N'], 1):
        if not 0 <= icount - i * interval <= lateness:
            return (f'instruction event {i} at {icount}, expected within '
                    f'[{i * interval}, {i * interval + lateness}]')
    reported = log['I'][-1] // interval
    if len(log['N']) < max(reported, 5):
        return f'{len(log["N"])} instruction events raised, expected at least {max(reported, 5)}'
    return None


def check_run(case: Case, path: pathlib.Path) -> str | None:
    log: dict[str, list[int]] = {kind: [] for kind in 'BITN'}
    for line in path.read_text().splitlines():
        kind, value = line.split()
        log[kind].append(int(value))
    if not log['B'] or not log['I']:
        return 'the fixture recorded no periodic callbacks'
    for kind, interval in (('T', case.time_ns), ('N', case.instructions)):
        if not interval and log[kind]:
            return f'{len(log[kind])} {kind} events raised by a disabled watchdog'
    if case.time_ns and (reason := check_time(log, case.time_ns)):
        return reason
    if case.instructions and (reason := check_instructions(log, case.instructions, case.cores)):
        return reason
    print(f'    {len(log["T"])} time and {len(log["N"])} instruction events, as expected')
    return None


def run_case(case: Case, app: pathlib.Path, workdir: pathlib.Path,
             extra_args: list[str]) -> str | None:
    """Run one case; return None if it passed, or the reason it failed."""
    workdir.mkdir()
    settings = [f'clock_skew_minimization/barrier/quantum={QUANTUM_NS}',
                f'core/hook_periodic_ins/ins_global={INS_GLOBAL}',
                f'core/hook_periodic_ins/ins_per_core={INS_PER_CORE}',
                'scheduler/type=pinned', *case.extra]
    if case.time_ns:
        settings.append(f'watchdog/interval_time={case.time_ns}')
    if case.instructions:
        settings.append(f'watchdog/interval_instructions={case.instructions}')
    out = workdir / 'out'
    cmd = [str(SNIPER_ROOT / 'run-sniper'), '-d', str(out), '-n', str(case.cores),
           '-c', 'gainestown', '-s', str(FIXTURE), *extra_args]
    for setting in settings:
        cmd += ['-g', f'--{setting}']
    cmd += ['--', str(app)]
    try:
        proc = subprocess.run(cmd, cwd=workdir, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
    except subprocess.TimeoutExpired:
        return f'timed out after {TIMEOUT_S}s'
    (workdir / 'run.log').write_text(proc.stdout)

    if case.error:
        if proc.returncode == 0:
            return 'the run completed, but it had to abort'
        # Only the simulator's own message counts, not the echoed command line
        if not re.search(r'ERROR.*' + re.escape(case.error), proc.stdout):
            return f'aborted without an error about {case.error}:\n{proc.stdout[-2000:]}'
        return None
    if proc.returncode != 0:
        return f'exit code {proc.returncode}:\n{proc.stdout[-2000:]}'
    # run-sniper sorts the output files into subdirectories when it finishes
    logs = list(out.rglob('watchdog.log'))
    if len(logs) != 1:
        return f'expected one watchdog.log under {out}, found {len(logs)}'
    return check_run(case, logs[0])


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=[c.name for c in CASES], help='run a single case')
    ap.add_argument('--build-dir', type=pathlib.Path,
                    help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    cases = [c for c in CASES if args.case in (None, c.name)]
    extra_args = [f'--build-dir={args.build_dir.resolve()}'] if args.build_dir else []
    log = RunLog('watchdog')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-watchdog-',
                                     delete=not args.failfast) as tmp:
        app = pathlib.Path(tmp) / 'threaded'
        subprocess.run(['gcc', '-O1', '-pthread', '-o', str(app),
                        str(HERE / 'apps' / 'threaded.c')], check=True)
        try:
            for i, case in enumerate(cases, 1):
                started = time.time()
                reason = run_case(case, app, pathlib.Path(tmp) / case.name, extra_args)
                status = 'PASS' if reason is None else 'FAIL'
                log.record(case.name, time.time() - started, status)
                print(f'[{i}/{len(cases)}] {status} {case.name}'
                      + (f': {reason}' if reason else ''), flush=True)
                if reason:
                    failures += 1
                    if args.failfast:
                        raise FailFast(case.name)
        except FailFast:
            print(f'FAILFAST: work directory kept in {tmp}')
        finally:
            log.finish()
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
