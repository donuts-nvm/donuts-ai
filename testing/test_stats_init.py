#!/usr/bin/env python3
"""
Regression test: every statistic starts from an initialized value.

A counter that is registered but never set to zero starts with whatever its
memory held, which is usually zero, so the error shows up in a few runs only.
MALLOC_PERTURB_ makes glibc fill the memory it hands out, and such a counter
then holds an absurd value in the 'start' snapshot of every run.

It does not prove the absence of the error: memory that comes from a cleared or
recycled block escapes the fill.

Usage:
  python3 testing/test_stats_init.py
  python3 testing/test_stats_init.py --build-dir build/x86-sde-debug
"""

import argparse
import contextlib
import os
import pathlib
import sqlite3
import subprocess
import sys
import tempfile
import time

from common.failfast import add_argument as add_failfast
from common.runlog import RunLog

SNIPER_ROOT = pathlib.Path(__file__).resolve().parent.parent
TIMEOUT_S = 600
# Native and nested translation
CONFIGS = ['gainestown', 'address_translation_schemes/baseline', 'address_translation_schemes/virt']
# No simulated quantity gets this far before the simulation starts
LIMIT = 10**6
QUERY = """
    SELECT DISTINCT n.objectname || '.' || n.metricname
    FROM `values` v JOIN names n USING (nameid) JOIN prefixes p USING (prefixid)
    WHERE p.prefixname = 'start' AND abs(v.value) > ? AND n.objectname != 'time'
    ORDER BY 1"""


def run_config(config: str, outdir: pathlib.Path, extra_args: list[str]) -> str | None:
    """Run one configuration; return None if it passed, or the reason it failed."""
    cmd = [str(SNIPER_ROOT / 'run-sniper'), '-d', str(outdir), '-n', '1', '-c', config,
           *extra_args, '--', '/bin/true']
    try:
        proc = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=TIMEOUT_S, env={**os.environ, 'MALLOC_PERTURB_': '85'})
    except subprocess.TimeoutExpired:
        return f'timed out after {TIMEOUT_S}s'
    if proc.returncode != 0:
        return f'exit code {proc.returncode}:\n{proc.stdout[-2000:]}'
    with contextlib.closing(sqlite3.connect(outdir / 'simulation' / 'sim.stats.sqlite3')) as db:
        garbage = [name for (name,) in db.execute(QUERY, (LIMIT,))]
    return f'uninitialized statistics: {", ".join(garbage)}' if garbage else None


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--build-dir', type=pathlib.Path,
                    help='build directory to test, as in run-sniper')
    add_failfast(ap)
    args = ap.parse_args()

    extra_args = [f'--build-dir={args.build_dir.resolve()}'] if args.build_dir else []
    log = RunLog('stats_init')
    failures = 0
    with tempfile.TemporaryDirectory(prefix='sniper-stats-init-', delete=not args.failfast) as tmp:
        for i, config in enumerate(CONFIGS, 1):
            started = time.time()
            reason = run_config(config, pathlib.Path(tmp) / str(i), extra_args)
            status = 'PASS' if reason is None else 'FAIL'
            log.record(config, time.time() - started, status)
            print(f'[{i}/{len(CONFIGS)}] {status} {config}' + (f': {reason}' if reason else ''),
                  flush=True)
            if reason:
                failures += 1
                if args.failfast:
                    print(f'FAILFAST: work directory kept in {tmp}')
                    break
    log.finish()
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
