#pragma once

#include "dram_perf_model.h"
#include "nvm_write_queue.h"

#include <optional>

// Timing of a non-volatile main memory: as the DRAM models, the latency of an access is
// queue + bus transfer + device, but the device has one latency to read and another to write.
//
// perf_model/dram/technology selects the memory and names the section that holds its latencies,
// perf_model/<technology>/{read,write}_latency. The remaining keys are those of perf_model/dram.
//
// There are no banks, rows or row buffer (but see NvmPerfModelBanks). Whether anyone waits for a write is up to the caller:
// the directory ignores the latency of a write (dram_cntlr_interface.cc), which then costs nothing
// unless perf_model/dram/write_queue is enabled (see NvmWriteQueue).
class NvmPerfModel : public DramPerfModel
{
public:
   // The technology of the main memory, or nothing if it is DRAM
   [[nodiscard]] static std::optional<String> loadTechnology();

   // name: the object of the statistics, "dram" when the NVM is the whole main memory
   // address_home_lookup: needed with perf_model/nvm/banks/enabled
   static NvmPerfModel* create(core_id_t core_id, UInt32 cache_block_size, const String& technology, const String& type,
                               const String& name = "dram", AddressHomeLookup* address_home_lookup = nullptr);

   SubsecondTime getAccessLatency(SubsecondTime pkt_time, UInt64 pkt_size, core_id_t requester, IntPtr address,
                                  DramCntlrInterface::access_t access_type, ShmemPerf* perf, bool is_metadata) override;

   // The next writes do not reach the cells before this time (the log, which goes first). Needs the
   // write queue, without which nobody waits for a write
   void setWriteBarrier(const SubsecondTime not_before) { m_write_barrier = not_before; }
   // All the writes of an epoch arrived, at this time. Returns when the epoch is persisted: now, or, with
   // crash_consistency/donuts/persist_at_cells, when those writes and then the pointer to the last persisted
   // epoch are in the cells (thesis, subsec:DonutsEstado)
   [[nodiscard]] SubsecondTime persist(SubsecondTime now);
   [[nodiscard]] NvmWriteQueue* getWriteQueue() { return m_write_queue ? &*m_write_queue : nullptr; }

protected:
   NvmPerfModel(core_id_t core_id, UInt32 cache_block_size, const String& technology, const String& name);

   [[nodiscard]] SubsecondTime getWriteBarrier() const { return m_write_barrier; }
   // Whether this access takes time
   [[nodiscard]] bool isTimed(core_id_t requester) const;
   // When every write received until now is in the cells
   [[nodiscard]] virtual SubsecondTime drainWrites(SubsecondTime now);
   // Writes the pointer, which starts after start. Returns when it is in the cells
   [[nodiscard]] virtual SubsecondTime writePointer(SubsecondTime now, SubsecondTime start);
   // Adds an access to the statistics
   void account(DramCntlrInterface::access_t access_type, SubsecondTime latency);

   // nullptr if the queues are disabled
   [[nodiscard]] QueueModel* createQueueModel(const String& suffix) const;

   [[nodiscard]] SubsecondTime getMeanAccessCost(DramCntlrInterface::access_t access_type) const
   {
      return access_type == DramCntlrInterface::READ ? m_read_cost : m_write_cost;
   }

private:
   const core_id_t m_core_id;
   const String m_name;
   const UInt32 m_cache_block_size;
   const ComponentBandwidth m_bandwidth;
   const SubsecondTime m_read_cost;
   const SubsecondTime m_write_cost;

   std::optional<NvmWriteQueue> m_write_queue;
   const bool m_persist_at_cells;
   SubsecondTime m_write_barrier = SubsecondTime::Zero();

   SubsecondTime m_total_access_latency;
   SubsecondTime m_total_read_access_latency;
   SubsecondTime m_total_write_access_latency;

   // Also accounts for the delay in the statistics
   virtual SubsecondTime computeQueueDelay(SubsecondTime pkt_time, SubsecondTime processing_time, core_id_t requester,
                                           DramCntlrInterface::access_t access_type) = 0;
   virtual SubsecondTime computeAccessCost(DramCntlrInterface::access_t access_type) { return getMeanAccessCost(access_type); }
};
