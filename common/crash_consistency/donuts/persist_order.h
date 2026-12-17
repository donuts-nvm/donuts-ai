#pragma once

#include "fixed_types.h"

#include <deque>
#include <optional>
#include <span>
#include <vector>

namespace donuts
{

enum class PersistPolicy
{
   SEQUENTIAL,   // the set that caused the commit, then the others by index
   FULLEST_FIRST,// all the blocks of a set, from the fullest set to the emptiest
   BALANCED      // the set that caused the commit, then one block at a time from the fullest set
};

// Chooses the set of the next block of a committed epoch to write to the NVM. It only counts the blocks:
// which block of the set goes does not matter here
class PersistOrder
{
public:
   PersistOrder(PersistPolicy policy, UInt32 num_sets, UInt32 associativity);

   // A commit: the blocks of each set, and the set whose insertion caused it. Nothing may be pending
   void start(std::span<const UInt32> blocks_by_set, UInt32 trigger_set);

   // The set of the next block to write, which stays pending: asked again, the answer is the same while
   // nothing is taken
   [[nodiscard]] std::optional<UInt32> peek();
   // The set of the next block to write, which stops being pending
   [[nodiscard]] std::optional<UInt32> next();
   // A block of this set was written out of turn, or left the cache
   void take(UInt32 set);

   [[nodiscard]] UInt32 pending(const UInt32 set) const { return m_pending[set]; }
   [[nodiscard]] UInt64 size() const { return m_size; }

private:
   const PersistPolicy m_policy;
   std::vector<UInt32> m_pending;// blocks, by set
   // By number of pending blocks, the sets in the order in which they got there. A set that moved leaves its
   // entry behind, which is skipped: the number of a set only decreases
   std::vector<std::deque<UInt32>> m_buckets;
   UInt64 m_size    = 0;
   // The set being written by FULLEST_FIRST; the one that BALANCED takes first
   std::optional<UInt32> m_current;
   UInt32 m_cursor = 0;// of SEQUENTIAL

   [[nodiscard]] UInt32 findFullest();
};

}// namespace donuts
