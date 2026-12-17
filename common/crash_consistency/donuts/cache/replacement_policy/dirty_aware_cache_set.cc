#include "dirty_aware_cache_set.h"
#include "log.h"

#include <algorithm>
#include <ranges>

namespace donuts
{

DirtyAwareCacheSet::DirtyAwareCacheSet(const Parameters& parameters) :
    CacheSet(parameters.cache_type, parameters.associativity, parameters.block_size, false),
    m_index(parameters.index),
    m_threshold(parameters.threshold),
    m_pending(parameters.associativity, false)
{
   LOG_ASSERT_ERROR(m_threshold >= 1 && m_threshold <= m_associativity,
                    "Invalid threshold of dirty blocks: %u (expected: 1 to %u)", m_threshold, m_associativity);
}

bool
DirtyAwareCacheSet::needsCommit() const
{
   const UInt32 dirty = m_num_dirty - m_num_pending;// of the running epoch
   if (m_num_dirty == 0)
      return false;
   if (dirty >= m_threshold)
      return findFreeWay() == NO_WAY;

   // Blocks in SHARED_UPGRADING cannot leave either, so there may be no candidate below the threshold. A free
   // way is a candidate
   return !hasCandidate();
}

void
DirtyAwareCacheSet::trackState(const CacheState::cstate_t old_state, const CacheState::cstate_t new_state)
{
   if (isDirty(old_state) == isDirty(new_state))
      return;
   if (isDirty(new_state))
   {
      LOG_ASSERT_ERROR(m_num_dirty < m_associativity, "More dirty blocks than ways in set %u", m_index);
      ++m_num_dirty;
   }
   else
   {
      LOG_ASSERT_ERROR(m_num_dirty > 0, "A dirty block of set %u, which has none, became clean", m_index);
      --m_num_dirty;
   }
}

UInt32
DirtyAwareCacheSet::getReplacementIndex(CacheCntlr* cntlr)
{
   UInt32 way = findFreeWay();

   if (way == NO_WAY)
   {
      LOG_ASSERT_ERROR(!needsCommit(), "Insertion in set %u, with %u dirty blocks, without the commit of the epoch",
                       m_index, m_num_dirty);
      LOG_ASSERT_ERROR(hasCandidate(), "No block of set %u can be evicted: all of them are being upgraded", m_index);

      way = selectVictim(cntlr);
      LOG_ASSERT_ERROR(way < m_associativity && isCandidate(way), "Invalid victim in set %u: way %u", m_index, way);
   }

   insertInto(way);
   return way;
}

bool
DirtyAwareCacheSet::isCandidate(const UInt32 way) const
{
   const auto state = peekBlock(way)->getCState();
   return (!isDirty(state) || m_pending[way]) && state != CacheState::SHARED_UPGRADING;
}

void
DirtyAwareCacheSet::setPending(const UInt32 way, const bool pending)
{
   LOG_ASSERT_ERROR(way < m_associativity && m_pending[way] != pending, "Invalid change of the pending way %u of set %u", way, m_index);
   m_pending[way] = pending;
   m_num_pending += pending ? 1 : -1;
}

bool
DirtyAwareCacheSet::hasCandidate() const
{
   return std::ranges::any_of(std::views::iota(0U, m_associativity), [this](const UInt32 way) { return isCandidate(way); });
}

UInt32
DirtyAwareCacheSet::findFreeWay() const
{
   for (UInt32 way = 0; way < m_associativity; ++way)
   {
      if (!peekBlock(way)->isValid())
         return way;
   }
   return NO_WAY;
}

}// namespace donuts
