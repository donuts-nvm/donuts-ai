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
   return write(address, now, Cost([=](SubsecondTime) { return write_cost; }), not_before);
}

SubsecondTime
NvmWriteQueue::write(const IntPtr address, const SubsecondTime now, Cost cost, const SubsecondTime not_before, Done done)
{
   SubsecondTime delay    = getBlockedDelay(now);
   SubsecondTime accepted = std::max(now + delay, m_last);
   advance(accepted);
   removeCompleted(accepted);
   ++m_statistics.writes;

   if (m_parameters.merging)
   {
      if (const auto pending = std::ranges::find(m_pending, address, &Pending::address); pending != m_pending.end())
      {
         ++m_statistics.merged;
         if (done)
            pending->done = [first = std::move(pending->done), done = std::move(done)](const SubsecondTime completion) {
               if (first)
                  first(completion);
               done(completion);
            };
         m_statistics.total_write_delay += delay;
         return delay + m_parameters.enqueue_latency;
      }
      const auto merged = std::ranges::find_if(m_entries, [=](const Entry& entry) {
         return entry.address == address && entry.start > accepted;
      });
      if (merged != m_entries.end())
      {
         ++m_statistics.merged;
         m_last_completion = merged->completion;
         if (done)
            done(merged->completion);
         m_statistics.total_write_delay += delay;
         return delay + m_parameters.enqueue_latency;
      }
   }

   if (getNumTaken() >= m_parameters.num_entries)
   {
      ++m_statistics.full;
      // With reorder, the writes in the memory may all be done while others still wait for it
      while (m_entries.empty())
         issueOne();
      const SubsecondTime free = m_entries.front().completion;
      delay += free - accepted;
      if (accepted > m_blocked_until)
         m_blocked_from = accepted;
      m_blocked_until = free;
      accepted        = free;
      advance(accepted);
      removeCompleted(accepted);
   }

   m_pending.push_back({ address, accepted, not_before, std::move(cost), std::move(done) });
   m_last = accepted;
   if (!m_parameters.reorder)
      issueOne();
   else
      advance(accepted);

   m_statistics.total_write_delay += delay;
   return delay + m_parameters.enqueue_latency;
}

SubsecondTime
NvmWriteQueue::getNextStart() const
{
   // The writes are accepted in order, so the oldest can start first; a barrier may hold it
   return std::max(*std::ranges::min_element(m_writers), m_pending.front().accepted);
}

void
NvmWriteQueue::issueOne()
{
   const auto writer        = std::ranges::min_element(m_writers);
   const SubsecondTime from = getNextStart();
   auto chosen              = m_pending.begin();
   if (m_parameters.reorder && m_is_row_open)
   {
      const auto hit = std::ranges::find_if(m_pending, [&](const Pending& pending) {
         return pending.accepted <= from && pending.not_before <= from && m_is_row_open(pending.address);
      });
      if (hit != m_pending.end())
         chosen = hit;
   }
   Pending next = std::move(*chosen);
   m_pending.erase(chosen);

   const SubsecondTime ready = std::max(next.accepted, *writer);
   const SubsecondTime start = std::max(ready, next.not_before);
   m_statistics.total_barrier_delay += start - ready;
   *writer             = start + next.cost(start);
   m_last_completion   = *writer;
   const auto position = std::ranges::upper_bound(m_entries, *writer, {}, &Entry::completion);
   m_entries.insert(position, { next.address, next.accepted, start, *writer });
   if (m_parameters.read_priority == ReadPriority::ONE_WRITE)
      rememberCompletion(next.accepted, *writer);
   if (next.done)
      next.done(*writer);
}

void
NvmWriteQueue::advance(const SubsecondTime now)
{
   while (!m_pending.empty() && getNextStart() <= now)
      issueOne();
}

SubsecondTime
NvmWriteQueue::flush()
{
   while (!m_pending.empty())
      issueOne();
   return *std::ranges::max_element(m_writers);
}

SubsecondTime
NvmWriteQueue::read(const SubsecondTime now)
{
   // What started before the read is in the memory when it arrives
   advance(now);
   SubsecondTime delay = getReadDelay(now);
   // A read that waits for the queue to empty lets the next writes start meanwhile
   if (m_parameters.reorder && m_parameters.read_priority == ReadPriority::THRESHOLD)
   {
      const auto limit = static_cast<size_t>(m_parameters.read_priority_threshold * m_parameters.num_entries);
      SubsecondTime at = now + getBlockedDelay(now);
      advance(at);
      removeCompleted(at);
      while (getNumTaken() > limit)
      {
         while (m_entries.empty())
            issueOne();
         at = m_entries.front().completion;
         advance(at);
         removeCompleted(at);
      }
      delay = at - now;
   }
   m_statistics.total_read_delay += delay;
   return delay;
}

SubsecondTime
NvmWriteQueue::getReadDelay(const SubsecondTime now) const
{
   switch (m_parameters.read_priority)
   {
      case ReadPriority::NONE: return getBlockedDelay(now);
      case ReadPriority::THRESHOLD: return getThresholdDelay(now);
      case ReadPriority::ONE_WRITE:
      {
         const auto next = std::ranges::upper_bound(m_completions, now);
         return next == m_completions.end() ? SubsecondTime::Zero() : std::min(getThresholdDelay(now), *next - now);
      }
      case ReadPriority::ALWAYS: break;
   }
   return SubsecondTime::Zero();
}

SubsecondTime
NvmWriteQueue::getThresholdDelay(const SubsecondTime now) const
{
   const SubsecondTime from = now + getBlockedDelay(now);
   const auto limit         = static_cast<size_t>(m_parameters.read_priority_threshold * m_parameters.num_entries);
   const auto isPending     = [=](const Entry& entry) { return entry.accepted <= from && entry.completion > from; };
   size_t pending           = std::ranges::count_if(m_entries, isPending);
   if (pending <= limit)
      return from - now;
   for (const auto& entry: m_entries)// by completion
      if (isPending(entry) && pending-- == limit + 1)
         return entry.completion - now;
   return from - now;
}

// Reads come out of order by little, so what ended long before this write is not needed any more
void
NvmWriteQueue::rememberCompletion(const SubsecondTime accepted, const SubsecondTime completion)
{
   const SubsecondTime margin = SubsecondTime::US(10);
   while (!m_completions.empty() && m_completions.front() + margin < accepted)
      m_completions.pop_front();
   m_completions.insert(std::ranges::upper_bound(m_completions, completion), completion);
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
