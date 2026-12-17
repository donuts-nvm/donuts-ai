#!/usr/bin/env python3
"""
Regression tests for the commit of the epochs of DONUTS
(common/crash_consistency/donuts/commit_cntlr.h).

  states-*, two-cores-*, threshold-*, cache-threshold-*, counters-*, stress-*
            testing/commit/commit_harness.cc accesses the real caches, with the values of the data, and
            checks the state and the value of every block at each commit, and the contents of the NVM
  trace-*   a deterministic trace: what the statistics say about the commits and the writes to the NVM
  live-*    a program with four threads in which all the kinds of commits happen
  error-*   configurations that DONUTS does not support must end the simulation

Usage:
  python3 testing/test_commit.py                      # all cases
  python3 testing/test_commit.py --case states-mesi   # one case
  python3 testing/test_commit.py --build-dir build/x86-sde-debug
"""

import argparse
import itertools
import contextlib
import os
import pathlib
import sqlite3
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable

from common.failfast import FailFast, add_argument as add_failfast
from common.runlog import RunLog
from test_epoch import build_harness

SNIPER_ROOT = pathlib.Path(__file__).resolve().parent.parent
HARNESS = SNIPER_ROOT / 'testing' / 'commit' / 'commit_harness.cc'
FFT_DIR = SNIPER_ROOT / 'test' / 'fft'
TIMEOUT_S = 600     # a deadlock ends here
PROTOCOLS = ('msi', 'mesi', 'mesif')
EPOCH_NS = 10000
EPOCH_INSTRUCTIONS = 50000

Options = dict[str, object]
Stats = dict[str, int]

PERSIST = 'crash_consistency/donuts/persist/'
# PERSIST_ORDERS=balanced runs the cases of the write buffer with that order only
ORDERS = tuple(os.environ.get('PERSIST_ORDERS', 'sequential,fullest_first,balanced').split(','))
# A short queue, so that the commits find blocks of the previous epoch still in the cache
DRAIN: Options = {PERSIST + 'mode': 'paced', PERSIST + 'order': ORDERS[0], 'perf_model/dram/write_queue/num_entries': 4}

DONUTS: Options = {'crash_consistency/mechanism': 'donuts'}
SMALL: Options = {'perf_model/l1_dcache/cache_size': 4, 'perf_model/l2_cache/cache_size': 8,
                  'perf_model/l3_cache/cache_size': 64, 'perf_model/dram/controllers_interleaving': 4}
# Only the sets end the epochs, not the cache as a whole
SETS: Options = {'perf_model/l3_cache/cache_threshold': 1}
# An interval of instructions cannot be shorter than the one at which the simulator counts them
COUNT_OFTEN: Options = {'core/hook_periodic_ins/ins_global': 10000, 'core/hook_periodic_ins/ins_per_core': 1000}
VALUES: Options = {'fault_injection/type': 'toggle', 'fault_injection/injector': 'none'}


class CheckFailed(Exception):
    pass


def check(condition: bool, message: str) -> None:
    if not condition:
        raise CheckFailed(message)


class Runner:
    def __init__(self, workdir: pathlib.Path, build: pathlib.Path) -> None:
        self.workdir, self.build, self.runs = workdir, build, 0
        self.trace = workdir / 'fft.sift'
        self._harness: pathlib.Path | None = None

    @property
    def harness(self) -> pathlib.Path:
        self._harness = self._harness or build_harness(self.build, self.workdir, HARNESS)
        return self._harness

    @property
    def workload(self) -> list[str]:
        """The trace, recorded once.  A program would wait for a while for a simulator that ended by itself."""
        if not self.trace.exists():
            self.record()
        return [f'--traces={self.trace}']

    def record(self) -> None:
        subprocess.run(['make', '-s', '-C', str(FFT_DIR), 'fft'], check=True, timeout=TIMEOUT_S)
        subprocess.run([str(SNIPER_ROOT / 'record-trace'), '-o', str(self.trace.with_suffix('')), '--roi', '--',
                        str(FFT_DIR / 'fft'), '-p', '1'], cwd=self.workdir, check=True, timeout=TIMEOUT_S,
                       stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

    def simulate(self, workload: list[str], *options: Options, cores: int = 1, build: pathlib.Path | None = None,
                 memory: str = 'nvm', config: str = '', env: dict[str, str] | None = None) -> tuple[int, str, pathlib.Path]:
        self.runs += 1
        out = self.workdir / f'run{self.runs}'
        merged = {key: value for group in options for key, value in group.items()}
        cmd = [str(SNIPER_ROOT / 'run-sniper'), '-d', str(out), '-n', str(cores), '-c', 'gainestown',
               '-c', f'memory_organizations/{memory}', *(['-c', config] if config else []), f'--build-dir={build or self.build}',
               *(arg for key, value in merged.items() for arg in ('-g', f'--{key}={value}')), *workload]
        try:
            proc = subprocess.run(cmd, cwd=self.workdir, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=TIMEOUT_S, env={**os.environ, **(env or {})})
        except subprocess.TimeoutExpired:
            raise CheckFailed(f'timed out after {TIMEOUT_S}s') from None
        return proc.returncode, proc.stdout, out

    def stats(self, workload: list[str], *options: Options, cores: int = 1, config: str = '') -> Stats:
        """The sum of each statistic over the cores, for the whole simulation."""
        code, output, out = self.simulate(workload, *options, cores=cores, config=config)
        check(code == 0, f'exit code {code}:\n{output}')
        with contextlib.closing(sqlite3.connect(next(out.rglob('sim.stats.sqlite3')))) as db:
            names = dict.fromkeys((name for name, in db.execute("SELECT objectname || '.' || metricname FROM names")), 0)
            return names | dict(db.execute("""
                SELECT n.objectname || '.' || n.metricname, SUM(v.value)
                FROM `values` v JOIN names n USING (nameid) JOIN prefixes p USING (prefixid)
                WHERE p.prefixname = 'stop' GROUP BY nameid"""))

    def replay(self, *options: Options, config: str = '') -> Stats:
        return self.stats(self.workload, SMALL, {'perf_model/l3_cache/cache_size': 16}, *options, config=config)


def harness(name: str, protocol: str, cores: int, *options: Options, config: str = '') -> Callable[[Runner], None]:
    def case(run: Runner) -> None:
        log = run.workdir / f'harness{run.runs}.log'
        code, output, _ = run.simulate(run.workload, DONUTS, SMALL, SETS, VALUES, {'caching_protocol/variant': protocol},
                                       *options, cores=cores, config=config, build=run.harness,
                                       env={'COMMIT_LOG': str(log), 'COMMIT_CASE': name})
        lines = log.read_text().splitlines() if log.exists() else []
        check(bool(lines) and lines[-1] == 'PASS', '\n'.join(lines) or f'exit code {code}:\n{output[-3000:]}')
        print('   ', *lines[:-1])
    return case


def check_commits(stats: Stats, *reasons: str) -> None:
    """Every modified block reaches the NVM in a commit, and every epoch that ended is persisted."""
    blocks = stats.get('commit.blocks', 0)
    check(blocks > 100, f'only {blocks} blocks committed')
    for reason in reasons:
        check(stats[f'epoch.commits-{reason}'] > 2, f'only {stats[f"epoch.commits-{reason}"]} commits for {reason}')
    commits = sum(value for name, value in stats.items() if name.startswith('epoch.commits-'))
    expected = sum(stats[f'epoch.commits-{reason}'] for reason in reasons)
    check(commits == expected, f'{commits} commits, {expected} for the expected reasons')
    # With the write buffer, a block of a committed epoch may be evicted before its turn, which writes it
    released = stats.get('commit.blocks-released', 0)
    check(stats['dram.writes'] == blocks + released, f'{stats["dram.writes"]} writes to the NVM, {blocks} blocks committed, {released} released')
    check(stats['L3.evict-M'] == released, f'{stats["L3.evict-M"]} modified blocks evicted, {released} of them of a committed epoch')
    check(stats['epoch.current_eid'] == commits + 1, f'epoch {stats["epoch.current_eid"]} after {commits} commits')
    # With the write buffer, the simulation may end while the last epoch is still being written
    pending = stats.get('commit.blocks-pending', 0)
    persisted = stats['epoch.persisted_eid']
    check(persisted == commits or (pending > 0 and persisted == commits - 1),
          f'{persisted} epochs persisted, {commits} committed, {pending} blocks still to be written')
    collected = stats['commit.blocks-collected']
    check(0 < collected <= blocks + released + pending, f'{collected} of {blocks + released + pending} blocks collected')


def trace_set(run: Runner) -> None:
    stats = run.replay(DONUTS, SETS)
    check_commits(stats, 'cache_set_threshold')
    again = run.replay(DONUTS, SETS)
    differ = [name for name in stats if stats[name] != again[name] and not name.startswith('time.')]
    check(not differ, f'not deterministic: {differ[:5]}')


def trace_threshold(run: Runner) -> None:
    """A lower threshold ends the epochs earlier."""
    commits = []
    for threshold in (1, 0.5, 0.1):
        stats = run.replay(DONUTS, SETS, {'perf_model/l3_cache/cache_set_threshold': threshold})
        check_commits(stats, 'cache_set_threshold')
        commits.append(stats['epoch.commits-cache_set_threshold'])
    check(commits[0] < commits[1] < commits[2], f'{commits} commits')


def trace_cache_threshold(run: Runner) -> None:
    """The same for the threshold of the whole cache, which is 75% if it is not given."""
    results = []
    for options in {}, {'perf_model/l3_cache/cache_threshold': 0.75}, {'perf_model/l3_cache/cache_threshold': 0.4}, {'perf_model/l3_cache/cache_threshold': 0.1}:
        stats = run.replay(DONUTS, options)
        results.append({name: value for name, value in stats.items() if not name.startswith('time.')})
    default, *others = results
    check(default == others[0], 'the default is not 75%, or the simulation is not deterministic')
    check_commits(others[2], 'cache_threshold')
    commits = [stats['epoch.commits-cache_threshold'] for stats in others]
    check(commits[0] < commits[1] < commits[2], f'{commits} commits')


def trace_limit(key: str, value: int, reason: str) -> Callable[[Runner], None]:
    """In a cache in which everything fits, only the limits of the epoch end it."""
    def case(run: Runner) -> None:
        options = DONUTS, COUNT_OFTEN, {f'epoch/{key}': value, 'perf_model/l3_cache/cache_size': 8192}
        stats = run.replay(*options)
        check_commits(stats, reason)
        again = run.replay(*options)
        check(stats['thread.elapsed_time'] == again['thread.elapsed_time'], 'not deterministic')
    return case


def trace_off(run: Runner) -> None:
    """Without the mechanism there are no commits, and the same limits change nothing."""
    stats = run.replay()
    check(not any(name.startswith(('commit.', 'epoch.')) for name in stats), 'statistics of the commits without the mechanism')
    check(stats['L3.evict-M'] > 100, 'the trace does not evict modified blocks, so the other cases prove little')


def live(protocol: str, *options: Options) -> Callable[[Runner], None]:
    def case(run: Runner) -> None:
        stats = run.stats(['--', str(FFT_DIR / 'fft'), '-p', '4', '-m', '10'], SMALL, SETS, HALF, DONUTS, COUNT_OFTEN,
                          {'caching_protocol/variant': protocol, 'perf_model/l3_cache/cache_size': 16,
                           'epoch/max_interval_time': EPOCH_NS,
                           # The commits of the sets restart the count, and a run does not repeat: with the whole
                           # interval, at times only one or two epochs reached it
                           'epoch/max_interval_instructions': EPOCH_INSTRUCTIONS // 2},
                          *options, cores=4)
        print('   ', protocol, {name.removeprefix('epoch.commits-'): value for name, value in stats.items() if name.startswith('epoch.commits-') and value})
        check_commits(stats, 'cache_set_threshold', 'periodic_time', 'periodic_instructions')
    return case




def persist_in_background(config: str = '', extra: Options = {}) -> Callable[[Runner], None]:
    """With the write buffer, the blocks of an epoch leave after its commit, and every epoch that ended is persisted."""
    def case(run: Runner) -> None:
        few = {'perf_model/dram/write_queue/num_entries': 8, **extra}
        burst = run.replay(DONUTS, SETS, few, config=config)
        check(burst['dram-write-queue.full'] > 0, 'the bursts of the commits do not fill the queue')
        for order in ORDERS:
            stats = run.replay(DONUTS, SETS, few, {PERSIST + 'mode': 'paced', PERSIST + 'order': order},
                               config=config)
            print('   ', order, {key: stats.get(key) for key in ('commit.blocks', 'commit.stalls', 'commit.blocks-forced',
                  'commit.blocks-rewritten', 'commit.blocks-released', 'dram-write-queue.full', 'epoch.current_eid', 'epoch.persisted_eid',
                  'thread.elapsed_time', 'dram-write-queue.total-write-delay', 'dram-write-queue.total-read-delay')},
                  'burst', {key: burst.get(key) for key in ('dram-write-queue.full', 'thread.elapsed_time',
                  'dram-write-queue.total-write-delay', 'dram-write-queue.total-read-delay')})
            check(stats['commit.blocks'] > 100, f'{order}: only {stats["commit.blocks"]} blocks committed')
            check(stats['dram.writes'] == stats['commit.blocks'] + stats['commit.blocks-released'],
                  f'{order}: {stats["dram.writes"]} writes, {stats["commit.blocks"]} blocks, {stats["commit.blocks-released"]} released')
            check(stats['dram-write-queue.total-read-delay'] < burst['dram-write-queue.total-read-delay'],
                  f'{order}: the reads wait as long as before')
            check(stats['epoch.current_eid'] - stats['epoch.persisted_eid'] <= 1, f'{order}: epochs were not persisted')
            # Not the number of times the queue was full: writes that end together free several entries at once
            check(stats['dram-write-queue.total-write-delay'] < burst['dram-write-queue.total-write-delay'],
                  f'{order}: the writes wait for the queue as before')
    return case


def error(expected: str, *options: Options, memory: str = 'nvm', cores: int = 1, config: str = '',
          harness_case: str = '') -> Callable[[Runner], None]:
    def case(run: Runner) -> None:
        env = {'COMMIT_LOG': str(run.workdir / 'error.log'), 'COMMIT_CASE': harness_case}
        code, output, _ = run.simulate(run.workload, DONUTS, *options, memory=memory, cores=cores, config=config,
                                       build=run.harness if harness_case else None, env=env)
        check(code != 0, 'the run completed, but it had to abort')
        check(expected in output, f'aborted without {expected!r}:\n{output[-3000:]}')
    return case


HALF: Options = {'perf_model/l3_cache/cache_set_threshold': 0.5}
CACHE: Options = {'perf_model/l3_cache/cache_threshold': 0.25}
# The sets and the cache take turns
BOTH: Options = {'perf_model/l3_cache/cache_set_threshold': 0.6, 'perf_model/l3_cache/cache_threshold': 0.4}
# About as many entries as blocks in the LLC, and fewer ways: the directory takes blocks from the cache, modified
# or not, but the sets of the cache still fill up and end epochs (they would not with 512 entries)
SMALL_DIRECTORY: Options = {'perf_model/dram_directory/total_entries': 1152, 'perf_model/dram_directory/associativity': 9}

PERSIST_AT_CELLS = 'crash_consistency/donuts/persist_at_cells'
SLOW_NS = 100000


def persist_at_cells(banks: bool) -> Callable[[Runner], None]:
    """An epoch is persisted when its last write and then the pointer are in the cells, not when the memory
    receives its last write."""
    def case(run: Runner) -> None:
        slow: Options = {'perf_model/nvm/banks/cell_write_latency' if banks else 'perf_model/pcm/write_latency': SLOW_NS}
        config = 'nvm_banks' if banks else ''
        # A queue that never fills up: without the option, the memory has each write as soon as it arrives
        slow = {**slow, 'perf_model/dram/write_queue/num_entries': 65535}
        off, on = (run.replay(DONUTS, SETS, slow, {PERSIST_AT_CELLS: value}, config=config) for value in ('false', 'true'))
        commits = sum(value for name, value in on.items() if name.startswith('epoch.commits-'))
        check(commits > 2, f'only {commits} commits')
        # One write of the data and one of the pointer, at least, for each epoch; in femtoseconds
        minimum = commits * 2 * SLOW_NS * 1000000
        latency_off, latency_on = off['commit.total-persist-latency'], on['commit.total-persist-latency']
        check(latency_off < minimum / 2, f'without the option: {latency_off} fs for {commits} epochs')
        check(latency_on >= minimum, f'with the option: {latency_on} fs for {commits} epochs, less than {minimum}')
    return case


# Writes held in the queue until a writer is free; and a write buffer of 4 blocks below the last-level cache
FRFCFS: Options = {'perf_model/dram/write_queue/scheduler': 'frfcfs'}
BUFFER: Options = {'perf_model/l3_cache/write_buffer/mode': 'finite', 'perf_model/l3_cache/write_buffer/num_entries': 4}

CASES: dict[str, Callable[[Runner], None]] = {
    **{f'states-{protocol}': harness('states', protocol, 1) for protocol in PROTOCOLS},
    **{f'two-cores-{protocol}': harness('two-cores', protocol, 2) for protocol in PROTOCOLS},
    **{f'threshold-{protocol}': harness('threshold', protocol, 1, HALF) for protocol in PROTOCOLS},
    'order': harness('order', 'mesi', 1),
    'locks': harness('locks', 'mesi', 1),
    **{f'stress-{cores}-{protocol}': harness('stress', protocol, cores) for cores in (1, 2, 4) for protocol in PROTOCOLS},
    **{f'stress-timeouts-{cores}-{protocol}': harness('stress-timeouts', protocol, cores, HALF) for cores in (1, 2, 4) for protocol in PROTOCOLS},
    **{f'stress-directory-{protocol}': harness('stress-timeouts', protocol, 4, HALF, SMALL_DIRECTORY) for protocol in PROTOCOLS},
    **{f'cache-threshold-{protocol}': harness('cache-threshold', protocol, 1, {'perf_model/l3_cache/cache_threshold': 0.75}) for protocol in PROTOCOLS},
    'both-thresholds': harness('both-thresholds', 'mesi', 1, {'perf_model/l3_cache/cache_threshold': 16 / 1024}),
    **{f'stress-cache-{cores}-{protocol}': harness('stress-cache', protocol, cores, CACHE) for cores in (1, 2, 4) for protocol in PROTOCOLS},
    **{f'stress-cache-directory-{protocol}': harness('stress-cache', protocol, 4, CACHE, SMALL_DIRECTORY) for protocol in PROTOCOLS},
    **{f'counters-{protocol}': harness('counters', protocol, 2, BOTH) for protocol in PROTOCOLS},
    **{f'counters-directory-{protocol}': harness('counters', protocol, 2, BOTH, SMALL_DIRECTORY) for protocol in PROTOCOLS},
    'trace-off': trace_off,
    'trace-set': trace_set,
    'trace-threshold': trace_threshold,
    'trace-cache-threshold': trace_cache_threshold,
    'trace-time': trace_limit('max_interval_time', EPOCH_NS, 'periodic_time'),
    'trace-instructions': trace_limit('max_interval_instructions', EPOCH_INSTRUCTIONS, 'periodic_instructions'),
    **{f'live-{protocol}': live(protocol) for protocol in PROTOCOLS},
    # The same coherence cases with persist/mode = paced
    **{f'{name}-states-{protocol}': harness('states', protocol, 1, DRAIN, options)
       for name, options in (('frfcfs', FRFCFS), ('buffer', BUFFER)) for protocol in PROTOCOLS},
    **{f'{name}-drain-stress-{protocol}': harness('stress-timeouts', protocol, 4, HALF, DRAIN, options)
       for name, options in (('frfcfs', FRFCFS), ('buffer', BUFFER)) for protocol in PROTOCOLS},
    **{f'{name}-burst-stress-{protocol}': harness('stress-timeouts', protocol, 4, HALF, options)
       for name, options in (('frfcfs', FRFCFS), ('buffer', BUFFER)) for protocol in PROTOCOLS},
    **{f'frfcfs-drain-live-{protocol}': live(protocol, DRAIN, FRFCFS) for protocol in PROTOCOLS},
    **{f'buffer-drain-live-{protocol}': live(protocol, DRAIN, BUFFER) for protocol in PROTOCOLS},
    'buffer-live-mesi': live('mesi', BUFFER),
    'drain-pacing': harness('pacing', 'mesi', 1, DRAIN),
    # A write buffer larger than the queue does not let more writes in flight
    'drain-pacing-buffer': harness('pacing', 'mesi', 1, DRAIN, BUFFER, {'perf_model/l3_cache/write_buffer/num_entries': 16}),
    'drain-stall': harness('stall', 'mesi', 1, DRAIN, {'perf_model/dram/write_queue/parallel_writes': 1}),
    **{f'drain-states-{protocol}': harness('states', protocol, 1, DRAIN) for protocol in PROTOCOLS},
    **{f'drain-two-cores-{protocol}': harness('two-cores', protocol, 2, DRAIN) for protocol in PROTOCOLS},
    **{f'drain-counters-{protocol}': harness('counters', protocol, 2, BOTH, DRAIN) for protocol in PROTOCOLS},
    **{f'drain-stress-{cores}-{protocol}': harness('stress', protocol, cores, DRAIN, {PERSIST + 'order': order})
       for cores in (1, 2, 4) for protocol, order in zip(PROTOCOLS, itertools.cycle(ORDERS))},
    **{f'drain-stress-timeouts-{protocol}': harness('stress-timeouts', protocol, 4, HALF, DRAIN) for protocol in PROTOCOLS},
    **{f'drain-stress-directory-{protocol}': harness('stress-timeouts', protocol, 4, HALF, SMALL_DIRECTORY, DRAIN) for protocol in PROTOCOLS},
    **{f'drain-stress-cache-{protocol}': harness('stress-cache', protocol, 4, CACHE, DRAIN) for protocol in PROTOCOLS},
    **{f'drain-live-{protocol}': live(protocol, DRAIN) for protocol in PROTOCOLS},
    'persist-background': persist_in_background(),
    'persist-background-frfcfs': persist_in_background('nvm_banks', {'perf_model/dram/write_queue/scheduler': 'frfcfs'}),
    'persist-background-banks': persist_in_background('nvm_banks'),
    'persist-at-cells': persist_at_cells(banks=False),
    'persist-at-cells-banks': persist_at_cells(banks=True),
    'error-persist-no-queue': error('persist_at_cells needs perf_model/dram/write_queue/enabled', {PERSIST_AT_CELLS: 'true', 'perf_model/dram/write_queue/enabled': 'false'}),
    'error-dram': error('DONUTS needs an NVM as main memory', memory='dram'),
    'error-dram-cache': error('DONUTS does not support perf_model/dram/cache', memory='dram-cache'),
    'error-hybrid': error('DONUTS does not support perf_model/hybrid', memory='hybrid'),
    'error-nuca': error('DONUTS does not support perf_model/nuca', config='nuca-cache'),
    'error-direct-access': error('DONUTS does not support perf_model/dram/direct_access', {'perf_model/dram/direct_access': 'true'}),
    'error-write-through': error('DONUTS needs a last-level cache that is write-back', {'perf_model/l3_cache/writethrough': '1'}),
    'error-perfect': error('DONUTS needs a last-level cache that is write-back', {'perf_model/l3_cache/perfect': 'true'}),
    'error-two-llcs': error('DONUTS needs a single last-level cache', cores=8),
    'error-domains': error('DONUTS needs a single epoch domain', {'epoch/shared_cores': 1}, cores=2),
    'error-threshold': error('Invalid perf_model/l3_cache/cache_set_threshold', {'perf_model/l3_cache/cache_set_threshold': 0}),
    'error-cache-threshold-zero': error('Invalid perf_model/l3_cache/cache_threshold', {'perf_model/l3_cache/cache_threshold': 0}),
    'error-cache-threshold-large': error('Invalid perf_model/l3_cache/cache_threshold', {'perf_model/l3_cache/cache_threshold': 1.5}),
    'error-payload': error('DONUTS does not support the writeback of MMU payloads', harness_case='payload'),
    'error-foreign-commit': error('can only be committed by its CommitCntlr', harness_case='foreign-commit'),
}


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=CASES, help='run a single case')
    ap.add_argument('--build-dir', type=pathlib.Path, default=SNIPER_ROOT / 'build' / 'default',
                    help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    names = [name for name in CASES if args.case in (None, name)]
    log = RunLog('commit')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-commit-', delete=not args.failfast) as tmp:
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
