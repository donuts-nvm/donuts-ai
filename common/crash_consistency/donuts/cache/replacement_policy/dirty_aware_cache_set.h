#pragma once

#include "cache_set.h"

#include <vector>

namespace donuts
{

// A cache set that keeps its dirty blocks until the end of the epoch. To allocate a block it uses
//   1. a free way, if there is one;
//   2. otherwise, below the threshold of dirty blocks, the way of the clean block that the policy chooses;
//   3. at the threshold, the epoch has to be committed first, which makes every block clean. The commit
//      locks every set, so it cannot start in the middle of an insertion: whoever is going to insert a
//      block asks needsCommit() before it.
// Each subclass is one policy of the simulator, with the same state and the same criterion. It only
// chooses among the candidates. Without dirty blocks it evicts what the original policy evicts.
//
// The set keeps the number of its dirty blocks. It does not see the state of a block change, so whoever
// changes one, with the set locked, has to tell it with trackState().
class DirtyAwareCacheSet : public CacheSet
{
public:
   struct Parameters
   {
      CacheBase::cache_t cache_type;
      UInt32 index;
      UInt32 associativity;
      UInt32 block_size;
      UInt32 threshold;// dirty blocks at which an allocation ends the epoch: 1 to associativity
   };

   explicit DirtyAwareCacheSet(const Parameters& parameters);

   // True if the epoch has to be committed before a block is inserted in this set
   [[nodiscard]] bool needsCommit() const;

   UInt32 getReplacementIndex(CacheCntlr* cntlr) final;

   // A block of this set went from one state to another
   void trackState(CacheState::cstate_t old_state, CacheState::cstate_t new_state);

   // A modified block of a committed epoch that is still to be written to the memory. It does not count for
   // the threshold and may be evicted, which writes it back
   void setPending(UInt32 way, bool pending);
   [[nodiscard]] UInt32 getNumPending() const { return m_num_pending; }

   [[nodiscard]] static constexpr bool isDirty(const CacheState::cstate_t state) { return state == CacheState::MODIFIED || state == CacheState::OWNED; }

   [[nodiscard]] UInt32 getThreshold() const { return m_threshold; }
   [[nodiscard]] UInt32 getNumDirty() const { return m_num_dirty; }

protected:
   // Returned by the searches that find no way
   static constexpr UInt32 NO_WAY = UINT32_MAX;

   // A block that may leave the cache in the middle of an epoch
   [[nodiscard]] bool isCandidate(UInt32 way) const;

   // Chooses the victim. Called with no free way and at least one candidate, and has to return a candidate
   virtual UInt32 selectVictim(CacheCntlr* cntlr) = 0;

   // A new block takes the place of the one in this way, which is still there (invalid if the way was free)
   virtual void insertInto(UInt32 way) = 0;

   [[nodiscard]] virtual UInt32 findFreeWay() const;

private:
   const UInt32 m_index;
   const UInt32 m_threshold;
   UInt32 m_num_dirty   = 0;
   UInt32 m_num_pending = 0;// of the dirty ones
   std::vector<bool> m_pending;

   [[nodiscard]] bool hasCandidate() const;
};

}// namespace donuts
