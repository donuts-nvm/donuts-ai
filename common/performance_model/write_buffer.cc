#include "write_buffer.h"

#include <algorithm>

WriteBuffer::WriteBuffer(const UInt32 num_entries) : m_num_entries(num_entries) {}

SubsecondTime
WriteBuffer::write(const SubsecondTime now, const SubsecondTime service_time)
{
   ++m_statistics.writes;
   if (m_num_entries == 0)
   {
      m_statistics.total_wait += service_time;
      return service_time;
   }
   m_latest_arrival = std::max(m_latest_arrival, now);

   // Full while num_entries of those ahead have not left: the first of these to leave gives the place
   SubsecondTime accepted = now;
   if (const SubsecondTime place = getLatestEnd(now, m_num_entries); place != SubsecondTime::Zero())
   {
      ++m_statistics.full;
      accepted = place;
      m_statistics.total_wait += accepted - now;
   }
   // One at a time: after those ahead
   SubsecondTime start = accepted;
   for (auto entry = m_entries.rbegin(); entry != m_entries.rend() && entry->end > start; ++entry)
      if (entry->arrival <= now)
         start = entry->end;
   add(now, start + service_time);
   return accepted - now;
}

SubsecondTime
WriteBuffer::reserve(const SubsecondTime now, const bool waits)
{
   ++m_statistics.writes;
   m_latest_arrival = std::max(m_latest_arrival, now);
   if (!waits)
   {
      m_pending.push_back(now);
      return SubsecondTime::Zero();
   }

   const size_t pending = getNumPending(now, m_num_entries);
   // With no entries, or with as many without an answer, only an answer to come tells when there is a place:
   // that of the write num_entries before this one, or its own with no entries
   if (m_num_entries == 0 || pending >= m_num_entries)
   {
      if (m_num_entries != 0)
         ++m_statistics.full;
      m_pending.push_back(now);
      m_waiting.push_back({ now, m_num_answers + m_pending.size() - m_num_entries });
      return SubsecondTime::Zero();
   }

   SubsecondTime wait = SubsecondTime::Zero();
   if (const SubsecondTime place = getLatestEnd(now, m_num_entries - pending); place != SubsecondTime::Zero())
   {
      ++m_statistics.full;
      wait = place - now;
      m_statistics.total_wait += wait;
   }
   m_pending.push_back(now);
   return wait;
}

SubsecondTime
WriteBuffer::complete(const SubsecondTime time)
{
   // The answers come in the order of the writes
   if (!m_pending.empty())
   {
      add(m_pending.front(), time);
      m_pending.pop_front();
   }
   ++m_num_answers;
   if (m_waiting.empty() || m_waiting.front().answer > m_num_answers)
      return SubsecondTime::Zero();
   const SubsecondTime since = m_waiting.front().since;
   m_waiting.pop_front();
   if (time > since)
      m_statistics.total_wait += time - since;
   return time;
}

UInt32
WriteBuffer::getNumUsed(const SubsecondTime now) const
{
   const auto taken = std::ranges::count_if(m_entries, [now](const Entry& e) { return e.arrival <= now && e.end > now; });
   return static_cast<UInt32>(taken + getNumPending(now, m_pending.size()));
}

SubsecondTime
WriteBuffer::getLatestEnd(const SubsecondTime now, size_t n) const
{
   for (auto entry = m_entries.rbegin(); entry != m_entries.rend() && entry->end > now; ++entry)
      if (entry->arrival <= now && --n == 0)
         return entry->end;
   return SubsecondTime::Zero();
}

size_t
WriteBuffer::getNumPending(const SubsecondTime now, const size_t limit) const
{
   size_t count = 0;
   for (const SubsecondTime& arrival: m_pending)
   {
      if (count >= limit)
         break;
      count += arrival <= now;
   }
   return count;
}

void
WriteBuffer::add(const SubsecondTime arrival, const SubsecondTime end)
{
   auto position = m_entries.end();
   while (position != m_entries.begin() && std::prev(position)->end > end)
      --position;
   m_entries.insert(position, { arrival, end });

   // Those that ended before the latest arrival are only kept for the writes that come a little out of order
   const size_t kept = 4 * static_cast<size_t>(m_num_entries) + 64;
   while (m_entries.size() > kept && m_entries.front().end <= m_latest_arrival)
      m_entries.pop_front();
}
