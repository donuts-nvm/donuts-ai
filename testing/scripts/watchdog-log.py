"""
Test fixture: log, in callback order, every moment at which a watchdog can fire
and every watchdog event.  testing/test_watchdog.py recomputes the expected
events from the former and compares them with the latter.

Output: <outdir>/watchdog.log, one "<kind> <value>" per line:
  B <fs>      HOOK_PERIODIC      barrier time
  I <icount>  HOOK_PERIODIC_INS  instructions reported so far by all cores
  T <fs>      HOOK_WATCHDOG_TIME
  N <icount>  HOOK_WATCHDOG_INS  instructions executed by all cores
"""

import os

import sim


class WatchdogLog:
  def setup(self, args):
    self.out = open(os.path.join(sim.config.output_dir, 'watchdog.log'), 'w')

  def log(self, kind, value):
    self.out.write('%s %d\n' % (kind, value))

  def hook_periodic(self, time):
    self.log('B', time)

  def hook_periodic_ins(self, icount):
    self.log('I', icount)

  def hook_watchdog_time(self, time):
    self.log('T', time)

  def hook_watchdog_ins(self, icount):
    self.log('N', icount)

  def hook_sim_end(self):
    self.out.close()


sim.util.register(WatchdogLog())
