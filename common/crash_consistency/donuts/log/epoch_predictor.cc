#include "epoch_predictor.h"

using donuts::EpochPredictor;
using donuts::LogStrategy;

EpochPredictor::EpochPredictor(const Parameters& parameters, RegionCache& regions) :
    m_parameters(parameters), m_regions(regions)
{}

LogStrategy
EpochPredictor::startEpoch(const IntPtr pc)
{
   m_region  = pc / m_parameters.region_size;
   m_used    = m_parameters.default_strategy;
   m_present = m_regions.access(m_region);

   if (m_present)
   {
      m_used = m_used == LogStrategy::LOR ? LogStrategy::LOW : LogStrategy::LOR;
      ++m_statistics.hits;
   }
   ++(m_used == LogStrategy::LOR ? m_statistics.epochs_lor : m_statistics.epochs_low);
   return m_used;
}

void
EpochPredictor::endEpoch(const UInt64 modified, const UInt64 logged_on_read)
{
   if (logged_on_read == 0)// nothing to learn
      return;

   const bool lor_better = static_cast<double>(modified) >= m_parameters.threshold * static_cast<double>(logged_on_read);
   const LogStrategy best = lor_better ? LogStrategy::LOR : LogStrategy::LOW;
   if (m_used != best)
      ++(m_used == LogStrategy::LOR ? m_statistics.wrong_lor : m_statistics.wrong_low);

   // Only the epoch of this region changes the cache, so what startEpoch() found still holds
   if (best != m_parameters.default_strategy && !m_present)
   {
      m_statistics.replacements += m_regions.insert(m_region);
      ++m_statistics.insertions;
   }
   else if (best == m_parameters.default_strategy && m_present)
   {
      m_regions.erase(m_region);
      ++m_statistics.removals;
   }
}
