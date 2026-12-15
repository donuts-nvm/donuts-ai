#include "dirty_aware_mplru.h"
#include "mplru_controller_factory.h"

#include <algorithm>

namespace donuts
{

DirtyAwareMPLRU::DirtyAwareMPLRU(const Parameters& parameters, CacheSetInfoMPLRU& set_info) :
    DirtyAwareLRU(parameters, set_info),
    m_mplru_info(set_info)
{}

UInt32
DirtyAwareMPLRU::selectVictim(CacheCntlr* cntlr)
{
   if (const Bias bias = getBias(); bias.num_ways > 0)
   {
      // Like CacheSetMPLRU, never prefers the most recently used block of the set
      const UInt32 min_recency = std::max(m_associativity - bias.num_ways, 1U);
      const auto find          = [&](const bool is_metadata, const UInt32 recency) {
         return findOldest([&](const UInt32 way) {
            return getRecencyBits(way) >= recency && peekBlock(way)->isPageTableBlock() == is_metadata;
         });
      };

      if (const UInt32 victim = find(!bias.protect_metadata, min_recency); victim != NO_WAY)
      {
         countVictim(bias, !bias.protect_metadata);
         return victim;
      }

      if (bias.num_ways == m_associativity)
      {
         if (const UInt32 victim = find(bias.protect_metadata, 1); victim != NO_WAY)
         {
            countVictim(bias, bias.protect_metadata);
            return victim;
         }
      }
   }

   return DirtyAwareLRU::selectVictim(cntlr);
}

// The 12 policies of CacheSetMPLRU: 0 to 5 protect the metadata and 6 to 11, the data
DirtyAwareMPLRU::Bias
DirtyAwareMPLRU::getBias() const
{
   int policy = 0;
   if (m_mplru_info.getMode() == CacheSetInfoMPLRU::ALWAYS)
   {
      policy = 3;
   }
   else if (m_mplru_info.getMode() == CacheSetInfoMPLRU::ADAPTIVE)
   {
      if (auto* controller = MPLRUControllerFactory::getController(); controller && controller->isInitialized())
      {
         controller->tryProcessEpoch(m_mplru_info.getCoreId());
         policy = std::clamp(controller->getMetaLevel(m_mplru_info.getCoreId()), 0, 11);
      }
   }

   const bool protect_metadata = policy < 6;
   switch (policy % 6)
   {
      case 0: return { protect_metadata, 0 };
      case 1: return { protect_metadata, m_associativity - m_associativity * 75 / 100 };
      case 2: return { protect_metadata, m_associativity - m_associativity * 50 / 100 };
      // The reservations of ways (4 and 5) evict the same blocks as 3 in CacheSetMPLRU:
      // above and below the reserved number of ways, it prefers the same kind of block
      default: return { protect_metadata, m_associativity };
   }
}

void
DirtyAwareMPLRU::countVictim(const Bias& bias, const bool is_metadata) const
{
   if (bias.protect_metadata && is_metadata)
   {
      m_mplru_info.incrementMetadataEvicted();
   }
   else if (bias.protect_metadata)
   {
      m_mplru_info.incrementMetadataProtected();
      m_mplru_info.incrementDataEvicted();
   }
   else if (is_metadata)
   {
      m_mplru_info.incrementDataProtected();
      m_mplru_info.incrementMetadataEvictedForData();
   }
   else
   {
      m_mplru_info.incrementDataEvicted();
   }
}

}// namespace donuts
