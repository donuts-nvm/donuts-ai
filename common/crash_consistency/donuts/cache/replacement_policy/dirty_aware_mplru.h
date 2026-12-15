#pragma once

#include "cache_set_mplru.h"
#include "dirty_aware_lru.h"

namespace donuts
{

// LRU-R that prefers to evict clean blocks of data, or of address translation (metadata), according to
// perf_model/<cache>/mplru. See CacheSetMPLRU.
class DirtyAwareMPLRU final : public DirtyAwareLRU
{
public:
   DirtyAwareMPLRU(const Parameters& parameters, CacheSetInfoMPLRU& set_info);

private:
   // Which blocks go first, and how many of the least recently used ways are searched for them
   struct Bias
   {
      bool protect_metadata;
      UInt32 num_ways;// 0: no preference, i.e. LRU-R
   };

   CacheSetInfoMPLRU& m_mplru_info;

   UInt32 selectVictim(CacheCntlr* cntlr) override;

   [[nodiscard]] Bias getBias() const;
   void countVictim(const Bias& bias, bool is_metadata) const;
};

}// namespace donuts
