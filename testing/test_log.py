#!/usr/bin/env python3
"""
Regression tests for the log of DONUTS with Logging-on-Read (common/crash_consistency/donuts/log).

  unit         the log row buffer and the barrier on the writes, alone
  records-*    testing/commit/commit_harness.cc, which block gets a record and when, in each protocol
  predictor-*  the cache of regions of the EpochPredictor, on the cache of the simulator
  trace-*      a deterministic trace: the counts of records and flushes, and what they cost in time
  live         a program with four threads
  error-*      configurations that the log does not support must end the simulation

Usage:
  python3 testing/test_log.py                    # all cases
  python3 testing/test_log.py --case trace-costs # one case
  python3 testing/test_log.py --build-dir build/x86-sde-debug
"""

import argparse
import pathlib
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable

from common.failfast import FailFast, add_argument as add_failfast
from common.runlog import RunLog
from test_commit import (COUNT_OFTEN, DONUTS, FFT_DIR, SETS, SMALL, TIMEOUT_S, CheckFailed, Options, Runner, Stats,
                         check, error, harness)

SNIPER_ROOT = pathlib.Path(__file__).resolve().parent.parent
COMMON = SNIPER_ROOT / 'common'

SIZE = 'perf_model/nvm/log_row_buffer/size'
LATENCY = 'perf_model/nvm/log_row_buffer/flush_latency'
MERGING = 'perf_model/dram/write_queue/merging'


def lor(latency: float = 40, size: int = 1024) -> Options:
    return {'perf_model/nvm/log_policy': 'lor', SIZE: size, LATENCY: latency, MERGING: 'false'}


def unit(run: Runner, test: str, sources: list[str]) -> None:
    """Builds testing/log/<test>.cc with the classes that it tests, and runs it."""
    exe = run.workdir / test
    files = [SNIPER_ROOT / 'testing' / 'log' / f'{test}.cc', *(COMMON / path for path in sources)]
    includes = ('misc', 'system', 'performance_model/nvm', 'crash_consistency/donuts/log')
    for cmd in (['g++', '-std=c++23', '-Wall', '-Wextra', '-Werror', '-O1', '-fsanitize=address,undefined',
                 *(f'-I{COMMON / path}' for path in includes), '-o', str(exe), *map(str, files)], [str(exe)]):
        proc = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
        check(proc.returncode == 0, proc.stdout[-2000:])


def case_unit(run: Runner) -> None:
    log = 'crash_consistency/donuts/log'
    unit(run, 'log_row_buffer_test', [f'{log}/log_row_buffer.cc', 'performance_model/nvm/nvm_write_queue.cc'])
    unit(run, 'wave_planner_test', [f'{log}/wave_planner.cc'])
    unit(run, 'epoch_predictor_test', [f'{log}/epoch_predictor.cc'])


def check_counts(stats: Stats) -> None:
    """Every read of the NVM and every first write to a block of an earlier epoch make one record."""
    reads, requests, records = stats['dram.reads'], stats['log.requests'], stats['log.records']
    check(records == reads + requests, f'{records} records, {reads} reads and {requests} requests')
    check(requests > 0, 'no block was modified again in a later epoch')
    check(stats['log.flushes-checkpoint'] > 0, 'no flush at a commit')


def trace_off(run: Runner) -> None:
    stats = run.replay(DONUTS, SETS)
    check(not any(name.startswith('log.') for name in stats), 'statistics of the log without it')


def trace_counts(run: Runner) -> None:
    stats = run.replay(DONUTS, SETS, lor())
    check_counts(stats)
    check(stats['log.flushes-full'] > 0, 'the row buffer never filled up')
    again = run.replay(DONUTS, SETS, lor())
    differ = [name for name in stats if stats[name] != again[name] and not name.startswith('time.')]
    check(not differ, f'not deterministic: {differ[:5]}')


def trace_one_block(run: Runner) -> None:
    """A row buffer of one block is closed by every record."""
    stats = run.replay(DONUTS, SETS, lor(size=64))
    flushes, records = stats['log.flushes-full'], stats['log.records']
    check(flushes == records, f'{flushes} flushes of {records} records')


def trace_costs(run: Runner) -> None:
    """A flush without latency costs no time; the time grows with the latency."""
    base = run.replay(DONUTS, SETS, {MERGING: 'false'})
    free, fast, slow = (run.replay(DONUTS, SETS, lor(latency)) for latency in (0, 40, 10000))
    times = [stats['thread.elapsed_time'] for stats in (base, free, fast, slow)]
    check(times[0] == times[1], f'a log without latency changes the time: {times}')
    check(times[1] <= times[2] < times[3], f'times {times}')
    check(free['log.total-read-delay'] == 0 and free['log.total-write-delay'] == 0, 'delays without latency')
    check(slow['log.total-read-delay'] > 0, 'no read waited for the log bank')
    check(slow['log.total-write-delay'] > 0, 'no write waited for the log')


def trace_order(run: Runner) -> None:
    """A small directory takes modified blocks from the LLC in the middle of an epoch: a write to a block
    whose record is still in the row buffer closes it first."""
    stats = run.replay(DONUTS, SETS, lor(size=65536),
                       {'perf_model/dram_directory/total_entries': 256, 'perf_model/dram_directory/associativity': 8})
    # With so few entries the blocks leave the LLC before a set fills up: no commit, and so no request
    check(stats['log.records'] == stats['dram.reads'] + stats['log.requests'], 'a read of the NVM without its record')
    check(stats['log.flushes-order'] > 0, 'no write arrived for a block with a record in the row buffer')


def live(run: Runner) -> None:
    """Four threads that share the LLC."""
    stats = run.stats(['--', str(FFT_DIR / 'fft'), '-p', '4', '-m', '10'], SMALL, SETS, DONUTS, COUNT_OFTEN, lor(),
                      {'perf_model/l3_cache/cache_size': 16, 'perf_model/l3_cache/cache_set_threshold': 0.5,
                       'epoch/max_interval_time': 10000}, cores=4)
    check_counts(stats)


CASES: dict[str, Callable[[Runner], None]] = {
    'unit': case_unit,
    **{f'records-{protocol}': harness('log', protocol, 1, lor(), {'perf_model/l3_cache/cache_set_threshold': 0.5})
       for protocol in ('msi', 'mesi', 'mesif')},
    'predictor-cache': harness('predictor', 'msi', 1),
    'trace-off': trace_off,
    'trace-counts': trace_counts,
    'trace-one-block': trace_one_block,
    'trace-costs': trace_costs,
    'trace-order': trace_order,
    'live': live,
    'error-no-size': error('perf_model/nvm/log_row_buffer/size', {'perf_model/nvm/log_policy': 'lor', LATENCY: 40, MERGING: 'false'}),
    'error-no-latency': error('perf_model/nvm/log_row_buffer/flush_latency', {'perf_model/nvm/log_policy': 'lor', SIZE: 4096, MERGING: 'false'}),
    'error-small': error('Invalid perf_model/nvm/log_row_buffer/size', lor(size=32)),
    'error-policy': error('Invalid perf_model/nvm/log_policy', {'perf_model/nvm/log_policy': 'low'}),
    'error-merging': error('needs perf_model/dram/write_queue/merging = false', lor(), {MERGING: 'true'}),
    'error-no-queue': error('needs perf_model/dram/write_queue/enabled', lor(), {'perf_model/dram/write_queue/enabled': 'false'}),
    'error-no-mechanism': error('needs crash_consistency/mechanism = donuts', lor(), {'crash_consistency/mechanism': 'none'}),
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=CASES, help='run a single case')
    ap.add_argument('--build-dir', type=pathlib.Path, default=SNIPER_ROOT / 'build' / 'default',
                    help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    names = [name for name in CASES if args.case in (None, name)]
    log = RunLog('log')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-log-', delete=not args.failfast) as tmp:
        run = Runner(pathlib.Path(tmp), args.build_dir.resolve())
        try:
            for i, name in enumerate(names, 1):
                started = time.time()
                reason = None
                try:
                    CASES[name](run)
                except CheckFailed as failure:
                    reason = str(failure)
                status = 'FAIL' if reason else 'PASS'
                log.record(name, time.time() - started, status)
                print(f'[{i}/{len(names)}] {status} {name} ({time.time() - started:.0f} s)' + (f': {reason}' if reason else ''), flush=True)
                failures += reason is not None
                if reason and args.failfast:
                    raise FailFast(name)
        except FailFast:
            print(f'FAILFAST: work directory kept in {tmp}')
        finally:
            log.finish()
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
