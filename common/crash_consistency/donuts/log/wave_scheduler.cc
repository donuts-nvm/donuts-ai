#include "wave_scheduler.h"

#include <algorithm>

using donuts::WaveScheduler;

WaveScheduler::WaveScheduler(RowMemory& memory, LogRowBuffer& log, const UInt32 capacity) :
    m_memory(memory),
    m_log(log),
    m_capacity(capacity),
    m_pending(memory.getNumBanks(), false),
    m_closing(memory.getNumBanks(), false),
    m_rows(memory.getNumBanks(), 0),
    m_next(SubsecondTime::Zero()),
    m_last_done(SubsecondTime::Zero())
{}

SubsecondTime
WaveScheduler::write(const IntPtr address, const SubsecondTime now, const UInt64 region)
{
   advance(now);
   SubsecondTime delay = SubsecondTime::Zero();
   if (m_waiting.size() >= m_capacity)
   {
      ++m_statistics.full;
      m_next = std::max(m_next, now);
      while (!issueWave()) {}
      delay = m_next - now;
   }
   // An empty buffer: nothing starts before this write arrives
   if (m_waiting.empty())
      m_next = std::max(m_next, now);
   m_waiting.push_back({ address, region, now });
   ++m_statistics.writes;
   return delay;
}

SubsecondTime
WaveScheduler::read(const IntPtr address, const SubsecondTime now)
{
   advance(now);
   updatePending();
   const RowAddress at = m_memory.locate(address);
   if (at.row == m_rows[at.bank])
      return SubsecondTime::Zero();

   if (m_pending[at.bank])
   {
      const SubsecondTime done = m_log.close(now);
      ++m_statistics.flushes_read;
      updatePending();
      m_next = std::max(m_next, done);
   }
   else if (!m_closing[at.bank])
      return SubsecondTime::Zero();

   return std::max(now, m_log.getBusyUntil()) - now;
}

void
WaveScheduler::advance(const SubsecondTime now)
{
   while (m_ending && m_next <= now)
   {
      if (m_waiting.empty())
         finishEpoch();
      else
         issueWave();
   }
}

SubsecondTime
WaveScheduler::drain(const SubsecondTime now)
{
   if (!m_ending && m_waiting.empty())
      return std::max(now, m_last_done);

   while (!m_waiting.empty())
      issueWave();
   finishEpoch();
   return m_last_done;
}

bool
WaveScheduler::issueWave()
{
   updatePending();

   // The rows with pending records are those of the wave in progress: no other row of their banks enters
   std::vector<RowAddress> rows;
   for (UInt32 bank = 0; bank < m_pending.size(); ++bank)
   {
      if (m_pending[bank])
         rows.push_back({ bank, m_rows[bank] });
   }
   const size_t num_open = rows.size();
   for (const Write& write: m_waiting)
      rows.push_back(m_memory.locate(write.address));

   std::vector<size_t> wave = selectWave(rows);
   std::erase_if(wave, [=](const size_t position) { return position < num_open; });
   if (wave.empty())
   {
      m_next = m_log.close(m_next);
      ++m_statistics.flushes_conflict;
      updatePending();
      return false;
   }

   // The old values are copied through the log bank
   SubsecondTime start = std::max(m_next, m_log.getBusyUntil());
   for (const size_t position: wave)
      start = std::max(start, m_waiting[position - num_open].arrival);

   SubsecondTime end = start;
   for (const size_t position: wave)
   {
      const Write& write              = m_waiting[position - num_open];
      const RowAddress at             = rows[position];
      const SubsecondTime in_the_bank = m_memory.write(write.address, start);
      end                             = std::max(end, in_the_bank);

      updatePending();
      m_log.append(write.address, in_the_bank, write.region);
      // A full row buffer was closed with this record in it; otherwise it was, at most, closed before it
      const bool in_buffer = m_log.hasPending();
      if (in_buffer)
         updatePending();
      m_pending[at.bank] = true;
      m_rows[at.bank]    = at.row;
      if (!in_buffer)
         updatePending();
   }
   for (auto position = wave.rbegin(); position != wave.rend(); ++position)
      m_waiting.erase(m_waiting.begin() + static_cast<ptrdiff_t>(*position - num_open));

   ++m_statistics.waves;
   m_next = end;
   return true;
}

void
WaveScheduler::finishEpoch()
{
   updatePending();
   SubsecondTime now = m_next;
   if (std::ranges::contains(m_pending, true))
   {
      now = m_log.close(now);
      ++m_statistics.flushes_end;
      updatePending();
   }
   else if (std::ranges::contains(m_closing, true))
      now = std::max(now, m_log.getBusyUntil());

   m_last_done = m_memory.closeRows(now);
   m_next      = now;
   m_ending    = false;
}

void
WaveScheduler::updatePending()
{
   if (m_log.getNumFlushes() == m_seen_flushes)
      return;
   m_seen_flushes = m_log.getNumFlushes();
   m_closing      = m_pending;
   m_pending.assign(m_pending.size(), false);
}
