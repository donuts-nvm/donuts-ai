#pragma once

#include "dirty_aware_cache_set.h"
#include "recency_order.h"

namespace donuts
{

// Evicts the next clean block, in the order of the ways, that is not the most recently used of the
// set. The most recently used one only goes if it is the only clean block.
class DirtyAwareNMRU final : public DirtyAwareCacheSet
{
public:
   explicit DirtyAwareNMRU(const Parameters& parameters);

   void updateReplacementIndex(UInt32 way) override;
   [[nodiscard]] UInt8 getRecencyBits(const UInt32 way) const override { return m_recency[way]; }

private:
   RecencyOrder m_recency;
   UInt32 m_next = 0;

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;
};

}// namespace donuts
