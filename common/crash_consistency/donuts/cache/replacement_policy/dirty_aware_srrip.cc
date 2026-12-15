#include "dirty_aware_srrip.h"

namespace donuts
{

DirtyAwareSRRIP::DirtyAwareSRRIP(const Parameters& parameters, CacheSetInfoLRU& set_info, const Settings& settings) :
    DirtyAwareCacheSet(parameters),
    m_max_interval((1 << settings.num_bits) - 1),
    m_num_attempts(settings.num_attempts),
    m_tlb_enabled(settings.tlb_enabled),
    m_set_info(set_info),
    m_intervals(parameters.associativity, m_max_interval - 1)
{
   LOG_ASSERT_ERROR(settings.num_bits >= 1 && settings.num_bits <= 8, "Invalid srrip/bits: %u (expected: 1 to 8)", settings.num_bits);
   LOG_ASSERT_ERROR(m_max_interval < m_associativity, "srrip/bits = %u needs more than %u ways: the statistics have one counter per way",
                    settings.num_bits, m_max_interval);
   LOG_ASSERT_ERROR(m_num_attempts >= 1, "The SRRIP needs at least one attempt");
}

// Ends because the intervals grow until a candidate reaches the maximum, and the attempts are limited
UInt32
DirtyAwareSRRIP::selectVictim(CacheCntlr* cntlr)
{
   UInt8 attempt = 0;
   while (true)
   {
      for (UInt32 i = 0; i < m_associativity; ++i)
      {
         const UInt32 way = m_next;
         if (m_intervals[way] == m_max_interval && isCandidate(way))
         {
            // The last attempt takes the block without a query
            if (attempt == m_num_attempts - 1 || !isRejected(way, cntlr))
            {
               m_next = (way + 1) % m_associativity;
               m_set_info.incrementAttempt(attempt);
               return way;
            }

            m_intervals[way] = 0;
            cntlr->incrementQBSLookupCost();
            ++attempt;
            continue;// as in CacheSetSRRIP, a rejection takes one step of the search
         }
         m_next = (way + 1) % m_associativity;
      }

      for (UInt8& interval: m_intervals)
         interval += interval < m_max_interval;
   }
}

bool
DirtyAwareSRRIP::isRejected(const UInt32 way, CacheCntlr* cntlr) const
{
   LOG_ASSERT_ERROR(cntlr != nullptr, "QBS needs the cache controller");
   return cntlr->isInLowerLevelCache(peekBlock(way)) || isProtected(way);
}

void
DirtyAwareSRRIP::insertInto(const UInt32 way)
{
   // As in CacheSetSRRIP, a free way that held a page table goes on protected
   m_intervals[way] = !peekBlock(way)->isValid() && isProtected(way) ? 0 : m_max_interval - 1;
}

void
DirtyAwareSRRIP::updateReplacementIndex(const UInt32 way)
{
   m_set_info.increment(m_intervals[way]);
   if (isProtected(way))
      m_intervals[way] = 0;
   else if (m_intervals[way] > 0)
      --m_intervals[way];
}

bool
DirtyAwareSRRIP::isProtected(const UInt32 way) const
{
   return m_tlb_enabled && peekBlock(way)->isPageTableBlock();
}

}// namespace donuts
