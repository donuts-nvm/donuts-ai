#pragma once

#include "dirty_aware_cache_set.h"

namespace donuts
{

// Evicts the clean blocks in turns, from the last way to the first
class DirtyAwareRoundRobin final : public DirtyAwareCacheSet
{
public:
   explicit DirtyAwareRoundRobin(const Parameters& parameters);

   void updateReplacementIndex(UInt32 /*way*/) override {}

private:
   UInt32 m_next;

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;
   [[nodiscard]] UInt32 findFreeWay() const override;

   [[nodiscard]] UInt32 getPrevious(const UInt32 way) const { return way == 0 ? m_associativity - 1 : way - 1; }
};

}// namespace donuts
