#pragma once

#include "dirty_aware_cache_set.h"
#include "recency_order.h"

namespace donuts
{

// Evicts the most recently used of the clean blocks
class DirtyAwareMRU final : public DirtyAwareCacheSet
{
public:
   explicit DirtyAwareMRU(const Parameters& parameters);

   void updateReplacementIndex(UInt32 way) override;
   [[nodiscard]] UInt8 getRecencyBits(const UInt32 way) const override { return m_recency[way]; }

private:
   RecencyOrder m_recency;

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;
};

}// namespace donuts
