#include "dirty_aware_mru.h"

namespace donuts
{

DirtyAwareMRU::DirtyAwareMRU(const Parameters& parameters) :
    DirtyAwareCacheSet(parameters),
    m_recency(parameters.associativity)
{}

UInt32
DirtyAwareMRU::selectVictim(CacheCntlr* /*cntlr*/)
{
   UInt32 newest = NO_WAY;
   for (UInt32 way = 0; way < m_associativity; ++way)
   {
      if (isCandidate(way) && (newest == NO_WAY || m_recency[way] < m_recency[newest]))
         newest = way;
   }
   return newest;
}

void
DirtyAwareMRU::insertInto(const UInt32 way)
{
   m_recency.touch(way);
}

void
DirtyAwareMRU::updateReplacementIndex(const UInt32 way)
{
   m_recency.touch(way);
}

}// namespace donuts
