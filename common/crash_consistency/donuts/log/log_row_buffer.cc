#include "log_row_buffer.h"

#include <algorithm>

namespace donuts
{

LogRowBuffer::LogRowBuffer(const Parameters& parameters) :
    m_parameters(parameters),
    m_busy_from(SubsecondTime::Zero()),
    m_busy_until(SubsecondTime::Zero())
{
   m_open.reserve(parameters.capacity);
   m_closing.reserve(parameters.capacity);
}

SubsecondTime
LogRowBuffer::getBusyDelay(const SubsecondTime now) const
{
   return now >= m_busy_from && now < m_busy_until ? m_busy_until - now : SubsecondTime::Zero();
}

void
LogRowBuffer::append(const IntPtr address, const SubsecondTime now, const UInt64 region)
{
   if (!m_open.empty() && region != m_region)
   {
      ++m_statistics.flushes_switch;
      flush(now);
   }
   m_region = region;
   m_open.push_back(address);
   ++m_statistics.records;
   if (m_open.size() >= m_parameters.capacity)
   {
      ++m_statistics.flushes_full;
      flush(now);
   }
}

SubsecondTime
LogRowBuffer::checkpoint(const SubsecondTime now)
{
   if (!m_open.empty())
   {
      ++m_statistics.flushes_checkpoint;
      flush(now);
   }
   return m_busy_until;
}

SubsecondTime
LogRowBuffer::close(const SubsecondTime now)
{
   if (!m_open.empty())
      flush(now);
   return m_busy_until;
}

SubsecondTime
LogRowBuffer::order(const IntPtr address, const SubsecondTime now)
{
   if (std::ranges::contains(m_open, address))
   {
      ++m_statistics.flushes_order;
      flush(now);
      return m_busy_until;
   }
   return std::ranges::contains(m_closing, address) ? m_busy_until : SubsecondTime::Zero();
}

void
LogRowBuffer::flush(const SubsecondTime now)
{
   if (m_timed)
   {
      const SubsecondTime start = std::max(now, m_busy_until);
      if (start > m_busy_until)
         m_busy_from = start;
      m_busy_until = start + m_parameters.flush_latency;
   }
   m_closing.swap(m_open);
   m_open.clear();
   ++m_num_flushes;
}

}// namespace donuts
