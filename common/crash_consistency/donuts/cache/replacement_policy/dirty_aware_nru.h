#pragma once

#include "dirty_aware_cache_set.h"

#include <vector>

namespace donuts
{

// Evicts the next clean block, in the order of the ways, without the mark of recent use.
// If all the clean blocks have the mark, it evicts the next clean one.
class DirtyAwareNRU final : public DirtyAwareCacheSet
{
public:
   explicit DirtyAwareNRU(const Parameters& parameters);

   void updateReplacementIndex(UInt32 way) override;
   [[nodiscard]] UInt8 getRecencyBits(const UInt32 way) const override { return m_used[way]; }

private:
   std::vector<UInt8> m_used;// one mark per way
   UInt32 m_num_uses = 0;    // since the marks were cleared
   UInt32 m_next     = 0;

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;
};

}// namespace donuts
