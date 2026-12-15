#pragma once

#include "cache_set_lru.h"
#include "dirty_aware_cache_set.h"

#include <vector>

namespace donuts
{

// Static re-reference interval prediction: evicts the next clean block, in the order of the ways,
// predicted to be used in the most distant future. All the blocks grow old while the search finds none.
// With num_attempts > 1 it is query-based (srrip_qbs), as DirtyAwareLRU.
class DirtyAwareSRRIP final : public DirtyAwareCacheSet
{
public:
   struct Settings
   {
      UInt8 num_bits;
      UInt8 num_attempts;
      bool tlb_enabled;// protects the blocks of page tables
   };

   DirtyAwareSRRIP(const Parameters& parameters, CacheSetInfoLRU& set_info, const Settings& settings);

   void updateReplacementIndex(UInt32 way) override;
   [[nodiscard]] UInt8 getRecencyBits(const UInt32 way) const override { return m_intervals[way]; }

private:
   const UInt8 m_max_interval;
   const UInt8 m_num_attempts;
   const bool m_tlb_enabled;
   CacheSetInfoLRU& m_set_info;
   std::vector<UInt8> m_intervals;// predicted re-reference interval of each way
   UInt32 m_next = 0;

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;

   [[nodiscard]] bool isRejected(UInt32 way, CacheCntlr* cntlr) const;
   [[nodiscard]] bool isProtected(UInt32 way) const;
};

}// namespace donuts
