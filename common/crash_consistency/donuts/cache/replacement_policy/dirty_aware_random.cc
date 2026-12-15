#include "dirty_aware_random.h"

namespace donuts
{

DirtyAwareRandom::DirtyAwareRandom(const Parameters& parameters) :
    DirtyAwareCacheSet(parameters)
{
   // Multiplicative hash (Knuth), so that neighbouring sets do not draw similar sequences
   m_random.seed((parameters.index + 1) * 2654435761U);
}

UInt32
DirtyAwareRandom::selectVictim(CacheCntlr* /*cntlr*/)
{
   UInt32 num_candidates = 0;
   for (UInt32 way = 0; way < m_associativity; ++way)
      num_candidates += isCandidate(way);

   UInt32 skip = m_random.next() % num_candidates;
   for (UInt32 way = 0; way < m_associativity; ++way)
   {
      if (isCandidate(way) && skip-- == 0)
         return way;
   }
   return NO_WAY;
}

}// namespace donuts
