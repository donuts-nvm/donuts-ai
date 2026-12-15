#include "dirty_aware_plru.h"
#include "log.h"

#include <algorithm>
#include <ranges>

namespace donuts
{

DirtyAwarePLRU::DirtyAwarePLRU(const Parameters& parameters) :
    DirtyAwareCacheSet(parameters)
{
   LOG_ASSERT_ERROR(m_associativity == 4 || m_associativity == 8,
                    "PLRU not implemented for associativity %u (only 4, 8)", m_associativity);
}

UInt32
DirtyAwarePLRU::selectVictim(CacheCntlr* /*cntlr*/)
{
   UInt32 first = 0;
   UInt32 node  = 1;
   for (UInt32 half = m_associativity / 2; half > 0; half /= 2)
   {
      const bool preferred = m_points_to_second[node];
      const bool second    = hasCandidateIn(first + preferred * half, half) ? preferred : !preferred;
      first += second * half;
      node = 2 * node + second;
   }
   return first;
}

bool
DirtyAwarePLRU::hasCandidateIn(const UInt32 first, const UInt32 size) const
{
   return std::ranges::any_of(std::views::iota(first, first + size), [this](const UInt32 way) { return isCandidate(way); });
}

void
DirtyAwarePLRU::insertInto(const UInt32 way)
{
   updateReplacementIndex(way);
}

void
DirtyAwarePLRU::updateReplacementIndex(const UInt32 way)
{
   UInt32 node = 1;
   for (UInt32 half = m_associativity / 2; half > 0; half /= 2)
   {
      const bool second        = way & half;
      m_points_to_second[node] = !second;
      node                     = 2 * node + second;
   }
}

}// namespace donuts
