#include "nvm_perf_model_banks.h"
#include "config.hpp"
#include "log.h"
#include "simulator.h"

#include <algorithm>

NvmPerfModelBanks::NvmPerfModelBanks(const core_id_t core_id, const UInt32 cache_block_size, const String& technology,
                                     const String& name, AddressHomeLookup* address_home_lookup) :
    NvmPerfModel(core_id, cache_block_size, technology, name),
    m_cache_block_size(cache_block_size),
    m_device(core_id, cache_block_size, address_home_lookup, name + "-banks"),
    m_blocked_until(SubsecondTime::Zero())
{
   LOG_ASSERT_ERROR(getWriteQueue(), "perf_model/nvm/banks needs perf_model/dram/write_queue/enabled = true");
   getWriteQueue()->setRowOpen([this](const IntPtr address) { return m_device.isRowOpen(address); });
}

donuts::WaveScheduler&
NvmPerfModelBanks::attachLog(donuts::LogRowBuffer& log)
{
   LOG_ASSERT_ERROR(!m_scheduler, "The log of the NVM is already attached");
   const UInt32 capacity = Sim()->getCfg()->getInt("perf_model/dram/write_queue/num_entries");
   m_scheduler           = std::make_unique<donuts::WaveScheduler>(static_cast<donuts::RowMemory&>(*this), log, capacity);
   return *m_scheduler;
}

SubsecondTime
NvmPerfModelBanks::write(const IntPtr address, const SubsecondTime now)
{
   return now + m_device.getAccessLatency(now, m_cache_block_size, m_requester, address, DramCntlrInterface::WRITE,
                                          &m_no_perf, false);
}

SubsecondTime
NvmPerfModelBanks::getAccessLatency(const SubsecondTime pkt_time, const UInt64 pkt_size, const core_id_t requester,
                                    const IntPtr address, const DramCntlrInterface::access_t access_type, ShmemPerf* perf,
                                    const bool is_metadata)
{
   if (!isTimed(requester))
      return SubsecondTime::Zero();
   const std::lock_guard guard(m_lock);
   m_requester = requester;

   auto& queue = *getWriteQueue();
   SubsecondTime latency;
   if (access_type == DramCntlrInterface::READ)
   {
      SubsecondTime wait = queue.read(pkt_time);
      if (pkt_time < m_blocked_until)
         wait = std::max(wait, m_blocked_until - pkt_time);
      if (m_scheduler)
         wait += m_scheduler->read(address, pkt_time + wait);
      perf->updateTime(pkt_time);
      perf->updateTime(pkt_time + wait, ShmemPerf::DRAM_QUEUE);
      latency = wait
              + m_device.getAccessLatency(pkt_time + wait, pkt_size, requester, address, access_type, perf, is_metadata);
   }
   else if (m_wave_region)
   {
      LOG_ASSERT_ERROR(m_scheduler, "Waves without a log");
      latency         = m_scheduler->write(address, pkt_time, *m_wave_region);
      m_blocked_until = std::max(m_blocked_until, pkt_time + latency);
   }
   else
   {
      if (m_scheduler)
         m_scheduler->advance(pkt_time);
      latency = queue.write(
         address, pkt_time,
         // By value: with reorder the write starts after this call returns
         [this, pkt_size, requester, address, access_type, is_metadata](const SubsecondTime start) {
            return m_device.getAccessLatency(start, pkt_size, requester, address, access_type, &m_no_perf, is_metadata);
         },
         getWriteBarrier(), takeWriteDone());
   }

   account(access_type, latency);
   return latency;
}

SubsecondTime
NvmPerfModelBanks::acceptWrites(const SubsecondTime now)
{
   // m_blocked_until: the writes of the waves do not go through the write queue
   return std::max(NvmPerfModel::acceptWrites(now), m_blocked_until);
}

SubsecondTime
NvmPerfModelBanks::drainWrites(const SubsecondTime now)
{
   // The writes of the queue reach the row buffers, and then the waves and the rows reach the cells
   const SubsecondTime in_rows = NvmPerfModel::drainWrites(now);
   if (!m_scheduler)
      return std::max(in_rows, m_device.closeRows(in_rows));
   m_scheduler->endEpoch(in_rows);
   return std::max(in_rows, m_scheduler->drain(in_rows));
}

SubsecondTime
NvmPerfModelBanks::writePointer(const SubsecondTime, const SubsecondTime start)
{
   return m_device.writePointer(start);
}

void
NvmPerfModelBanks::endEpoch(const SubsecondTime now)
{
   if (!m_scheduler)
      return;
   m_scheduler->endEpoch(now);
   m_scheduler->advance(now);
}
