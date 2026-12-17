#!/usr/bin/env python3
"""
Regression tests for the logs of DONUTS (common/crash_consistency/donuts/log): Logging-on-Read,
Logging-on-Write in waves and the hybrid of the two, the last two on an NVM with banks (config/nvm_banks.cfg).

  unit         the log row buffer and the barrier on the writes, the waves and the predictor, alone
  records-*    testing/commit/commit_harness.cc, which block gets a record and when, in each protocol
  predictor-*  the cache of regions of the EpochPredictor, on the cache of the simulator
  trace-*      a deterministic trace: the counts of records and flushes, and what they cost in time
  low-*        the same trace with Logging-on-Write, with and without waves
  banks-*      what the writes to the cells of the banks cost
  hybrid-*     the same trace with the predictor choosing the log of each epoch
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
BANKS = 'nvm_banks'
# Every code address of the FFT is in one region of 4 MB, and any modified block makes LoR the better log
ONE_REGION: Options = {'perf_model/epoch_predictor/size': 8, 'perf_model/epoch_predictor/associativity': 2,
                       'perf_model/epoch_predictor/region_size': 4194304,
                       'perf_model/epoch_predictor/threshold': 0.000000001}


def lor(latency: float = 40, size: int = 1024) -> Options:
    return {'perf_model/nvm/log_policy': 'lor', SIZE: size, LATENCY: latency, MERGING: 'false'}


def low(latency: float = 40, size: int = 1024, waves: bool = True) -> Options:
    return {**lor(latency, size), 'perf_model/nvm/log_policy': 'low', 'perf_model/nvm/low/waves': str(waves).lower()}


def hybrid(default: str, latency: float = 40, size: int = 1024) -> Options:
    return {**lor(latency, size), **ONE_REGION, 'perf_model/nvm/log_policy': 'hybrid',
            'perf_model/epoch_predictor/default_mode': default}


def unit(run: Runner, test: str, sources: list[str]) -> None:
    """Builds testing/log/<test>.cc with the classes that it tests, and runs it."""
    exe = run.workdir / test
    files = [SNIPER_ROOT / 'testing' / 'log' / f'{test}.cc', *(COMMON / path for path in sources)]
    includes = ('misc', 'system', 'performance_model/nvm', 'crash_consistency/donuts', 'crash_consistency/donuts/log')
    for cmd in (['g++', '-std=c++23', '-Wall', '-Wextra', '-Werror', '-O1', '-fsanitize=address,undefined',
                 *(f'-I{COMMON / path}' for path in includes), '-o', str(exe), *map(str, files)], [str(exe)]):
        proc = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
        check(proc.returncode == 0, proc.stdout[-2000:])


def case_unit(run: Runner) -> None:
    log = 'crash_consistency/donuts/log'
    unit(run, 'log_row_buffer_test', [f'{log}/log_row_buffer.cc', 'performance_model/nvm/nvm_write_queue.cc'])
    unit(run, 'wave_planner_test', [f'{log}/wave_planner.cc'])
    unit(run, 'epoch_predictor_test', [f'{log}/epoch_predictor.cc'])
    unit(run, 'wave_scheduler_test', [f'{log}/{name}.cc' for name in ('wave_scheduler', 'wave_planner', 'log_row_buffer')])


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


def commits(stats: Stats) -> int:
    return sum(value for name, value in stats.items() if name.startswith('epoch.commits-'))


def differences(a: Stats, b: Stats) -> list[str]:
    return [name for name in {**a, **b} if a.get(name) != b.get(name) and not name.startswith('time.')]


def low_counts(run: Runner) -> None:
    """One record for each write to the NVM, made by the wave that writes it."""
    stats = run.replay(DONUTS, SETS, low(), config=BANKS)
    records, writes, waved = stats['log.records'], stats['dram.writes'], stats['log.wave-writes']
    check(records == writes == waved, f'{records} records, {writes} writes and {waved} written in waves')
    check(0 < stats['log.waves'] < writes, f"{stats['log.waves']} waves for {writes} writes")
    check(stats['log.flushes-end'] > 0, 'the log was never closed at the end of an epoch')
    check(stats.get('log.requests', 0) == 0, 'LoW asked for the record of a modified block')
    check(stats['dram-banks.cell-writes'] > 0, 'no row was written to the cells')
    differ = differences(stats, run.replay(DONUTS, SETS, low(), config=BANKS))
    check(not differ, f'not deterministic: {differ[:5]}')


def low_costs(run: Runner) -> None:
    """The time grows with the latency of the flush, with and without waves."""
    base = run.replay(DONUTS, SETS, {MERGING: 'false'}, config=BANKS)
    for waves in (False, True):
        free, fast, slow = (run.replay(DONUTS, SETS, low(latency, waves=waves), config=BANKS) for latency in (0, 40, 100000))
        times = [stats['thread.elapsed_time'] for stats in (free, fast, slow)]
        check(times[0] <= times[1] < times[2], f'waves={waves}: times {times}')
        if not waves:
            check(times[0] == base['thread.elapsed_time'], f"a log without latency changes the time: {times[0]} and {base['thread.elapsed_time']}")
            check(free['log.total-write-delay'] == 0, 'delays without latency')
            check(slow['log.total-write-delay'] > 0, 'no write waited for the log bank')


def low_no_waves(run: Runner) -> None:
    """The published behaviour: the row buffer is closed only when full and at a commit."""
    stats = run.replay(DONUTS, SETS, low(waves=False), config=BANKS)
    check(stats['log.records'] == stats['dram.writes'], f"{stats['log.records']} records of {stats['dram.writes']} writes")
    check(stats.get('log.waves', 0) == 0, 'waves')
    check(stats['log.flushes-full'] > 0 and stats['log.flushes-checkpoint'] > 0, 'no flush')


def banks_cells(run: Runner) -> None:
    """The writes of the rows to the cells hold their banks, with or without a log."""
    fast, slow = (run.replay(DONUTS, SETS, {MERGING: 'false', 'perf_model/nvm/banks/cell_write_latency': latency},
                             config=BANKS) for latency in (380, 1000000))
    check(fast['dram-banks.cell-writes'] > 0, 'no row was written to the cells')
    check(fast['thread.elapsed_time'] < slow['thread.elapsed_time'], 'the latency of the cells costs nothing')


def hybrid_learns(run: Runner) -> None:
    """LoW by default: the first epoch has no PC and the second does not know its region, then LoR."""
    stats = run.replay(DONUTS, SETS, hybrid('low'), config=BANKS)
    lor_epochs, low_epochs = stats['predictor.epochs-lor'], stats['predictor.epochs-low']
    check(low_epochs == 1 and lor_epochs == commits(stats) - 1, f'{lor_epochs} LoR and {low_epochs} LoW of {commits(stats)}')
    check(stats['predictor.insertions'] == 1 and stats['predictor.hits'] == lor_epochs, 'the region was not kept')
    check(stats['log.wave-writes'] > 0 and stats['log.requests'] > 0, 'one of the two logs did not work')


def hybrid_default(run: Runner) -> None:
    """With LoR by default and LoR always better, the hybrid is LoR."""
    alone = run.replay(DONUTS, SETS, lor(), config=BANKS)
    both = run.replay(DONUTS, SETS, hybrid('lor'), config=BANKS)
    check(both['predictor.epochs-low'] == 0 and both['predictor.insertions'] == 0, 'LoW was chosen')
    differ = [name for name in differences(alone, both) if not name.startswith('predictor')]
    check(not differ, f'differs from LoR: {differ[:5]}')
    check_counts(both)


def persist_logs(run: Runner) -> None:
    """With every log, an epoch is persisted when the cells hold it, waves and rows included."""
    slow: Options = {'perf_model/nvm/banks/cell_write_latency': 100000}
    for name, log in (('lor', lor()), ('low', low()), ('low without waves', low(waves=False)), ('hybrid', hybrid('low'))):
        off, on = (run.replay(DONUTS, SETS, log, slow, {'crash_consistency/donuts/persist_at_cells': value}, config=BANKS)
                   for value in ('false', 'true'))
        latency_off, latency_on = off['commit.total-persist-latency'], on['commit.total-persist-latency']
        # The pointer alone takes one write of 100 us for each epoch; in femtoseconds
        check(latency_on >= latency_off + commits(on) * 100000 * 1000000, f'{name}: {latency_off} and {latency_on} fs')
        check(on.get('log.records', 0) > 0, f'{name}: no records')


REGIONS: Options = {'perf_model/nvm/log_regions/enabled': 'true', 'crash_consistency/donuts/persist_at_cells': 'true'}


def regions_space(run: Runner) -> None:
    """An epoch ends before its records fill the region; the default region never fills up."""
    records = 256
    small = run.replay(DONUTS, SETS, lor(), REGIONS, {'perf_model/nvm/log_regions/size': 64 * records})
    early = small.get('epoch.commits-log_space', 0)
    check(early > 2, f'only {early} epochs ended for lack of space')
    check(small['log.records'] <= (commits(small) + 1) * records,
          f"{small['log.records']} records of {commits(small)} epochs in regions of {records}")
    large = run.replay(DONUTS, SETS, lor(), REGIONS)
    check(large.get('epoch.commits-log_space', 0) == 0, 'the default region filled up')


def regions_wait(run: Runner) -> None:
    """With two regions a commit waits for the epoch before the last one; with many, it does not wait."""
    for name, log, config, slow in (('lor', lor(), '', 'perf_model/pcm/write_latency'),
                                    ('low', low(), BANKS, 'perf_model/nvm/banks/cell_write_latency')):
        two, many = (run.replay(DONUTS, SETS, log, REGIONS, {slow: 100000, 'perf_model/nvm/log_regions/count': count},
                                config=config) for count in (2, 64))
        check(two['commit.region-waits'] > 0 and two['commit.region-wait-time'] > 0, f'{name}: no commit waited')
        check(many['commit.region-waits'] == 0, f'{name}: waited with 64 regions')
        times = many['thread.elapsed_time'], two['thread.elapsed_time']
        check(times[0] < times[1], f'{name}: the wait costs nothing: {times}')


CASES: dict[str, Callable[[Runner], None]] = {
    'unit': case_unit,
    **{f'records-{protocol}': harness('log', protocol, 1, lor(), {'perf_model/l3_cache/cache_set_threshold': 0.5})
       for protocol in ('msi', 'mesi', 'mesif')},
    'persist-order': lambda run: unit(run, 'persist_order_test', ['crash_consistency/donuts/persist_order.cc']),
    'predictor-cache': harness('predictor', 'msi', 1),
    'bank-rows': harness('rows', 'msi', 1, config=BANKS),
    'trace-off': trace_off,
    'trace-counts': trace_counts,
    'trace-one-block': trace_one_block,
    'trace-costs': trace_costs,
    'trace-order': trace_order,
    'low-counts': low_counts,
    'low-costs': low_costs,
    'low-no-waves': low_no_waves,
    'banks-cells': banks_cells,
    'hybrid-learns': hybrid_learns,
    'hybrid-default': hybrid_default,
    'persist-logs': persist_logs,
    'regions-space': regions_space,
    'regions-wait': regions_wait,
    'live': live,
    'error-no-size': error('perf_model/nvm/log_row_buffer/size', {'perf_model/nvm/log_policy': 'lor', LATENCY: 40, MERGING: 'false'}),
    'error-no-latency': error('perf_model/nvm/log_row_buffer/flush_latency', {'perf_model/nvm/log_policy': 'lor', SIZE: 4096, MERGING: 'false'}),
    'error-small': error('Invalid perf_model/nvm/log_row_buffer/size', lor(size=32)),
    'error-policy': error('Invalid perf_model/nvm/log_policy', {'perf_model/nvm/log_policy': 'lrw'}),
    'error-no-banks': error('need perf_model/nvm/banks/enabled', lor(), {'perf_model/nvm/log_policy': 'low'}),
    'error-no-predictor': error('perf_model/epoch_predictor/size', {**lor(), 'perf_model/nvm/log_policy': 'hybrid'}, config=BANKS),
    'error-merging': error('needs perf_model/dram/write_queue/merging = false', lor(), {MERGING: 'true'}),
    'error-no-queue': error('needs perf_model/dram/write_queue/enabled', lor(), {'perf_model/dram/write_queue/enabled': 'false'}),
    'error-regions-no-log': error('log_regions needs a log', {'perf_model/nvm/log_regions/enabled': 'true'}),
    'error-regions-no-persist': error('log_regions needs crash_consistency/donuts/persist_at_cells',
                                      {**lor(), 'perf_model/nvm/log_regions/enabled': 'true'}),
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
