#include "dirty_aware_lru.h"

namespace donuts
{

DirtyAwareLRU::DirtyAwareLRU(const Parameters& parameters, CacheSetInfoLRU& set_info, const UInt8 num_attempts) :
    DirtyAwareCacheSet(parameters),
    m_num_attempts(num_attempts),
    m_set_info(set_info),
    m_recency(parameters.associativity)
{
   LOG_ASSERT_ERROR(num_attempts >= 1, "The LRU needs at least one attempt");
}

UInt32
DirtyAwareLRU::selectVictim(CacheCntlr* cntlr)
{
   UInt8 attempt = 0;
   UInt32 victim = findOldest([](UInt32) { return true; });

   // The last attempt takes the block without a query
   for (; attempt < m_num_attempts - 1; ++attempt)
   {
      LOG_ASSERT_ERROR(cntlr != nullptr, "QBS needs the cache controller");
      if (!cntlr->isInLowerLevelCache(peekBlock(victim)))
         break;

      m_recency.touch(victim);
      cntlr->incrementQBSLookupCost();
      victim = findOldest([](UInt32) { return true; });
   }

   m_set_info.incrementAttempt(attempt);
   return victim;
}

void
DirtyAwareLRU::insertInto(const UInt32 way)
{
   m_recency.touch(way);
}

void
DirtyAwareLRU::updateReplacementIndex(const UInt32 way)
{
   m_set_info.increment(m_recency[way]);
   m_recency.touch(way);
}

}// namespace donuts
