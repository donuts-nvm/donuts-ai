#pragma once

#include "dirty_aware_cache_set.h"
#include "random.h"

namespace donuts
{

// Evicts any of the clean blocks, with equal probability. Unlike CacheSetRandom, whose seed is the
// time of day, two equal simulations evict the same blocks.
class DirtyAwareRandom final : public DirtyAwareCacheSet
{
public:
   explicit DirtyAwareRandom(const Parameters& parameters);

   void updateReplacementIndex(UInt32 /*way*/) override {}

private:
   Random m_random;

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 /*way*/) override {}
};

}// namespace donuts
