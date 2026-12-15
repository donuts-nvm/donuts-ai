#include "dirty_aware_nru.h"

#include <algorithm>

namespace donuts
{

DirtyAwareNRU::DirtyAwareNRU(const Parameters& parameters) :
    DirtyAwareCacheSet(parameters),
    m_used(parameters.associativity, 0)
{}

UInt32
DirtyAwareNRU::selectVictim(CacheCntlr* /*cntlr*/)
{
   UInt32 victim = NO_WAY;
   for (UInt32 i = 0; i < m_associativity; ++i)
   {
      const UInt32 way = (m_next + i) % m_associativity;
      if (!isCandidate(way))
         continue;

      if (m_used[way] == 0)
      {
         victim = way;
         break;
      }
      if (victim == NO_WAY)
         victim = way;
   }

   m_next = (victim + 1) % m_associativity;
   return victim;
}

void
DirtyAwareNRU::insertInto(const UInt32 way)
{
   updateReplacementIndex(way);
}

// As in CacheSetNRU, the marks last for as many uses as there are ways, repeated ones included
void
DirtyAwareNRU::updateReplacementIndex(const UInt32 way)
{
   m_used[way] = 1;
   if (++m_num_uses == m_associativity)
   {
      m_num_uses = 0;
      std::ranges::fill(m_used, 0);
   }
}

}// namespace donuts
