"""
Test fixture: log the epoch events as a script receives them, for
testing/test_epoch.py to compare with what the C++ hooks received.

Output: <outdir>/epoch-script.log, one "<kind> <domain> <eid> <fs> <reason>" per line.
"""

import os

import sim


class EpochLog:
  def setup(self, args):
    self.out = open(os.path.join(sim.config.output_dir, 'epoch-script.log'), 'w')

  def log(self, kind, domain, eid, reason, time):
    self.out.write('%s %d %d %d %s\n' % (kind, domain, eid, time, reason or '-'))

  def hook_epoch_start(self, *event):
    self.log('S', *event)

  def hook_epoch_end(self, *event):
    self.log('E', *event)

  def hook_epoch_committed(self, *event):
    self.log('C', *event)

  def hook_epoch_persisted(self, *event):
    self.log('P', *event)

  def hook_epoch_timeout(self, *event):
    self.log('T', *event)

  def hook_sim_end(self):
    self.out.close()


sim.util.register(EpochLog())
