#!/usr/bin/env python3
"""
Regression tests for the crash_consistency/mechanism configuration key.

The key selects the crash-consistency mechanism to simulate.  A typing mistake
must never turn into a silent run of the unmodified simulator, so every value
other than an available mechanism has to stop the run and say why.

Usage:
  python3 testing/test_crash_consistency.py                 # all cases
  python3 testing/test_crash_consistency.py --case none     # one case
  python3 testing/test_crash_consistency.py --build-dir build/x86-sde-debug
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

SNIPER_ROOT = pathlib.Path(__file__).resolve().parent.parent
TIMEOUT_S = 300
INCOMPLETE = 'only the epochs and their commits are modelled so far'


class Case(NamedTuple):
    name: str
    config: str             # contents of the .cfg passed with -c
    error: str | None       # text the run must abort with; None = must complete
    selected: str = 'none'  # mechanism that a completed run must record in sim.cfg


def mechanism(value: str) -> str:
    return f'[crash_consistency]\nmechanism = {value}\n'


NVM = '[perf_model/dram]\ntechnology = pcm\n'     # which DONUTS needs

CASES = [
    Case('default', '', None),
    Case('none', mechanism('none'), None),
    Case('none-quoted', mechanism('"none"'), None),
    Case('donuts', mechanism('donuts') + NVM, None, 'donuts'),
    Case('donuts-quoted', mechanism('"donuts"') + NVM, None, 'donuts'),
    Case('donuts-wrong-case', mechanism('DONUTS'), "Invalid crash_consistency/mechanism: 'DONUTS'"),
    Case('empty', mechanism(''), "Invalid crash_consistency/mechanism: ''"),
    Case('null', mechanism('null'), "Invalid crash_consistency/mechanism: 'null'"),
    Case('baseline', mechanism('baseline'), "Invalid crash_consistency/mechanism: 'baseline'"),
    Case('wrong-case', mechanism('NONE'), "Invalid crash_consistency/mechanism: 'NONE'"),
    Case('prefix', mechanism('non'), "Invalid crash_consistency/mechanism: 'non'"),
    Case('legacy-key', '[general]\nproject_type = donuts\n',
         'general/project_type was replaced by crash_consistency/mechanism'),
]


def run_case(case: Case, workdir: pathlib.Path, extra_args: list[str]) -> str | None:
    """Run one case; return None if it passed, or the reason it failed."""
    workdir.mkdir()
    cfg = workdir / 'case.cfg'
    cfg.write_text(case.config)
    cmd = [str(SNIPER_ROOT / 'run-sniper'), '-d', str(workdir / 'out'), '-n', '1',
           '-c', 'gainestown', '-c', str(cfg), *extra_args, '--', '/bin/true']
    try:
        proc = subprocess.run(cmd, cwd=workdir, text=True, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, timeout=TIMEOUT_S)
    except subprocess.TimeoutExpired:
        return f'timed out after {TIMEOUT_S}s'
    (workdir / 'run.log').write_text(proc.stdout)

    if case.error is None:
        if proc.returncode != 0:
            return f'exit code {proc.returncode}:\n{proc.stdout[-2000:]}'
        saved = (workdir / 'out' / 'simulation' / 'sim.cfg')
        if not saved.exists():
            return f'{saved} not written'
        section = saved.read_text().partition('[crash_consistency]')[2].partition('[')[0]
        if not re.search(rf'^mechanism\s*=\s*"?{case.selected}"?\s*$', section, re.M):
            return f'sim.cfg does not record crash_consistency/mechanism = {case.selected}'
        # Until DONUTS is complete, its results must not be taken for those of the mechanism
        if (INCOMPLETE in proc.stdout) != (case.selected == 'donuts'):
            return f'warning "{INCOMPLETE}" missing or undue'
        return None

    if proc.returncode == 0:
        return 'the run completed, but it had to abort'
    if case.error not in proc.stdout:
        return f'aborted without {case.error!r}:\n{proc.stdout[-2000:]}'
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--case', choices=[c.name for c in CASES], help='run a single case')
    ap.add_argument('--build-dir', type=pathlib.Path, help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    cases = [c for c in CASES if args.case in (None, c.name)]
    extra_args = [f'--build-dir={args.build_dir.resolve()}'] if args.build_dir else []
    log = RunLog('crash_consistency')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-crash-consistency-',
                                     delete=not args.failfast) as tmp:
        try:
            for i, case in enumerate(cases, 1):
                started = time.time()
                reason = run_case(case, pathlib.Path(tmp) / case.name, extra_args)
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
