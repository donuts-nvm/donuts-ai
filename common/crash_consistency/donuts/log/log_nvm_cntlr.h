#pragma once

#include "dram_cntlr.h"
#include "epoch_predictor.h"
#include "log_row_buffer.h"

#include <optional>

class NvmPerfModel;
class NvmPerfModelBanks;

namespace donuts
{

class WaveScheduler;

// The log of DONUTS, from perf_model/nvm/log_policy
enum class LogPolicy
{
   NONE,
   LOR,
   LOW,
   HYBRID// LoR or LoW, chosen at each epoch by the EpochPredictor
};

[[nodiscard]] LogPolicy loadLogPolicy();
// The default strategy of the hybrid policy, perf_model/epoch_predictor/default_mode
[[nodiscard]] LogStrategy loadDefaultStrategy();

struct LogConfig
{
   LogPolicy policy;
   LogRowBuffer::Parameters buffer;// unused without a log
   bool waves;                     // perf_model/nvm/low/waves
};

// Nothing if the plain memory controller serves: no log and no banks, or no DONUTS. Ends the simulation
// if the configuration cannot keep the log
[[nodiscard]] std::optional<LogConfig> loadLogConfig(UInt32 cache_block_size);

// What LOG_CHECKPOINT_REQ carries: the strategy of the epoch that ends, whose writes follow, and of that
// which starts
[[nodiscard]] constexpr IntPtr
encodeStrategies(const LogStrategy ending, const LogStrategy starting)
{
   return static_cast<IntPtr>(ending) | static_cast<IntPtr>(starting) << 1;
}

// Memory controller of an NVM that keeps an undo log for DONUTS:
//  - Logging-on-Read (thesis, subsec:DonutsLoR): a block read from the NVM is recorded as it is read, and
//    so is a block that the LLC modifies for the first time in an epoch and has had since an earlier one
//    (LOG_REQ). A commit closes the log row buffer (LOG_CHECKPOINT_REQ) before its writes reach the cells;
//  - Logging-on-Write (subsec:DonutsLoW): a block is recorded as it is written after its epoch ends. With
//    waves (perf_model/nvm/low/waves) the WaveScheduler keeps the records ahead of the data. Without them
//    the row buffer of the log is closed only when full and at the end of the epoch, as in the published
//    results, and nothing guarantees that a record reaches the cells before the data: for comparison only;
//  - hybrid (sec:DonutsHibrida): each epoch uses one of the two, to the end of its persistence.
// With banks and no log, it only ends the epochs in the memory, which writes the modified rows.
class LogNvmCntlr final : public PrL1PrL2DramDirectoryMSI::DramCntlr
{
public:
   LogNvmCntlr(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model, UInt32 cache_block_size,
               AddressHomeLookup* address_home_lookup, const LogConfig& config);

   boost::tuple<SubsecondTime, HitWhere::where_t> getDataFromDram(IntPtr address, core_id_t requester, Byte* data_buf,
                                                                  SubsecondTime now, ShmemPerf* perf, bool is_metadata) override;
   boost::tuple<SubsecondTime, HitWhere::where_t> putDataToDram(IntPtr address, core_id_t requester, Byte* data_buf,
                                                                SubsecondTime now, bool is_metadata) override;

   void handleLogReq(IntPtr address, core_id_t requester, SubsecondTime now) override;
   void handleLogCheckpointReq(IntPtr strategies, core_id_t requester, SubsecondTime now) override;
   SubsecondTime finishEpoch(SubsecondTime now) override;

   void enablePerfModel() override;
   void disablePerfModel() override;

private:
   const LogConfig m_config;
   LogRowBuffer m_log;
   NvmPerfModel& m_nvm;
   NvmPerfModelBanks* const m_banks;// nullptr without banks
   WaveScheduler* m_scheduler = nullptr;
   bool m_enabled             = false;
   LogStrategy m_current;            // of the running epoch
   LogStrategy m_ending;             // of the epoch whose writes are arriving
   bool m_persisting = false;        // between the LOG_CHECKPOINT_REQ and the PERSIST_REQ
   UInt64 m_epoch    = 0;            // running; its records go to the log region of this number
   SubsecondTime m_checkpoint_done;  // no later write of LoR reaches the cells before this
   UInt64 m_num_requests = 0;
   SubsecondTime m_total_read_delay;

   // As the performance model of the memory, the log costs nothing outside the region of interest.
   // Returns whether the request of this core takes time
   bool setTimed(core_id_t requester);
   [[nodiscard]] bool hasLog() const { return m_config.policy != LogPolicy::NONE; }
};

}// namespace donuts
