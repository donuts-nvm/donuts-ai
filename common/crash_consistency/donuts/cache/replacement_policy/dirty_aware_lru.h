#pragma once

#include "cache_set_lru.h"
#include "dirty_aware_cache_set.h"
#include "recency_order.h"

#include <concepts>

namespace donuts
{

// LRU-R: evicts the least recently used of the clean blocks. With num_attempts > 1 it is
// query-based (lru_qbs): a block that the previous cache level has gets another chance.
class DirtyAwareLRU : public DirtyAwareCacheSet
{
public:
   DirtyAwareLRU(const Parameters& parameters, CacheSetInfoLRU& set_info, UInt8 num_attempts = 1);

   void updateReplacementIndex(UInt32 way) override;
   [[nodiscard]] UInt8 getRecencyBits(const UInt32 way) const override { return m_recency[way]; }

protected:
   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;

   // The least recently used candidate that satisfies the condition, or NO_WAY
   template <std::predicate<UInt32> Condition>
   [[nodiscard]] UInt32 findOldest(const Condition condition) const
   {
      UInt32 oldest = NO_WAY;
      for (UInt32 way = 0; way < m_associativity; ++way)
      {
         if (isCandidate(way) && condition(way) && (oldest == NO_WAY || m_recency[way] > m_recency[oldest]))
            oldest = way;
      }
      return oldest;
   }

private:
   const UInt8 m_num_attempts;
   CacheSetInfoLRU& m_set_info;
   RecencyOrder m_recency;
};

}// namespace donuts
