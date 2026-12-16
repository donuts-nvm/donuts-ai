#pragma once

#include "fixed_types.h"
#include "region_cache.h"

namespace donuts
{

enum class LogStrategy
{
   LOR,// Logging-on-Read
   LOW // Logging-on-Write
};

// Chooses the logging strategy of each epoch from the history of the code region that it runs
// (thesis, subsec:DonutsPreditor and subsec:DonutsMedicao).
//
// A region is the code whose PCs share the most significant bits: pc / region_size. A small cache
// (RegionCache) holds only the regions for which the other strategy is better than the default one: a
// region that is there uses the other strategy, any other the default.
//
// Logging-on-Read is better for an epoch whose proportion of modified blocks, among those that
// Logging-on-Read would record, reaches the threshold.
class EpochPredictor
{
public:
   struct Parameters
   {
      UInt64 region_size;// bytes of code, a power of two
      double threshold;  // modified / logged_on_read from which LoR is better, in (0, 1]
      LogStrategy default_strategy;
   };

   struct Statistics
   {
      UInt64 epochs_lor   = 0;// epochs that used each strategy
      UInt64 epochs_low   = 0;
      UInt64 hits         = 0;// epochs whose region was in the cache
      UInt64 wrong_lor    = 0;// epochs that used LoR and should have used LoW
      UInt64 wrong_low    = 0;
      UInt64 insertions   = 0;
      UInt64 removals     = 0;
      UInt64 replacements = 0;// regions that left the cache to make room
   };

   EpochPredictor(const Parameters& parameters, RegionCache& regions);

   // The strategy of the epoch that starts at the instruction at pc
   LogStrategy startEpoch(IntPtr pc);

   // The epoch ends, having modified this many blocks of those that Logging-on-Read would record: the
   // blocks read from the NVM and those modified without being read again
   void endEpoch(UInt64 modified, UInt64 logged_on_read);

   // The addresses of the members are stable, for the statistics manager
   [[nodiscard]] Statistics& getStatistics() { return m_statistics; }

private:
   const Parameters m_parameters;
   RegionCache& m_regions;
   UInt64 m_region    = 0;// of the current epoch
   LogStrategy m_used = LogStrategy::LOW;
   bool m_present     = false;// its region, in the cache
   Statistics m_statistics;
};

}// namespace donuts
