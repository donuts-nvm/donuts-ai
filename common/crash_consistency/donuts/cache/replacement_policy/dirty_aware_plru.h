#pragma once

#include "dirty_aware_cache_set.h"

#include <array>

namespace donuts
{

// Tree-based pseudo-LRU for 4 or 8 ways, as CacheSetPLRU. Each node points to the half of its ways that
// was not used last. The search goes to the other half if the one pointed to has no clean block.
class DirtyAwarePLRU final : public DirtyAwareCacheSet
{
public:
   explicit DirtyAwarePLRU(const Parameters& parameters);

   void updateReplacementIndex(UInt32 way) override;

private:
   // Node n has the children 2n and 2n + 1; the root is 1. True points to the second half
   std::array<bool, 8> m_points_to_second{};

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;

   [[nodiscard]] bool hasCandidateIn(UInt32 first, UInt32 size) const;
};

}// namespace donuts
