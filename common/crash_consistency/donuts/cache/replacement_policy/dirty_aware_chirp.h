#pragma once

#include "cache_set_chirp.h"
#include "dirty_aware_lru.h"

#include <vector>

namespace donuts
{

// Evicts the least recently used of the clean blocks predicted dead, or of all the clean ones if there is
// none. As in CacheSetCHiRP outside a TLB, the signatures have no program counter (0).
class DirtyAwareCHiRP final : public DirtyAwareLRU
{
public:
   DirtyAwareCHiRP(const Parameters& parameters, CacheSetInfoCHiRP& set_info);

   void updateReplacementIndex(UInt32 way) override;

private:
   struct Prediction
   {
      UInt16 signature = 0;
      bool dead        = false;
      bool unused      = true;// since it was inserted
   };

   CacheSetInfoCHiRP& m_chirp_info;
   std::vector<Prediction> m_predictions;// one per way

   UInt32 selectVictim(CacheCntlr* cntlr) override;
   void insertInto(UInt32 way) override;

   [[nodiscard]] Prediction predict(bool unused) const;
   [[nodiscard]] UInt32 getCounter(const Prediction& prediction) const { return prediction.signature % m_chirp_info.getTableSize(); }
};

}// namespace donuts
