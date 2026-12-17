#include "persist_order.h"

#include <algorithm>
#include <cassert>

namespace donuts
{

PersistOrder::PersistOrder(const PersistPolicy policy, const UInt32 num_sets, const UInt32 associativity) :
    m_policy(policy), m_pending(num_sets, 0), m_buckets(associativity + 1)
{
}

void
PersistOrder::start(const std::span<const UInt32> blocks_by_set, const UInt32 trigger_set)
{
   assert(m_size == 0 && blocks_by_set.size() == m_pending.size() && trigger_set < m_pending.size());

   for (auto& bucket: m_buckets)
      bucket.clear();
   const auto num_sets = static_cast<UInt32>(m_pending.size());
   for (UInt32 i = 0; i < num_sets; ++i)
   {
      const UInt32 set = (trigger_set + i) % num_sets;
      const UInt32 blocks = blocks_by_set[set];
      assert(blocks < m_buckets.size());
      m_pending[set] = blocks;
      m_size += blocks;
      if (blocks && m_policy != PersistPolicy::SEQUENTIAL)
         m_buckets[blocks].push_back(set);
   }

   m_cursor = trigger_set;
   m_current.reset();
   if (m_policy == PersistPolicy::BALANCED)
      m_current = trigger_set;
}

void
PersistOrder::take(const UInt32 set)
{
   assert(m_pending[set] > 0);
   const UInt32 left = --m_pending[set];
   --m_size;
   if (left && m_policy != PersistPolicy::SEQUENTIAL)
      m_buckets[left].push_back(set);
}

UInt32
PersistOrder::findFullest()
{
   for (auto blocks = m_buckets.size() - 1; blocks > 0; --blocks)
   {
      for (auto& bucket = m_buckets[blocks]; !bucket.empty(); bucket.pop_front())
      {
         if (m_pending[bucket.front()] == blocks)
            return bucket.front();
      }
   }
   assert(false && "no pending block");
   return 0;
}

std::optional<UInt32>
PersistOrder::peek()
{
   if (!m_size)
      return std::nullopt;

   switch (m_policy)
   {
      case PersistPolicy::SEQUENTIAL:
         while (!m_pending[m_cursor])
            m_cursor = (m_cursor + 1) % m_pending.size();
         return m_cursor;
      case PersistPolicy::FULLEST_FIRST:
         if (!m_current || !m_pending[*m_current])
            m_current = findFullest();
         return m_current;
      case PersistPolicy::BALANCED:
         return m_current && m_pending[*m_current] ? *m_current : findFullest();
   }
   return std::nullopt;
}

std::optional<UInt32>
PersistOrder::next()
{
   const auto set = peek();
   if (set)
   {
      if (m_policy == PersistPolicy::BALANCED)
         m_current.reset();// only the first block is of the set that caused the commit
      take(*set);
   }
   return set;
}

}// namespace donuts
