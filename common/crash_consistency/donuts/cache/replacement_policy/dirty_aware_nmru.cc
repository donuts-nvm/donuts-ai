#include "dirty_aware_nmru.h"

namespace donuts
{

DirtyAwareNMRU::DirtyAwareNMRU(const Parameters& parameters) :
    DirtyAwareCacheSet(parameters),
    m_recency(parameters.associativity)
{}

UInt32
DirtyAwareNMRU::selectVictim(CacheCntlr* /*cntlr*/)
{
   UInt32 victim = NO_WAY;
   for (UInt32 i = 0; i < m_associativity; ++i)
   {
      const UInt32 way = (m_next + i) % m_associativity;
      if (!isCandidate(way))
         continue;

      victim = way;
      if (m_recency[way] != 0)
         break;
   }

   m_next = (victim + 1) % m_associativity;
   return victim;
}

void
DirtyAwareNMRU::insertInto(const UInt32 way)
{
   m_recency.touch(way);
}

void
DirtyAwareNMRU::updateReplacementIndex(const UInt32 way)
{
   m_recency.touch(way);
}

}// namespace donuts
