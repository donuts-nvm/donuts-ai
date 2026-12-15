#!/usr/bin/env python3
"""
Regression tests for the epoch manager and for the watchdogs that limit epochs.

  unit-*       VersionedDomain alone (testing/epoch/versioned_domain_test.cc):
               every short sequence of operations and long random ones against a
               reference model, and concurrent ones under ThreadSanitizer
  mechanism-*  the simulator as it is, with each mechanism selected
  domains-*    how [epoch] divides the cores
  scheme-*     epoch_harness.cc inside a real simulation, with the epoch scheme
               of the published mechanisms
  timeout-*    when the limits of an epoch are reached
  hooks-*      requests made from within the epoch hooks, and other watchdogs
               restarted by them
  error-*      invalid configuration and misuse must end the simulation

The harness logs every moment at which a watchdog can act next to the epoch
events; the events that had to happen are recomputed here from the former.

Usage:
  python3 testing/test_epoch.py                     # all cases
  python3 testing/test_epoch.py --case scheme-picl  # one case
  python3 testing/test_epoch.py --build-dir build/x86-sde-debug
"""

import argparse
import collections
import os
import pathlib
import re
import shlex
import shutil
import sqlite3
import subprocess
import sys
import tempfile
import time
from typing import Callable, NamedTuple

from common.failfast import FailFast, add_argument as add_failfast
from common.runlog import RunLog

HERE = pathlib.Path(__file__).resolve().parent
SNIPER_ROOT = HERE.parent
FIXTURE = HERE / 'scripts' / 'epoch-log.py'
TIMEOUT_S = 900
FS_PER_NS = 10**6
QUANTUM_NS = 100
INS_GLOBAL = 10000
INS_PER_CORE = 1000
BLOCK_SLACK = 500       # a basic block is counted whole
REASONS = ['periodic_time', 'periodic_instructions', 'cache_set_threshold', 'cache_threshold',
           'log_space', 'write_count', 'io_barrier', 'persist_barrier', 'remote_epoch']


class CheckFailed(Exception):
    pass


def require(condition: object, message: str) -> None:
    if not condition:
        raise CheckFailed(message)


class Deadline:
    """First check at or after each multiple of the interval since the last restart."""

    def __init__(self, interval: int):
        self.interval = interval
        self.next = None

    def restart(self, now: int) -> None:
        self.next = now + self.interval if self.interval else None

    def check(self, now: int) -> bool:
        if self.next is None or now < self.next:
            return False
        self.next += ((now - self.next) // self.interval + 1) * self.interval
        return True


class Domain:
    def __init__(self, cores: list[int]):
        self.cores = cores
        self.current = 0
        self.ending = 0                 # epoch between its end and its commit
        self.started: dict[int, tuple[int, int]] = {}
        self.pending: list[int] = []
        self.persisted = 0              # recomputed getPersistedEID()
        self.max_pending = 0
        self.commits = collections.Counter()
        self.dependences = collections.defaultdict(list)
        self.timeouts = collections.Counter()


class Replay:
    """Follows the log and checks what holds for every scenario."""

    def __init__(self, path: pathlib.Path, case: 'Case'):
        self.case = case
        self.domains: list[Domain] = []
        self.deadlines: list[Deadline] = []     # time
        self.ideadlines: list[Deadline] = []    # instructions
        self.due: set[tuple[int, str]] = set()  # timeouts that must come before the next check
        self.recoverable = 0
        self.observes = self.jumps = 0
        self.events = []
        self.barriers = 0
        self.exact = case.scenario != 'concurrent'
        self.finished = False
        self.dogs = {}
        self.dog_due: set[str] = set()
        self.dog_events = collections.Counter()
        for self.number, line in enumerate(path.read_text().splitlines(), 1):
            kind, *fields = line.split()
            try:
                getattr(self, 'on_' + kind)(*fields)
            except CheckFailed as e:
                raise CheckFailed(f'line {self.number} "{line}": {e}') from None
        require(self.finished, 'the log is incomplete')
        require(self.barriers > 100, 'workload too short')

    def limit(self, values, domain):
        return values[min(domain, len(values) - 1)]

    # --- configuration and checks
    def on_G(self, domain, *cores):
        d = len(self.domains)
        require(int(domain) == d, 'domains out of order')
        self.domains.append(Domain([int(c) for c in cores]))
        self.deadlines.append(Deadline(self.limit(self.case.time_ns, d) * FS_PER_NS))
        self.ideadlines.append(Deadline(self.limit(self.case.instructions, d)))

    def on_X(self, *text):
        raise CheckFailed('harness check failed')

    def check_done(self):
        require(not self.due, f'missing timeouts: {self.due}')
        require(not self.dog_due, f'missing watchdog events: {self.dog_due}')

    def on_B(self, now):
        now = int(now)
        self.barriers += 1
        if self.exact:
            self.check_done()
            self.due = {(d, 'periodic_time') for d, deadline in enumerate(self.deadlines) if deadline.check(now)}
        self.dog_due = {name for name, deadline in self.dogs.items() if deadline.check(now)}

    def on_I(self, domain, icount):
        # One core reports exactly what it executed. Others go on executing meanwhile, so only the
        # bounds checked by on_T() hold
        if self.exact and self.case.cores == 1:
            self.check_done()
            if self.ideadlines[int(domain)].check(int(icount)):
                self.due = {(int(domain), 'periodic_instructions')}

    def on_Z(self, domains):
        self.check_done()
        require(int(domains) == len(self.domains), 'number of domains')
        self.finished = True

    # --- epoch events
    def event(self, kind, domain, eid, now, reason):
        self.events.append((kind, domain, eid, now, reason))
        return self.domains[int(domain)], int(eid), int(now)

    def on_S(self, domain, eid, now, reason, icount):
        d, eid, now = self.event('S', domain, eid, now, reason)
        require(reason == '-', 'start with a reason')
        require(d.current == 0 or now == d.committed, 'start and previous commit at different moments')
        require(not d.ending, 'start before the commit of the previous epoch')
        if d.current == 0:
            require(eid == 1, 'the first epoch is not 1')
        elif d.last_reason == 'remote_epoch' or self.case.scenario == 'nested':
            require(eid > d.current, 'epoch numbers must grow')
            self.jumps += eid > d.current + 1
        else:
            # Another thread's observe() is the only other way to skip numbers
            require(eid == d.current + 1, f'epoch {d.current} followed by {eid}')
        if not d.pending:
            d.persisted = eid - 1
        d.current = eid
        d.started[eid] = now, int(icount)
        index = int(domain)
        self.deadlines[index].restart(now)
        self.ideadlines[index].restart(int(icount))
        self.due = {due for due in self.due if due[0] != index}

    def on_E(self, domain, eid, now, reason, icount):
        d, eid, now = self.event('E', domain, eid, now, reason)
        require(eid == d.current and not d.ending, 'end of an epoch that is not executing')
        require(reason in REASONS, 'unknown reason')
        d.ending, d.last_reason = eid, reason

    def on_C(self, domain, eid, now, reason, icount):
        d, eid, now = self.event('C', domain, eid, now, reason)
        require(eid == d.ending and reason == d.last_reason, 'commit without the end of the same epoch')
        d.ending, d.committed = 0, now
        d.pending.append(eid)
        d.max_pending = max(d.max_pending, len(d.pending))
        d.commits[reason] += 1

    def on_P(self, domain, eid, now, reason, icount):
        d, eid, now = self.event('P', domain, eid, now, reason)
        require(reason == '-', 'persisted with a reason')
        require(d.pending and d.pending[0] == eid, f'persisted out of order, pending: {d.pending[:5]}')
        for source, source_eid in d.dependences[eid]:
            require(self.domains[source].persisted >= source_eid,
                    f'persisted before epoch {source_eid} of domain {source}')
        d.pending.pop(0)
        # While the commit's own hooks run, the start that tells the next number is still to come
        d.persisted = (d.pending[0] if d.pending else max(d.current, eid + 1)) - 1

    def on_T(self, domain, eid, now, reason, icount):
        d, eid, now = self.event('T', domain, eid, now, reason)
        index = int(domain)
        d.timeouts[reason] += 1
        by_time = reason == 'periodic_time'
        require(by_time or reason == 'periodic_instructions', 'unexpected reason')
        require(self.limit(self.case.time_ns if by_time else self.case.instructions, index), 'timeout of a disabled limit')
        if self.exact:
            require(eid == d.current, 'timeout of an epoch that is not executing')
        require(eid in d.started, 'timeout before the start of the epoch')
        start, istart = d.started[eid]
        if by_time:
            require(now - start >= self.limit(self.case.time_ns, index) * FS_PER_NS,
                    f'timeout after only {(now - start) // FS_PER_NS} ns')
        else:
            slack = 0 if self.case.cores == 1 else BLOCK_SLACK * self.case.cores
            interval = self.limit(self.case.instructions, index)
            elapsed = int(icount) - istart
            require(elapsed >= interval - slack, f'timeout after only {elapsed} instructions')
            if self.case.scenario != 'timeout-ignored':
                late = INS_GLOBAL + self.case.cores * (INS_PER_CORE + 2 * BLOCK_SLACK)
                require(elapsed <= interval + late, f'timeout only after {elapsed} instructions')
        if self.exact and (by_time or self.case.cores == 1):
            require((index, reason) in self.due, 'unexpected timeout')
            self.due.discard((index, reason))

    # --- relations between domains
    def on_D(self, domain, eid, source, source_eid):
        self.domains[int(domain)].dependences[int(eid)].append((int(source), int(source_eid)))

    def on_O(self, domain, remote, after):
        d = self.domains[int(domain)]
        require(int(after) == d.current >= int(remote), f'epoch {d.current} after observing {remote}')
        self.observes += 1

    def on_R(self, eid):
        require(int(eid) == min(d.persisted for d in self.domains), 'recoverable epoch is not the minimum')
        require(int(eid) >= self.recoverable, 'the recoverable epoch went back')
        self.recoverable = int(eid)

    # --- separate watchdogs, all by time except the one that checks both limits
    DOG_INTERVAL = {'free': 900, 'temporary': 300}

    def on_A(self, name, now):
        self.dog_due.discard(name)
        if int(now) < 0:
            del self.dogs[name]
            return
        self.dogs[name] = Deadline(self.DOG_INTERVAL.get(name, 700) * FS_PER_NS)
        self.dogs[name].restart(int(now))

    def on_W(self, name, trigger, now):
        self.dog_events[name, trigger] += 1
        if trigger == 't':
            # Created at this very barrier, its check may come after the creation: never early anyway
            require(name in self.dog_due, 'unexpected watchdog event')
            self.dog_due.discard(name)

    # --- summary
    def count(self, kind):
        return sum(event[0] == kind for event in self.events)


def check_picl(r: Replay) -> None:
    d, = r.domains
    require(d.max_pending == 4, f'{d.max_pending} pending epochs, expected ACS-gap + 1')
    require(d.commits['io_barrier'] >= 3 and d.commits['periodic_instructions'] + d.commits['periodic_time'] >= 5, f'{d.commits}')


def check_overlap(r: Replay) -> None:
    d, = r.domains
    require(d.max_pending == 1, f'{d.max_pending} pending epochs')
    require(d.timeouts['periodic_time'] > d.commits['periodic_time'] > 10, 'no commit had to wait for the previous one')


def check_safetynet(r: Replay) -> None:
    require(max(d.max_pending for d in r.domains) == 4, 'the limit of four checkpoints was not reached')
    require(r.recoverable > 5, 'the recovery point did not advance')


def check_nvoverlay(r: Replay) -> None:
    require(r.observes > 20 and r.jumps > 0, f'{r.observes} observations, {r.jumps} jumps')
    require(sum(d.commits['remote_epoch'] for d in r.domains) > 10, 'epochs not advanced by coherence')
    require(len({d.current for d in r.domains}) > 1 or r.recoverable > 3, 'domains never diverged')
    require(r.recoverable > 3, 'the recoverable epoch did not advance')


def check_persist_buffers(r: Replay) -> None:
    require(sum(len(v) for d in r.domains for v in d.dependences.values()) > 100, 'few dependences')
    require(r.count('P') > 100, 'few persisted epochs')
    require(max(d.max_pending for d in r.domains) > 3, 'no simultaneous epochs')


def check_interaction_sets(r: Replay) -> None:
    alone = together = 0
    sets = collections.Counter(now for kind, _, _, now, _ in r.events if kind == 'C')
    for size in sets.values():
        alone += size == 1
        together += 1 < size
    require(alone and together, f'{alone} single commits, {together} of sets')


def check_commit_all(r: Replay) -> None:
    require(len({d.current for d in r.domains}) == 1 and r.domains[0].current > 5, 'domains in different epochs')


def check_concurrent(r: Replay) -> None:
    d, = r.domains
    require(d.commits['cache_threshold'] > 20 and d.commits['periodic_time'] > 0, f'{d.commits}')


def check_nested(r: Replay) -> None:
    d, = r.domains
    require(r.jumps > 1 and d.commits['remote_epoch'] > 0, 'no nested observation took effect')


def check_watchdogs(r: Replay) -> None:
    expected = {'start', 'end', 'committed', 'persisted', 'timeout', 'free', 'temporary'}
    seen = {name for name, _ in r.dog_events}
    require(seen == expected, f'watchdogs without events: {expected - seen}')
    require(r.dog_events['free', 'i'] > 2, 'no event by instructions')


def check_timeouts(*reasons: str) -> Callable[[Replay], None]:
    def check(r: Replay) -> None:
        for index, d in enumerate(r.domains):
            for reason in REASONS[:2]:
                if reason in reasons:
                    require(d.timeouts[reason] >= 3, f'domain {index}: {d.timeouts[reason]} timeouts by {reason}')
                else:
                    require(not d.timeouts[reason], f'domain {index}: unexpected timeouts by {reason}')
    return check


def check_ignored(r: Replay) -> None:
    check_timeouts('periodic_time', 'periodic_instructions')(r)
    require(r.domains[0].current == 1 and not r.count('C'), 'a timeout must not commit by itself')


def check_nothing(r: Replay) -> None:
    require(len(r.events) == len(r.domains), 'events besides the start of the first epoch')


def check_per_domain(r: Replay) -> None:
    require(not r.domains[0].timeouts, 'the domain without limit timed out')
    require(r.domains[1].commits['periodic_time'] > 1.5 * r.domains[2].commits['periodic_time'] > 0, 'limits not applied per domain')


class Case(NamedTuple):
    name: str
    scenario: str = 'idle'
    check: Callable[[Replay], None] = lambda r: None
    cores: int = 1
    time_ns: tuple[int, ...] = (0,)
    instructions: tuple[int, ...] = (0,)
    epoch: str = ''                             # further lines of the [epoch] section
    settings: tuple[str, ...] = ()              # further settings, as in run-sniper -g
    sizes: tuple[int, ...] | None = None        # expected cores in each domain
    error: str | None = None                    # text the run must abort with


TIME, INS = 'periodic_time', 'periodic_instructions'
L2_PAIRS = ('perf_model/l2_cache/shared_cores=2',)
CASES = [
    Case('domains-default', cores=8, sizes=(8,), check=check_nothing),
    Case('domains-one-core', cores=1, sizes=(1,)),
    Case('domains-per-core', cores=8, epoch='shared_cores = 1', sizes=(1,) * 8),
    Case('domains-pairs', cores=8, epoch='shared_cores = 2', sizes=(2,) * 4),
    Case('domains-unequal', cores=8, epoch='shared_cores = 1,3,4', sizes=(1, 3, 4)),
    Case('domains-all-explicit', cores=8, epoch='shared_cores = 8', sizes=(8,)),
    Case('domains-l1', cores=8, epoch='similar_to_level = 1', sizes=(1,) * 8),
    Case('domains-l2', cores=8, epoch='similar_to_level = 2', settings=L2_PAIRS, sizes=(2,) * 4),
    Case('domains-l3', cores=8, epoch='similar_to_level = 3', sizes=(4, 4)),

    Case('scheme-picl', 'picl', check_picl, cores=4, time_ns=(2000,), instructions=(50000,)),
    Case('scheme-thynvm-jass', 'overlap', check_overlap, cores=4, time_ns=(1000,)),
    Case('scheme-safetynet', 'safetynet', check_safetynet, cores=4, time_ns=(500,), epoch='shared_cores = 1'),
    Case('scheme-nvoverlay', 'nvoverlay', check_nvoverlay, cores=8, time_ns=(2000, 3000, 5000, 0),
         instructions=(0, 0, 0, 20000), epoch='similar_to_level = 2', settings=L2_PAIRS),
    Case('scheme-hops-asap-lb', 'persist-buffers', check_persist_buffers, cores=4, epoch='shared_cores = 1'),
    Case('scheme-rebound', 'interaction-sets', check_interaction_sets, cores=8,
         time_ns=(1100, 1300, 1700, 1900, 2300, 2900, 3100, 3700), epoch='shared_cores = 1'),
    Case('scheme-commit-all', 'commit-all', check_commit_all, cores=8, epoch='shared_cores = 2'),
    Case('scheme-donuts-concurrent', 'concurrent', check_concurrent, cores=4, time_ns=(QUANTUM_NS,)),

    Case('timeout-none', 'commit', check_nothing),
    Case('timeout-time', 'commit', check_timeouts(TIME), time_ns=(1000,)),
    Case('timeout-time-minimum', 'commit', check_timeouts(TIME), time_ns=(QUANTUM_NS,)),
    Case('timeout-time-not-multiple', 'commit', check_timeouts(TIME), time_ns=(1050,)),
    Case('timeout-instructions', 'commit', check_timeouts(INS), instructions=(25000,)),
    Case('timeout-instructions-minimum', 'commit', check_timeouts(INS), instructions=(INS_GLOBAL,)),
    Case('timeout-both', 'commit', check_timeouts(TIME, INS), time_ns=(10000,), instructions=(INS_GLOBAL,)),
    Case('timeout-ignored', 'timeout-ignored', check_ignored, time_ns=(1700,), instructions=(25000,)),
    Case('timeout-per-domain', 'commit', check_per_domain, cores=3, time_ns=(0, 1000, 2000), epoch='shared_cores = 1'),

    Case('hooks-nested', 'nested', check_nested, time_ns=(500,)),
    Case('hooks-watchdogs', 'watchdogs', check_watchdogs, cores=4, time_ns=(1000,)),

    Case('error-domains-left-over', cores=8, epoch='shared_cores = 3', error='Invalid epoch domains'),
    Case('error-domains-too-large', cores=8, epoch='shared_cores = 9', error='Invalid epoch/shared_cores'),
    Case('error-domains-negative', cores=8, epoch='shared_cores = -1', error='Invalid epoch/shared_cores'),
    Case('error-level-too-high', cores=8, epoch='similar_to_level = 4', error='Invalid epoch/similar_to_level'),
    Case('error-level-and-cores', cores=8, epoch='similar_to_level = 2\nshared_cores = 2', error='Set either epoch/shared_cores'),
    Case('error-time-too-short', time_ns=(QUANTUM_NS - 1,), error='epoch/max_interval_time'),
    Case('error-time-negative', time_ns=(-1,), error='Invalid epoch/max_interval_time'),
    Case('error-time-overflow', time_ns=(2**62,), error='Invalid epoch/max_interval_time'),
    Case('error-time-without-barrier', time_ns=(1000,), settings=('clock_skew_minimization/scheme=none',),
         error='epoch/max_interval_time'),
    Case('error-instructions-too-short', instructions=(INS_GLOBAL - 1,), error='epoch/max_interval_instructions'),
    Case('error-instructions-negative', instructions=(-1,), error='Invalid epoch/max_interval_instructions'),
    Case('error-persist-current', 'persist-current', error='persisted before its commit'),
    Case('error-persist-early', 'persist-early', cores=2, epoch='shared_cores = 1', error='persisted before an epoch it depends on'),
    Case('error-depend-uncommitted', 'depend-uncommitted', cores=2, epoch='shared_cores = 1', error='which did not commit it'),
    Case('error-depend-itself', 'depend-itself', error='cannot depend on epoch'),
    Case('error-start-twice', 'start-twice', error='already started'),
    Case('error-commit-before-start', 'commit-before-start', error='was not started'),
]

# name: (g++ options, arguments of the test)
UNIT = {
    'unit-exhaustive': (['-O2'], ['exhaustive', '6']),
    'unit-random': (['-O1', '-fsanitize=address,undefined'], ['random', '500']),
    'unit-threads': (['-O1', '-fsanitize=thread'], ['threads', '5']),
    'unit-speed': (['-O2'], ['speed']),
}


MECHANISMS = {'mechanism-none': 'none', 'mechanism-donuts': 'donuts'}


def run_unit(name: str, workdir: pathlib.Path) -> str | None:
    options, args = UNIT[name]
    exe = workdir / name
    common = SNIPER_ROOT / 'common'
    proc = subprocess.run(['g++', '-std=c++23', '-Wall', '-Wextra', '-Werror', '-g', *options, '-pthread',
                           f'-I{common}/crash_consistency', f'-I{common}/misc', '-o', str(exe),
                           str(HERE / 'epoch' / 'versioned_domain_test.cc'),
                           str(common / 'crash_consistency' / 'versioned_domain.cc')],
                          text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if proc.returncode:
        return f'does not compile:\n{proc.stdout[-2000:]}'
    proc = subprocess.run([str(exe), *args], text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
    if proc.returncode:
        return f'exit code {proc.returncode}:\n{proc.stdout[-2000:]}'
    print('    ' + proc.stdout.strip())
    return None


def build_harness(build: pathlib.Path, workdir: pathlib.Path, harness_source: pathlib.Path | None = None) -> pathlib.Path:
    """Link a harness (that of the epochs by default) into a copy of the simulator; return its build directory."""
    harness_source = harness_source or HERE / 'epoch' / 'epoch_harness.cc'
    target = workdir / 'build'
    (target / 'lib').mkdir(parents=True)
    shutil.copytree(build / 'config', target / 'config')
    source = SNIPER_ROOT / 'common' / 'crash_consistency' / 'epoch_manager.cc'

    def command(output: str) -> list[str]:
        lines = subprocess.run(['ninja', '-t', 'commands', '-s', output], cwd=build, check=True, text=True,
                               stdout=subprocess.PIPE).stdout.strip().splitlines()
        return shlex.split(lines[-1])

    objects = subprocess.run(['ninja', '-t', 'targets', 'all'], cwd=build, check=True, text=True,
                             stdout=subprocess.PIPE).stdout
    compiled = re.search(r'^(\S*epoch_manager\.cc\.o):', objects, re.M)[1]
    harness = workdir / 'epoch_harness.o'
    compile_command = command(compiled)
    # Without the dependency files, which belong to the build directory
    del compile_command[compile_command.index('-MT'):compile_command.index('-MF') + 2]
    words = [str(harness_source) if w == str(source) else str(harness) if w == compiled else w
             for w in compile_command if w != '-MD']
    subprocess.run(words, cwd=build, check=True)
    # ": && <linker> ... && <post-build steps>", relative to the build directory
    words = command('lib/sniper')
    link = words[2:words.index('&&', 2)]
    link = [w for w in link if '--dependency-file' not in w]
    output = link.index('-o') + 1
    link[output] = str(target / 'lib' / 'sniper')
    link[output + 1:output + 1] = [str(harness), '-Wl,--wrap=_ZN12EpochManager6createEv']
    subprocess.run(link, cwd=build, check=True)
    return target


def read_stats(out: pathlib.Path) -> dict[tuple[str, int], int]:
    files = list(out.rglob('sim.stats.sqlite3'))
    require(len(files) == 1, f'{len(files)} statistics files')
    with sqlite3.connect(files[0]) as db:
        return {(metric, core): value for metric, core, value in db.execute(
            "SELECT n.metricname, v.core, v.value FROM `values` v JOIN names n USING (nameid) "
            "JOIN prefixes p USING (prefixid) WHERE p.prefixname = 'stop' AND n.objectname = 'epoch'")}


def check_stats(stats: dict[tuple[str, int], int], r: Replay) -> None:
    """The statistics must tell the same as the log (zeros are not stored)."""
    for index, d in enumerate(r.domains):
        expected = {'current_eid': d.current, 'persisted_eid': d.persisted, 'max_pending': d.max_pending,
                    **{f'commits-{reason}': d.commits[reason] for reason in REASONS}}
        for metric, value in expected.items():
            got = stats.get((metric, index), 0)
            require(got == value, f'statistic epoch.{metric}[{index}] is {got}, the log has {value}')


def run_case(case: Case, app: pathlib.Path, workdir: pathlib.Path, build: pathlib.Path) -> str | None:
    workdir.mkdir()
    config = workdir / 'epoch.cfg'
    config.write_text('[epoch]\nmax_interval_time = %s\nmax_interval_instructions = %s\n%s\n' % (
        ','.join(map(str, case.time_ns)), ','.join(map(str, case.instructions)), case.epoch))
    out, log = workdir / 'out', workdir / 'epoch.log'
    cmd = [str(SNIPER_ROOT / 'run-sniper'), '-d', str(out), '-n', str(case.cores), '-c', 'gainestown',
           '-c', str(config), '-s', str(FIXTURE), f'--build-dir={build}']
    for setting in (f'clock_skew_minimization/barrier/quantum={QUANTUM_NS}',
                    f'core/hook_periodic_ins/ins_global={INS_GLOBAL}',
                    f'core/hook_periodic_ins/ins_per_core={INS_PER_CORE}',
                    'scheduler/type=pinned', *case.settings):
        cmd += ['-g', f'--{setting}']
    cmd += ['--', str(app)]
    try:
        proc = subprocess.run(cmd, cwd=workdir, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=TIMEOUT_S, env={**os.environ, 'EPOCH_SCENARIO': case.scenario, 'EPOCH_LOG': str(log)})
    except subprocess.TimeoutExpired:
        return f'timed out after {TIMEOUT_S}s'
    (workdir / 'run.log').write_text(proc.stdout)

    if case.error:
        if proc.returncode == 0:
            return 'the run completed, but it had to abort'
        if not re.search(r'ERROR.*' + re.escape(case.error), proc.stdout):
            return f'aborted without the error "{case.error}":\n{proc.stdout[-2000:]}'
        return None
    if proc.returncode != 0:
        return f'exit code {proc.returncode}:\n{proc.stdout[-2000:]}'
    try:
        replay = Replay(log, case)
        if case.sizes:
            require(tuple(len(d.cores) for d in replay.domains) == case.sizes, 'wrong domains')
        require([c for d in replay.domains for c in d.cores] == list(range(case.cores)), 'a core is missing or repeated')
        case.check(replay)
        check_stats(read_stats(out), replay)
        scripts = [tuple(line.split()) for path in out.rglob('epoch-script.log') for line in path.read_text().splitlines()]
        # Not in the same order: events raised within a hook reach the script first
        require(sorted(scripts) == sorted(replay.events), f'the script got {len(scripts)} events, the simulator raised {len(replay.events)}')
    except CheckFailed as e:
        return str(e)
    print('    %d domains; %s; %d barriers' % (len(replay.domains), ', '.join(
        f'{replay.count(kind)} {name}' for kind, name in
        (('S', 'started'), ('C', 'committed'), ('P', 'persisted'), ('T', 'timeouts'))), replay.barriers))
    return None


def run_mechanism(mechanism: str, app: pathlib.Path, workdir: pathlib.Path, build: pathlib.Path) -> str | None:
    """The simulator itself, without the harness: epochs exist only if a mechanism is selected."""
    interval = 1000
    out = workdir / f'mechanism-{mechanism}'
    proc = subprocess.run([str(SNIPER_ROOT / 'run-sniper'), '-d', str(out), '-n', '1', '-c', 'gainestown',
                           '-c', 'memory_organizations/nvm', '-s', str(FIXTURE),
                           f'--build-dir={build}', '-g', f'--crash_consistency/mechanism={mechanism}',
                           '-g', f'--epoch/max_interval_time={interval}', '--', str(app)],
                          text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
    if proc.returncode:
        return f'exit code {proc.returncode}:\n{proc.stdout[-2000:]}'
    try:
        logs = list(out.rglob('epoch-script.log'))
        require(len(logs) == 1, f'{len(logs)} logs')
        events = [line.split() for line in logs[0].read_text().splitlines()]
        stats = read_stats(out)
        if mechanism == 'none':
            require(not events and not stats, 'epochs without a mechanism')
            return None
        # A single domain, whose epoch is committed at each timeout. Only the moment at which it persists varies
        require(events and events[0] == ['S', '0', '1', '0', '-'], f'first event: {events[:1]}')
        count = sum(kind == 'T' for kind, *_ in events)
        expected = [event for k in range(1, count + 1) for event in
                    (*([kind, '0', str(k), str(k * interval * FS_PER_NS), 'periodic_time'] for kind in 'TEC'),
                     ['S', '0', str(k + 1), str(k * interval * FS_PER_NS), '-'])]
        require(count > 10, f'only {count} timeouts')
        require([event for event in events[1:] if event[0] != 'P'] == expected, 'unexpected events')
        require([int(eid) for kind, _, eid, *_ in events if kind == 'P'] == list(range(1, count + 1)), 'epochs not persisted')
        require(stats[('current_eid', 0)] == count + 1 and stats[('persisted_eid', 0)] == count, 'wrong statistics')
    except CheckFailed as e:
        return str(e)
    print(f'    {count} epochs, one at each {interval} ns')
    return None


def main() -> int:
    names = [*UNIT, *MECHANISMS, *(c.name for c in CASES)]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=names, help='run a single case')
    ap.add_argument('--build-dir', type=pathlib.Path, default=SNIPER_ROOT / 'build' / 'default',
                    help='build directory to test, as in run-sniper')
    ap.add_argument('--keep', action='store_true', help='keep the work directory')
    add_failfast(ap)
    args = ap.parse_args()

    names = [n for n in names if args.case in (None, n)]
    cases = {c.name: c for c in CASES}
    build = args.build_dir.resolve()
    log = RunLog('epoch')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-epoch-', delete=not (args.failfast or args.keep)) as tmp:
        work = pathlib.Path(tmp)
        app = work / 'threaded'
        subprocess.run(['gcc', '-O1', '-pthread', '-o', str(app), str(HERE / 'apps' / 'threaded.c')], check=True)
        if any(n in cases for n in names):
            harness = build_harness(build, work)
        try:
            for i, name in enumerate(names, 1):
                started = time.time()
                if name in UNIT:
                    reason = run_unit(name, work)
                elif name in MECHANISMS:
                    reason = run_mechanism(MECHANISMS[name], app, work, build)
                else:
                    reason = run_case(cases[name], app, work / name, harness)
                status = 'PASS' if reason is None else 'FAIL'
                log.record(name, time.time() - started, status)
                print(f'[{i}/{len(names)}] {status} {name}' + (f': {reason}' if reason else ''), flush=True)
                if reason:
                    failures += 1
                    if args.failfast:
                        raise FailFast(name)
        except FailFast:
            pass
        finally:
            if args.failfast or args.keep:
                print(f'work directory kept in {tmp}')
            log.finish()
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
