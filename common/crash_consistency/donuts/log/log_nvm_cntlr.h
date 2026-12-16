#pragma once

#include "dram_cntlr.h"
#include "log_row_buffer.h"

#include <optional>

class NvmPerfModel;

namespace donuts
{

// The row buffer of the log, from perf_model/nvm/log_policy and perf_model/nvm/log_row_buffer, or
// nothing if there is no log. Ends the simulation if the configuration cannot keep one
[[nodiscard]] std::optional<LogRowBuffer::Parameters> loadLogParameters(UInt32 cache_block_size);

// Memory controller of an NVM that keeps an undo log with Logging-on-Read (thesis, subsec:DonutsLoR):
//  - a block read from the NVM is recorded as it is read, at no cost while the log bank is free;
//  - so is a block that the LLC asks for (LOG_REQ), because it modifies for the first time in an epoch a
//    block that it has had since an earlier one. No data crosses the channel;
//  - a commit closes the log row buffer (LOG_CHECKPOINT_REQ) before its writes reach the cells.
// The request that fills the row buffer does not wait: the data is sent before the record is written.
// Those who need the log bank while it closes the row do, and so do the writes that have to follow it.
class LogNvmCntlr final : public PrL1PrL2DramDirectoryMSI::DramCntlr
{
public:
   LogNvmCntlr(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model, UInt32 cache_block_size,
               AddressHomeLookup* address_home_lookup, const LogRowBuffer::Parameters& parameters);

   boost::tuple<SubsecondTime, HitWhere::where_t> getDataFromDram(IntPtr address, core_id_t requester, Byte* data_buf,
                                                                  SubsecondTime now, ShmemPerf* perf, bool is_metadata) override;
   boost::tuple<SubsecondTime, HitWhere::where_t> putDataToDram(IntPtr address, core_id_t requester, Byte* data_buf,
                                                                SubsecondTime now, bool is_metadata) override;

   void handleLogReq(IntPtr address, core_id_t requester, SubsecondTime now) override;
   void handleLogCheckpointReq(core_id_t requester, SubsecondTime now) override;

   void enablePerfModel() override;
   void disablePerfModel() override;

private:
   LogRowBuffer m_log;
   NvmPerfModel& m_nvm;
   bool m_enabled                = false;
   SubsecondTime m_checkpoint_done;// no later write reaches the cells before this
   UInt64 m_num_requests = 0;
   SubsecondTime m_total_read_delay;

   // As the performance model of the memory, the log costs nothing outside the region of interest.
   // Returns whether the request of this core takes time
   bool setTimed(core_id_t requester);
};

}// namespace donuts
