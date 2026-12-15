#include "dirty_aware_round_robin.h"

namespace donuts
{

DirtyAwareRoundRobin::DirtyAwareRoundRobin(const Parameters& parameters) :
    DirtyAwareCacheSet(parameters),
    m_next(parameters.associativity - 1)
{}

UInt32
DirtyAwareRoundRobin::selectVictim(CacheCntlr* /*cntlr*/)
{
   // The dirty blocks lose their turn
   while (!isCandidate(m_next))
      m_next = getPrevious(m_next);
   return m_next;
}

void
DirtyAwareRoundRobin::insertInto(const UInt32 way)
{
   // Filling a free way out of turn does not change whose turn it is
   if (way == m_next)
      m_next = getPrevious(way);
}

// In the order of the turns, so that the set fills up in the order in which it evicts
UInt32
DirtyAwareRoundRobin::findFreeWay() const
{
   UInt32 way = m_next;
   for (UInt32 i = 0; i < m_associativity; ++i, way = getPrevious(way))
   {
      if (!peekBlock(way)->isValid())
         return way;
   }
   return NO_WAY;
}

}// namespace donuts
