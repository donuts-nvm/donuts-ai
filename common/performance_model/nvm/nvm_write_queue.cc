#include "nvm_write_queue.h"

#include <algorithm>

NvmWriteQueue::NvmWriteQueue(const Parameters& parameters) :
    m_parameters(parameters),
    m_writers(parameters.parallel_writes, SubsecondTime::Zero()),
    m_last(SubsecondTime::Zero()),
    m_last_completion(SubsecondTime::Zero()),
    m_blocked_from(SubsecondTime::Zero()),
    m_blocked_until(SubsecondTime::Zero())
{
   m_entries.reserve(parameters.num_entries);
}

SubsecondTime
NvmWriteQueue::write(const IntPtr address, const SubsecondTime now, const SubsecondTime write_cost,
                     const SubsecondTime not_before)
{
   return write(address, now, [=](SubsecondTime) { return write_cost; }, not_before);
}

SubsecondTime
NvmWriteQueue::write(const IntPtr address, const SubsecondTime now,
                     const std::function<SubsecondTime(SubsecondTime)>& cost, const SubsecondTime not_before)
{
   SubsecondTime delay    = getBlockedDelay(now);
   SubsecondTime accepted = std::max(now + delay, m_last);
   removeCompleted(accepted);
   ++m_statistics.writes;

   const auto merged = m_parameters.merging ? std::ranges::find_if(m_entries, [=](const Entry& entry) {
      return entry.address == address && entry.start > accepted;
   }) : m_entries.end();
   if (m_parameters.merging && merged != m_entries.end())
   {
      ++m_statistics.merged;
      m_last_completion = merged->completion;
   }
   else
   {
      if (m_entries.size() >= m_parameters.num_entries)
      {
         ++m_statistics.full;
         const SubsecondTime free = m_entries.front().completion;
         delay += free - accepted;
         if (accepted > m_blocked_until)
            m_blocked_from = accepted;
         m_blocked_until = free;
         accepted        = free;
         removeCompleted(accepted);
      }

      const auto writer         = std::ranges::min_element(m_writers);
      const SubsecondTime ready = std::max(accepted, *writer);
      const SubsecondTime start = std::max(ready, not_before);
      m_statistics.total_barrier_delay += start - ready;
      *writer                   = start + cost(start);
      m_last_completion         = *writer;
      const auto position       = std::ranges::upper_bound(m_entries, *writer, {}, &Entry::completion);
      m_entries.insert(position, { address, start, *writer });
      m_last = accepted;
   }

   m_statistics.total_write_delay += delay;
   return delay + m_parameters.enqueue_latency;
}

SubsecondTime
NvmWriteQueue::read(const SubsecondTime now)
{
   const SubsecondTime delay = getBlockedDelay(now);
   m_statistics.total_read_delay += delay;
   return delay;
}

SubsecondTime
NvmWriteQueue::getBlockedDelay(const SubsecondTime now) const
{
   return now >= m_blocked_from && now < m_blocked_until ? m_blocked_until - now : SubsecondTime::Zero();
}

void
NvmWriteQueue::removeCompleted(const SubsecondTime now)
{
   const auto pending = std::ranges::upper_bound(m_entries, now, {}, &Entry::completion);
   m_entries.erase(m_entries.begin(), pending);
}
