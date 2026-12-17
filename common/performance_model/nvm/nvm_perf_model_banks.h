#pragma once

#include "nvm_perf_model.h"
#include "nvm_row_device.h"
#include "shmem_perf.h"
#include "wave_scheduler.h"

#include <memory>
#include <optional>

// An NVM with banks and rows (perf_model/nvm/banks/enabled = true): the latencies come from NvmRowDevice
// instead of perf_model/<technology>/{read,write}_latency and perf_model/dram/type. Writes go through the
// write queue, which this needs, or wait for the waves of Logging-on-Write (WaveScheduler).
class NvmPerfModelBanks final : public NvmPerfModel, private donuts::RowMemory
{
public:
   NvmPerfModelBanks(core_id_t core_id, UInt32 cache_block_size, const String& technology, const String& name,
                     AddressHomeLookup* address_home_lookup);

   SubsecondTime getAccessLatency(SubsecondTime pkt_time, UInt64 pkt_size, core_id_t requester, IntPtr address,
                                  DramCntlrInterface::access_t access_type, ShmemPerf* perf, bool is_metadata) override;

   // The controller has the row buffer of the log, on which the waves depend. Called once, before any access
   donuts::WaveScheduler& attachLog(donuts::LogRowBuffer& log);
   // The next writes wait for a wave, with their records in this log region; nothing: they are issued at once
   void setWaveRegion(const std::optional<UInt64> region) { m_wave_region = region; }
   SubsecondTime acceptWrites(SubsecondTime now) override;
   // All the writes of an epoch have arrived: their rows are written to the cells
   void endEpoch(SubsecondTime now);

private:
   const UInt32 m_cache_block_size;
   NvmRowDevice m_device;
   std::unique_ptr<donuts::WaveScheduler> m_scheduler;
   std::optional<UInt64> m_wave_region;
   SubsecondTime m_blocked_until;// the write buffer of the waves had no room
   core_id_t m_requester = 0;
   ShmemPerf m_no_perf;// for the writes that nobody waits for

   donuts::RowAddress locate(const IntPtr address) const override { return m_device.locate(address); }
   UInt32 getNumBanks() const override { return m_device.getNumBanks(); }
   SubsecondTime write(IntPtr address, SubsecondTime now) override;
   SubsecondTime closeRows(const SubsecondTime now) override { return m_device.closeRows(now); }

   SubsecondTime drainWrites(SubsecondTime now) override;
   SubsecondTime writePointer(SubsecondTime now, SubsecondTime start) override;

   // Not used: the queues are those of the device
   SubsecondTime computeQueueDelay(SubsecondTime, SubsecondTime, core_id_t, DramCntlrInterface::access_t) override
   {
      return SubsecondTime::Zero();
   }
};
