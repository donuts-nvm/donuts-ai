#!/usr/bin/env python3
"""
Regression tests for a non-volatile main memory (perf_model/dram/technology),
alone, behind a DRAM cache or beside a DRAM (config/memory_organizations).

For the timing, one trace is recorded once and replayed under many configurations. A replay is
deterministic, so the latencies are checked exactly: with N reads, N writes, the
transfer time of a block and the measured queueing delay, the total latency of
each kind of access is known. The caches are small to make the trace write to
the main memory. For the data placement, testing/apps/placement.c runs in the
simulator; it touches a known number of blocks, so the accesses to each memory
are counted exactly.

Usage:
  python3 testing/test_nvm.py                        # all cases
  python3 testing/test_nvm.py --case technology-pcm  # one case
  python3 testing/test_nvm.py --build-dir build/x86-sde-debug
"""

import argparse
import contextlib
import pathlib
import sqlite3
import struct
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable
from typing import NamedTuple

from common.failfast import FailFast, add_argument as add_failfast
from common.runlog import RunLog

SNIPER_ROOT = pathlib.Path(__file__).resolve().parent.parent
FFT_DIR = SNIPER_ROOT / 'test' / 'fft'
HERE = SNIPER_ROOT / 'testing'
TIMEOUT_S = 600
FS_PER_NS = 10**6
BANDWIDTH_GBPS = 8
# A 64-byte block over the memory bus, rounded as ComponentBandwidth::getRoundedLatency() does
TRANSFER_FS = (8 * 64 * 10**9 + 10**9 // 2) // (8 * BANDWIDTH_GBPS * 1000)
TRANSFER_NS = TRANSFER_FS / FS_PER_NS
MIN_ACCESSES = 500                      # fewer reads or writes prove little

# (read, write) latencies that config/base.cfg gives to each technology, in ns
TECHNOLOGIES = {'nvm': (50, 500), 'optane': (90, 300), 'pcm': (50, 500), 'stt-ram': (10, 50),
                'memristor': (10, 10), 'reram': (10, 50)}
TYPES = ('constant', 'readwrite', 'normal')

BASE = {'perf_model/l1_dcache/cache_size': 4, 'perf_model/l2_cache/cache_size': 8,
        'perf_model/l2_cache/associativity': 8, 'perf_model/l3_cache/cache_size': 16,
        'perf_model/l3_cache/shared_cores': 1, 'perf_model/dram/controllers_interleaving': 1,
        'perf_model/dram/per_controller_bandwidth': BANDWIDTH_GBPS,
        'perf_model/dram/readwrite/shared': 'true'}
NO_QUEUE = {'perf_model/dram/queue_model/enabled': 'false'}
QUEUE = {'perf_model/dram/write_queue/enabled': 'true'}
DIRECT = {'perf_model/dram/direct_access': 'true'}

Stats = dict[str, int]
Options = dict[str, object]


def nvm(read: float, write: float, technology: str = 'nvm', kind: str = 'constant') -> Options:
    return {'perf_model/dram/technology': technology, 'perf_model/dram/type': kind,
            f'perf_model/{technology}/read_latency': read,
            f'perf_model/{technology}/write_latency': write}


def dram(latency: float, kind: str = 'constant') -> Options:
    return {'perf_model/dram/type': kind, 'perf_model/dram/latency': latency}


class CheckFailed(Exception):
    pass


def check(condition: bool, message: str) -> None:
    if not condition:
        raise CheckFailed(message)


class Runner:
    """Replays the trace; every case gets its own directory."""

    def __init__(self, workdir: pathlib.Path, extra_args: list[str]) -> None:
        self.workdir, self.extra_args, self.runs = workdir, extra_args, 0
        self.trace = workdir / 'fft.sift'
        self.placement = workdir / 'placement'

    def record(self) -> None:
        subprocess.run(['make', '-s', '-C', str(FFT_DIR), 'fft'], check=True, timeout=TIMEOUT_S)
        subprocess.run([str(SNIPER_ROOT / 'record-trace'), '-o', str(self.trace.with_suffix('')),
                        '--roi', '--', str(FFT_DIR / 'fft'), '-p', '1'], cwd=self.workdir,
                       check=True, timeout=TIMEOUT_S, stdout=subprocess.DEVNULL,
                       stderr=subprocess.STDOUT)
        check(self.trace.exists(), f'{self.trace} not recorded')

    def build(self) -> None:
        subprocess.run(['gcc', '-O1', '-Wall', '-Wextra', '-Werror', f'-I{SNIPER_ROOT / "include"}', '-o', str(self.placement),
                        str(HERE / 'apps' / 'placement.c')], check=True, timeout=TIMEOUT_S)

    def replay(self, *options: Options) -> tuple[int, str, pathlib.Path]:
        return self.simulate([f'--traces={self.trace}'], (), (BASE, *options))

    def place(self, mode: str, organization: str, *options: Options, cores: int = 1) -> tuple[int, str, pathlib.Path]:
        return self.simulate(['--', str(self.placement), mode], (f'memory_organizations/{organization}',), options, cores)

    def simulate(self, workload: list[str], configs: tuple[str, ...], options: tuple[Options, ...],
                 cores: int = 1) -> tuple[int, str, pathlib.Path]:
        self.runs += 1
        outdir = self.workdir / f'run{self.runs}'
        merged = {key: value for group in options for key, value in group.items()}
        cmd = [str(SNIPER_ROOT / 'run-sniper'), '-d', str(outdir), '-n', str(cores), '-c', 'gainestown',
               *(arg for config in configs for arg in ('-c', config)),
               *(arg for key, value in merged.items() for arg in ('-g', f'{key}={value}')),
               *self.extra_args, *workload]
        try:
            proc = subprocess.run(cmd, cwd=self.workdir, text=True, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
        except subprocess.TimeoutExpired:
            raise CheckFailed(f'timed out after {TIMEOUT_S}s') from None
        return proc.returncode, proc.stdout, outdir

    def stats(self, *options: Options) -> Stats:
        return self.read(*self.replay(*options))

    @staticmethod
    def read(code: int, output: str, outdir: pathlib.Path) -> Stats:
        check(code == 0, f'exit code {code}:\n{output[-2000:]}')
        database = outdir / 'simulation' / 'sim.stats.sqlite3'
        with contextlib.closing(sqlite3.connect(f'file:{database}?mode=ro', uri=True)) as db:
            rows = db.execute("""
                SELECT n.objectname || '.' || n.metricname || '[' || v.core || ']', v.value
                FROM `values` v JOIN names n USING (nameid) JOIN prefixes p USING (prefixid)
                WHERE p.prefixname = 'roi-end' AND n.objectname != 'time'""")
            values = dict(rows.fetchall())
            # The database has the names of all the metrics, but no value for those that are zero
            names = db.execute("SELECT objectname || '.' || metricname || '[0]' FROM names WHERE objectname != 'time'")
            return {name: 0 for name, in names} | values

    def error(self, expected: str, *options: Options) -> None:
        self.aborted(expected, *self.replay(*options))

    @staticmethod
    def aborted(expected: str, code: int, output: str, _: pathlib.Path) -> None:
        check(code != 0, 'the run completed, but it had to abort')
        check(expected in output, f'aborted without {expected!r}:\n{output[-2000:]}')


def access_fs(latency_ns: float) -> int:
    """An access without queueing.  As perf_model/dram/latency, the latency goes through a float."""
    return int(struct.unpack('f', struct.pack('f', latency_ns * FS_PER_NS))[0]) + TRANSFER_FS


def dram_stat(stats: Stats, name: str) -> int:
    return stats.get(f'dram.{name}[0]', 0)


def elapsed(stats: Stats) -> int:
    return stats['thread.elapsed_time[0]']


def check_latencies(stats: Stats, read_ns: float, write_ns: float) -> None:
    """The total latency of the reads and of the writes, without a queue."""
    for kind, latency_ns in (('read', read_ns), ('write', write_ns)):
        count = dram_stat(stats, f'{kind}s')
        check(count >= MIN_ACCESSES, f'workload too short: {count} {kind}s')
        total = dram_stat(stats, f'total-{kind}-access-latency')
        expected = count * access_fs(latency_ns)
        check(total == expected, f'{count} {kind}s took {total} fs, expected {expected} fs')
    check(dram_stat(stats, 'total-access-latency') == dram_stat(stats, 'total-read-access-latency')
          + dram_stat(stats, 'total-write-access-latency'), 'total-access-latency is not the sum')


def check_same(a: Stats, b: Stats) -> None:
    """Every statistic that both runs have is the same."""
    differ = [f'{key}: {a[key]} != {b[key]}' for key in sorted(a.keys() & b.keys()) if a[key] != b[key]]
    check(not differ, f'{len(differ)} statistics differ: ' + '; '.join(differ[:5]))


def technology_case(name: str) -> Callable[[Runner], None]:
    return lambda run: check_latencies(
        run.stats(NO_QUEUE, {'perf_model/dram/technology': name}), *TECHNOLOGIES[name])


def type_case(kind: str) -> Callable[[Runner], None]:
    return lambda run: check_latencies(run.stats(NO_QUEUE, nvm(123.5, 367.25, kind=kind)), 123.5, 367.25)


def symmetric_case(kind: str, *options: Options) -> Callable[[Runner], None]:
    """An NVM that reads and writes at the speed of the DRAM is that DRAM, queues included."""
    def case(run: Runner) -> None:
        volatile, persistent = (run.stats(memory, *options) for memory in (dram(45, kind), nvm(45, 45, kind=kind)))
        check('dram.total-read-access-latency[0]' in persistent, 'the NVM model was not used')
        check_same(volatile, persistent)
    return case


def queue_case(kind: str) -> Callable[[Runner], None]:
    """The queueing delay is added to the latencies and stays visible."""
    def case(run: Runner) -> None:
        stats = run.stats(nvm(60, 600, kind=kind))
        queue = sum(dram_stat(stats, f'total-{q}queueing-delay') for q in ('', 'read-', 'write-'))
        check(queue > 0, 'no queueing delay: the queue was not used')
        expected = queue + dram_stat(stats, 'reads') * access_fs(60) + dram_stat(stats, 'writes') * access_fs(600)
        total = dram_stat(stats, 'total-access-latency')
        check(total == expected, f'total latency {total} fs, expected {expected} fs')
    return case


def case_default_is_dram(run: Runner) -> None:
    reference = run.stats()
    check('dram.total-read-access-latency[0]' not in reference, 'the NVM model runs by default')
    check_same(reference, run.stats(nvm(1, 2), {'perf_model/dram/technology': 'dram'}))


def case_read_latency_slows_execution(run: Runner) -> None:
    fast, slow = (elapsed(run.stats(nvm(read, 100))) for read in (50, 500))
    check(slow > fast, f'elapsed time {fast} fs -> {slow} fs')


def case_write_latency_posted(run: Runner) -> None:
    """Through the directory a write is posted: nobody waits for it (dram_cntlr_interface.cc)."""
    fast, slow = (run.stats(nvm(50, write)) for write in (100, 5000))
    check(elapsed(slow) == elapsed(fast), f'elapsed time {elapsed(fast)} fs -> {elapsed(slow)} fs')
    check(dram_stat(slow, 'total-write-access-latency') > dram_stat(fast, 'total-write-access-latency'),
          'the write latency was not applied')


def case_write_latency_evict_buffers(run: Runner) -> None:
    """With direct access, writes hold the evict buffers of the LLC, which fill up."""
    fast, slow = (elapsed(run.stats(DIRECT, nvm(50, write))) for write in (100, 5000))
    check(slow > fast, f'elapsed time {fast} fs -> {slow} fs')


def case_normal_spread(run: Runner) -> None:
    """A wide distribution still has the right means, and no latency is negative."""
    spread = {'perf_model/dram/normal/standard_deviation': 20}
    stats = run.stats(NO_QUEUE, nvm(100, 400, kind='normal'), spread)
    for kind, latency in (('read', 100), ('write', 400)):
        count = dram_stat(stats, f'{kind}s')
        mean = dram_stat(stats, f'total-{kind}-access-latency') / count / FS_PER_NS - TRANSFER_NS
        check(abs(mean - latency) < 5 * 20 / count**0.5, f'mean {kind} latency {mean} ns')
        check(mean != latency, 'the latencies do not vary')
    # Half of the draws are below zero: they count as zero, instead of wrapping around
    stats = run.stats(NO_QUEUE, nvm(0, 0, kind='normal'), spread)
    mean = dram_stat(stats, 'total-read-access-latency') / dram_stat(stats, 'reads') / FS_PER_NS
    check(TRANSFER_NS < mean < TRANSFER_NS + 20, f'mean read latency {mean} ns around zero')


def case_queue_never_full(run: Runner) -> None:
    """A queue without a limit costs nothing: the writes are only posted."""
    pcm = {'perf_model/dram/technology': 'pcm'}
    posted = run.stats(pcm)
    queued = run.stats(pcm, QUEUE, {'perf_model/dram/write_queue/num_entries': 65535})
    check(queued['dram-write-queue.writes[0]'] == dram_stat(queued, 'writes') >= MIN_ACCESSES, 'writes missed the queue')
    check(queued['dram-write-queue.full[0]'] == 0, 'the queue filled up')
    ours = ('dram.total-access-latency[0]', 'dram.total-write-access-latency[0]')    # without the cells
    check_same({k: v for k, v in posted.items() if k not in ours}, queued)


def case_queue_dram(run: Runner) -> None:
    """The write queue also limits the writes of a DRAM."""
    def queued(entries: int) -> Stats:
        return run.stats(dram(2000), QUEUE, {'perf_model/dram/write_queue/num_entries': entries,
                                             'perf_model/dram/write_queue/parallel_writes': 1})
    endless, short = queued(65535), queued(2)
    check(endless['dram-write-queue.writes[0]'] == dram_stat(endless, 'writes') >= MIN_ACCESSES, 'writes missed the queue')
    check(endless['dram-write-queue.full[0]'] == 0 < short['dram-write-queue.full[0]'], 'the short queue never filled up')
    check(elapsed(endless) < elapsed(short), f'elapsed times {elapsed(endless)} and {elapsed(short)} fs')


def write_buffers(level: str, mode: str, entries: int = 1) -> Options:
    return {f'perf_model/{level}/write_buffer/mode': mode, f'perf_model/{level}/write_buffer/num_entries': entries}


def case_write_buffer(level: str) -> Callable[[Runner], None]:
    """Without a write buffer the sender waits for each block that leaves; an endless one costs nothing."""
    def case(run: Runner) -> None:
        slow = nvm(50, 2000)
        ideal, endless, one, none = (run.stats(slow, QUEUE, write_buffers(level, mode, entries)) for mode, entries in
                                     (('ideal', 1), ('finite', 65535), ('finite', 1), ('none', 1)))
        name = {'l1_dcache': 'L1-D', 'l2_cache': 'L2', 'l3_cache': 'L3'}[level]
        writes = f'{name}.write-buffer-writes[0]'
        check(writes not in ideal, 'statistics of a write buffer that is not there')
        check(endless[writes] == one[writes] == none[writes] > 100, f'{endless[writes]}, {one[writes]}, {none[writes]} writes')
        check(endless[f'{name}.write-buffer-full[0]'] == 0, 'an endless buffer filled up')
        times = [elapsed(stats) for stats in (ideal, endless, one, none)]
        check(times[0] == times[1], f'an endless buffer changed the elapsed time: {times} fs')
        check(times[1] <= times[2] <= times[3] and times[1] < times[3], f'elapsed times {times} fs')
    return case


def case_write_scheduler(run: Runner) -> None:
    """Writes to open rows first: the same accesses, and no more writes to the cells than in order of arrival."""
    def banks(scheduler: str) -> Stats:
        return run.read(*run.simulate([f'--traces={run.trace}'], ('memory_organizations/nvm', 'nvm_banks'),
                                      (BASE, {'perf_model/dram/write_queue/scheduler': scheduler}))[:])
    fifo, frfcfs = banks('fifo'), banks('frfcfs')
    cells = 'dram-banks.cell-writes[0]'
    check(dram_stat(fifo, 'writes') == dram_stat(frfcfs, 'writes') >= MIN_ACCESSES, 'the number of writes changed')
    check(0 < frfcfs[cells] <= fifo[cells], f'{frfcfs[cells]} writes to the cells with frfcfs, {fifo[cells]} with fifo')
    check(banks('frfcfs')[cells] == frfcfs[cells], 'not deterministic')


def case_queue_full(run: Runner) -> None:
    """A finite queue makes the execution pay for slow writes."""
    runs = [run.stats(QUEUE, nvm(50, write)) for write in (50, 500, 5000)]
    times = [elapsed(stats) for stats in runs]
    check(times[0] < times[1] < times[2], f'elapsed times {times} fs')
    check(runs[2]['dram-write-queue.full[0]'] > 0, 'the queue never filled up')
    check(runs[2]['dram-write-queue.total-read-delay[0]'] > 0, 'no read waited for the queue')
    wider = run.stats(QUEUE, nvm(50, 5000), {'perf_model/dram/write_queue/parallel_writes': 16})
    check(elapsed(wider) < times[2], f'parallel writes: {times[2]} fs -> {elapsed(wider)} fs')


def case_queue_latency(run: Runner) -> None:
    """The delays of the queue are the only addition to the latencies."""
    stats = run.stats(QUEUE, NO_QUEUE, nvm(50, 500), {'perf_model/dram/write_queue/enqueue_latency': 3})
    for kind, latency in (('read', 50), ('write', 3)):
        expected = (dram_stat(stats, f'{kind}s') * access_fs(latency)
                    + stats[f'dram-write-queue.total-{kind}-delay[0]'])
        total = dram_stat(stats, f'total-{kind}-access-latency')
        check(total == expected, f'{kind}s took {total} fs, expected {expected} fs')


def case_dram_cache(run: Runner) -> None:
    """DRAM as a cache of the NVM: the NVM only sees the misses and the evictions."""
    cache = {'perf_model/dram/cache/enabled': 'true', 'perf_model/dram/cache/cache_size': 16,
             'perf_model/dram/cache/associativity': 4, 'perf_model/dram/cache/address_hash': 'mask',
             'perf_model/dram/cache/replacement_policy': 'lru', 'perf_model/dram/cache/tags_access_time': 5,
             'perf_model/dram/cache/data_access_time': 50, 'perf_model/dram/cache/bandwidth': BANDWIDTH_GBPS,
             'perf_model/dram/cache/prefetcher': 'none', 'perf_model/dram/cache/queue_model/enabled': 'false',
             'perf_model/dram/cache/prefetcher/prefetch_on_prefetch_hit': 'false'}
    alone, cached = run.stats(NO_QUEUE, nvm(90, 300)), run.stats(NO_QUEUE, nvm(90, 300), cache)
    misses = cached['dram-cache.read-misses[0]']
    check(0 < misses < cached['dram-cache.reads[0]'], 'the DRAM cache has no hits, or no misses')
    check(dram_stat(cached, 'reads') == misses, f'{dram_stat(cached, "reads")} NVM reads, but {misses} read misses')
    check(0 < dram_stat(cached, 'writes') < dram_stat(alone, 'writes'), 'the DRAM cache did not absorb writes')
    check_latencies(cached, 90, 300)


PAGES = 2**20 // 4096                   # of one array of placement.c
BLOCKS = 2**20 // 64
SMALL = {key: value for key, value in BASE.items() if 'cache' in key}
EXACT = {'perf_model/dram/per_controller_bandwidth': BANDWIDTH_GBPS, **NO_QUEUE, 'perf_model/dram/write_queue/enabled': 'false'}


def total(stats: Stats, name: str) -> int:
    """Sum over the cores, or the controllers."""
    return sum(value for key, value in stats.items() if key.partition('[')[0] == name)


def check_equal(stats: Stats, **expected: int) -> None:
    for name, value in expected.items():
        name = name.replace('__', '.').replace('_', '-')
        check(total(stats, name) == value, f'{name} is {total(stats, name)}, expected {value}')


def case_hybrid(cores: int) -> Callable[[Runner], None]:
    def case(run: Runner) -> None:
        stats = run.read(*run.place('nvm', 'hybrid', EXACT, cores=cores))
        # Both arrays fit in the caches: each block comes from its memory once
        check_equal(stats, hybrid_memory__nvm_pages=PAGES, nvm__reads=BLOCKS, nvm__writes=0,
                    nvm__total_read_access_latency=BLOCKS * access_fs(50))
        check(total(stats, 'dram.reads') >= BLOCKS, 'the other array is not in the DRAM')
        check(total(stats, 'dram.total-access-latency')
              == total(stats, 'dram.reads') * access_fs(45), 'the DRAM has not its own latency')
    return case


def case_hybrid_writes(run: Runner) -> None:
    """With small caches, every block is read twice and its new value goes back to the NVM."""
    stats = run.read(*run.place('nvm', 'hybrid', EXACT, SMALL))
    writes = total(stats, 'nvm.writes')
    check_equal(stats, nvm__reads=2 * BLOCKS, nvm__total_write_access_latency=writes * access_fs(500))
    check(BLOCKS - 1024 <= writes <= BLOCKS, f'{writes} blocks written to the NVM, expected about {BLOCKS}')


def case_hybrid_none(run: Runner) -> None:
    check_equal(run.read(*run.place('none', 'hybrid')), hybrid_memory__nvm_pages=0, nvm__reads=0, nvm__writes=0)


def case_hybrid_default_nvm(run: Runner) -> None:
    default = {'perf_model/hybrid/default_memory': 'nvm'}
    everything, all_but_one = (run.read(*run.place(mode, 'hybrid', default)) for mode in ('none', 'dram'))
    pages = total(everything, 'hybrid-memory.nvm-pages')
    check(pages > 2 * PAGES, f'only {pages} pages in the NVM')
    check_equal(everything, hybrid_memory__dram_pages=0)
    check_equal(all_but_one, hybrid_memory__dram_pages=PAGES)


def case_hybrid_late(run: Runner) -> None:
    code, output, outdir = run.place('late', 'hybrid')
    check_equal(run.read(code, output, outdir), hybrid_memory__nvm_pages=0, nvm__reads=0)
    check(f'{PAGES} pages at' in output and 'mark a range before touching it' in output, 'no warning')


def case_hybrid_again(run: Runner) -> None:
    check_equal(run.read(*run.place('again', 'hybrid')), hybrid_memory__nvm_pages=PAGES // 2, nvm__reads=BLOCKS // 2)


def organization_case(name: str) -> Callable[[Runner], None]:
    """The program of the hybrid memory runs unchanged on the other organizations."""
    def case(run: Runner) -> None:
        stats = run.read(*run.place('nvm', name))
        check(total(stats, 'dram.reads') >= 2 * BLOCKS, 'the main memory was not used')
        check('nvm.reads[0]' not in stats, 'there is a second memory')
        check(('dram.total-read-access-latency[0]' in stats) == (name != 'dram'), 'wrong main memory')
        check(('dram-cache.reads[0]' in stats) == (name == 'dram-cache'), 'wrong use of the DRAM cache')
    return case


def hybrid_error(expected: str, *options: Options, mode: str = 'none') -> Callable[[Runner], None]:
    return lambda run: run.aborted(expected, *run.place(mode, 'hybrid', *options))


def case_unit_write_queue(run: Runner) -> None:
    common, exe = SNIPER_ROOT / 'common', run.workdir / 'nvm_write_queue_test'
    for cmd in (['g++', '-std=c++23', '-Wall', '-Wextra', '-Werror', '-O1', '-fsanitize=address,undefined',
                 *(f'-I{common / path}' for path in ('misc', 'system', 'performance_model/nvm')), '-o', str(exe),
                 str(HERE / 'nvm' / 'nvm_write_queue_test.cc'),
                 str(common / 'performance_model' / 'nvm' / 'nvm_write_queue.cc')], [str(exe)]):
        proc = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
        check(proc.returncode == 0, proc.stdout[-2000:])


def error_case(expected: str, *options: Options) -> Callable[[Runner], None]:
    return lambda run: run.error(expected, *options)


TECHNOLOGY = 'perf_model/dram/technology'
CASES: dict[str, Callable[[Runner], None]] = {
    'default-is-dram': case_default_is_dram,
    **{f'technology-{name}': technology_case(name) for name in TECHNOLOGIES},
    **{f'latencies-{kind}': type_case(kind) for kind in TYPES},
    **{f'queue-{kind}': queue_case(kind) for kind in TYPES},
    **{f'symmetric-{kind}': symmetric_case(kind) for kind in TYPES},
    'symmetric-normal-spread': symmetric_case('normal', {'perf_model/dram/normal/standard_deviation': 5}),
    'normal-spread': case_normal_spread,
    'read-latency-slows-execution': case_read_latency_slows_execution,
    'write-latency-posted': case_write_latency_posted,
    'write-latency-evict-buffers': case_write_latency_evict_buffers,
    'unit-write-queue': case_unit_write_queue,
    'write-queue-never-full': case_queue_never_full,
    'write-queue-full': case_queue_full,
    'write-queue-latency': case_queue_latency,
    'dram-cache': case_dram_cache,
    **{f'organization-{name}': organization_case(name) for name in ('dram', 'nvm', 'dram-cache')},
    'hybrid': case_hybrid(1),
    'hybrid-two-controllers': case_hybrid(8),
    'hybrid-writes': case_hybrid_writes,
    'hybrid-none': case_hybrid_none,
    'hybrid-default-nvm': case_hybrid_default_nvm,
    'hybrid-late': case_hybrid_late,
    'hybrid-again': case_hybrid_again,
    'error-hybrid-odd': hybrid_error('must be multiples of 4096 bytes', mode='odd'),
    'error-hybrid-full': hybrid_error('Out of NVM', {'perf_model/hybrid/nvm_size': 1, 'perf_model/hybrid/default_memory': 'nvm'}),
    'error-hybrid-size': hybrid_error('Invalid perf_model/hybrid/nvm_size: 0', {'perf_model/hybrid/nvm_size': 0}),
    'error-hybrid-default': hybrid_error("Invalid perf_model/hybrid/default_memory: 'pcm'",
                                         {'perf_model/hybrid/default_memory': 'pcm'}),
    'error-hybrid-technology': hybrid_error('perf_model/hybrid needs an NVM',
                                            {TECHNOLOGY: 'dram', 'perf_model/dram/write_queue/enabled': 'false'}),
    'error-hybrid-translation': hybrid_error('translation_enabled', {'general/translation_enabled': 'false'}),
    'error-hybrid-allocator': hybrid_error('memory_allocator_type = baseline',
                                           {'perf_model/mimicos_host/memory_allocator_type': 'reserve_thp',
                                            'perf_model/baseline_allocator/threshold_for_promotion': 0.5}),
    'error-hybrid-numa': hybrid_error('cannot be combined', {'perf_model/dram/numa/enabled': 'true',
                                                             'perf_model/dram/numa/num_nodes': 2}),
    'write-queue-dram': case_queue_dram,
    'write-scheduler': case_write_scheduler,
    'error-write-scheduler': error_case("Invalid perf_model/dram/write_queue/scheduler: 'random'", QUEUE, nvm(10, 10),
                                        {'perf_model/dram/write_queue/scheduler': 'random'}),
    **{f'write-buffer-{level}': case_write_buffer(level) for level in ('l1_dcache', 'l2_cache', 'l3_cache')},
    'error-write-buffer-mode': error_case("Invalid perf_model/l2_cache/write_buffer/mode: 'on'",
                                          {'perf_model/l2_cache/write_buffer/mode': 'on'}),
    'error-write-queue-entries': error_case('Invalid perf_model/dram/write_queue/num_entries: 0', QUEUE, nvm(10, 10),
                                            {'perf_model/dram/write_queue/num_entries': 0}),
    'error-write-queue-parallel': error_case('Invalid perf_model/dram/write_queue/parallel_writes: 0', QUEUE, nvm(10, 10),
                                             {'perf_model/dram/write_queue/parallel_writes': 0}),
    'error-write-queue-priority': error_case("Invalid perf_model/dram/write_queue/read_priority: 'reads'", QUEUE, nvm(10, 10),
                                             {'perf_model/dram/write_queue/read_priority': 'reads'}),
    'error-technology': error_case(f"Invalid {TECHNOLOGY}: 'flash'", {TECHNOLOGY: 'flash'}),
    'error-technology-case': error_case(f"Invalid {TECHNOLOGY}: 'NVM'", {TECHNOLOGY: 'NVM'}),
    'error-technology-empty': error_case(f"Invalid {TECHNOLOGY}: ''", {TECHNOLOGY: ''}),
    'error-read-negative': error_case('Invalid perf_model/nvm/read_latency: -1', nvm(-1, 10)),
    'error-write-negative': error_case('Invalid perf_model/nvm/write_latency: -1', nvm(10, -1)),
    'error-write-nan': error_case('perf_model/nvm/write_latency', nvm(10, float('nan'))),
    'error-type-ddr': error_case("Invalid NVM model type 'ddr'", nvm(10, 10, kind='ddr')),
    'error-type-cxl': error_case("Invalid NVM model type 'cxl'", nvm(10, 10, kind='cxl')),
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=CASES, help='run a single case')
    ap.add_argument('--build-dir', type=pathlib.Path, help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    cases = {name: case for name, case in CASES.items() if args.case in (None, name)}
    extra_args = [f'--build-dir={args.build_dir.resolve()}'] if args.build_dir else []
    log = RunLog('nvm')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-nvm-', delete=not args.failfast) as tmp:
        runner = Runner(pathlib.Path(tmp), extra_args)
        runner.record()
        runner.build()
        try:
            for i, (name, case) in enumerate(cases.items(), 1):
                started = time.time()
                reason = None
                try:
                    case(runner)
                except CheckFailed as failed:
                    reason = str(failed)
                status = 'FAIL' if reason else 'PASS'
                log.record(name, time.time() - started, status)
                print(f'[{i}/{len(cases)}] {status} {name}' + (f': {reason}' if reason else ''),
                      flush=True)
                if reason:
                    failures += 1
                    if args.failfast:
                        raise FailFast(name)
        except FailFast:
            print(f'FAILFAST: work directory kept in {tmp}')
        finally:
            log.finish()
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
