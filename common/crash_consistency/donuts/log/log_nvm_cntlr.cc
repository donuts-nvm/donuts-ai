#include "log_nvm_cntlr.h"
#include "config.h"
#include "config.hpp"
#include "log.h"
#include "memory_manager_base.h"
#include "core.h"
#include "nvm_perf_model.h"
#include "nvm_perf_model_banks.h"
#include "shmem_perf.h"
#include "simulator.h"
#include "stats.h"
#include "wave_scheduler.h"

#include <algorithm>

namespace donuts
{

LogPolicy
loadLogPolicy()
{
   const String policy = Sim()->getCfg()->getString("perf_model/nvm/log_policy");
   if (policy == "none")
      return LogPolicy::NONE;
   if (policy == "lor")
      return LogPolicy::LOR;
   if (policy == "low")
      return LogPolicy::LOW;
   LOG_ASSERT_ERROR(policy == "hybrid", "Invalid perf_model/nvm/log_policy: '%s' (expected: none, lor, low, hybrid)",
                    policy.c_str());
   return LogPolicy::HYBRID;
}

LogStrategy
loadDefaultStrategy()
{
   const String mode = Sim()->getCfg()->getString("perf_model/epoch_predictor/default_mode");
   LOG_ASSERT_ERROR(mode == "lor" || mode == "low", "Invalid perf_model/epoch_predictor/default_mode: '%s' (expected: lor, low)",
                    mode.c_str());
   return mode == "lor" ? LogStrategy::LOR : LogStrategy::LOW;
}

std::optional<LogConfig>
loadLogConfig(const UInt32 cache_block_size)
{
   auto* const cfg        = Sim()->getCfg();
   const LogPolicy policy = loadLogPolicy();
   const bool banks       = cfg->getBool("perf_model/nvm/banks/enabled");
   const bool donuts      = Sim()->getMechanismType() == crash_consistency::MechanismType::DONUTS;

   LogConfig config{ .policy = policy,
                     .buffer = { .capacity = 1, .flush_latency = SubsecondTime::Zero() },
                     .waves  = cfg->getBool("perf_model/nvm/low/waves") };
   if (policy == LogPolicy::NONE)
      return banks && donuts ? std::optional(config) : std::nullopt;

   LOG_ASSERT_ERROR(donuts, "perf_model/nvm/log_policy needs crash_consistency/mechanism = donuts");
   LOG_ASSERT_ERROR(banks || policy == LogPolicy::LOR,
                    "perf_model/nvm/log_policy = low and hybrid need perf_model/nvm/banks/enabled = true: the waves "
                    "of Logging-on-Write depend on the rows of the banks");
   LOG_ASSERT_ERROR(cfg->getBool("perf_model/dram/write_queue/enabled"),
                    "The log needs perf_model/dram/write_queue/enabled = true: nobody waits for a write without it");
   LOG_ASSERT_ERROR(!cfg->getBool("perf_model/dram/write_queue/merging"),
                    "The log needs perf_model/dram/write_queue/merging = false: the queue would merge writes of different epochs");

   const String section = "perf_model/nvm/log_row_buffer/";
   LOG_ASSERT_ERROR(cfg->hasKey(section + "size"), "Missing perf_model/nvm/log_row_buffer/size, in bytes");
   LOG_ASSERT_ERROR(cfg->hasKey(section + "flush_latency"), "Missing perf_model/nvm/log_row_buffer/flush_latency, in ns");

   const SInt64 size        = cfg->getInt(section + "size");
   const SInt64 record_size = cfg->getInt(section + "record_size");
   const double ns          = cfg->getFloat(section + "flush_latency");
   LOG_ASSERT_ERROR(record_size >= cache_block_size, "Invalid perf_model/nvm/log_row_buffer/record_size: %" PRId64
                    " (a record holds a block of %u bytes)", record_size, cache_block_size);
   LOG_ASSERT_ERROR(size >= record_size && size <= 1 << 30, "Invalid perf_model/nvm/log_row_buffer/size: %" PRId64
                    " (expected: at least one record of %" PRId64 " bytes)", size, record_size);
   LOG_ASSERT_ERROR(ns >= 0, "Invalid perf_model/nvm/log_row_buffer/flush_latency: %g (expected: nanoseconds, zero or more)", ns);

   config.buffer = { .capacity      = static_cast<UInt32>(size / record_size),
                     .flush_latency = SubsecondTime::FS() * static_cast<uint64_t>(TimeConverter<float>::NStoFS(ns)) };
   return config;
}

LogNvmCntlr::LogNvmCntlr(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model, const UInt32 cache_block_size,
                         AddressHomeLookup* address_home_lookup, const LogConfig& config) :
    DramCntlr(memory_manager, shmem_perf_model, cache_block_size, address_home_lookup),
    m_config(config),
    m_log(config.buffer),
    m_nvm(dynamic_cast<NvmPerfModel&>(*getDramPerfModel())),
    m_banks(dynamic_cast<NvmPerfModelBanks*>(&m_nvm)),
    m_current(config.policy == LogPolicy::LOR      ? LogStrategy::LOR
              : config.policy == LogPolicy::HYBRID ? loadDefaultStrategy()
                                                   : LogStrategy::LOW),
    m_ending(m_current),
    m_checkpoint_done(SubsecondTime::Zero()),
    m_total_read_delay(SubsecondTime::Zero())
{
   const core_id_t core_id = memory_manager->getCore()->getId();
   if (m_banks)
      m_scheduler = &m_banks->attachLog(m_log);
   if (!hasLog())
      return;

   auto& statistics = m_log.getStatistics();
   registerStatsMetric("log", core_id, "records", &statistics.records);
   registerStatsMetric("log", core_id, "requests", &m_num_requests);
   registerStatsMetric("log", core_id, "flushes-full", &statistics.flushes_full);
   registerStatsMetric("log", core_id, "flushes-checkpoint", &statistics.flushes_checkpoint);
   registerStatsMetric("log", core_id, "flushes-order", &statistics.flushes_order);
   registerStatsMetric("log", core_id, "flushes-switch", &statistics.flushes_switch);
   registerStatsMetric("log", core_id, "total-read-delay", &m_total_read_delay);
   registerStatsMetric("log", core_id, "total-write-delay", &m_nvm.getWriteQueue()->getStatistics().total_barrier_delay);
   if (m_scheduler)
   {
      auto& waves = m_scheduler->getStatistics();
      registerStatsMetric("log", core_id, "waves", &waves.waves);
      registerStatsMetric("log", core_id, "wave-writes", &waves.writes);
      registerStatsMetric("log", core_id, "flushes-conflict", &waves.flushes_conflict);
      registerStatsMetric("log", core_id, "flushes-read", &waves.flushes_read);
      registerStatsMetric("log", core_id, "flushes-end", &waves.flushes_end);
      registerStatsMetric("log", core_id, "write-buffer-full", &waves.full);
   }
}

bool
LogNvmCntlr::setTimed(const core_id_t requester)
{
   const bool timed = m_enabled && requester < static_cast<core_id_t>(Config::getSingleton()->getApplicationCores());
   m_log.setTimed(timed);
   return timed;
}

void
LogNvmCntlr::enablePerfModel()
{
   m_enabled = true;
   DramCntlr::enablePerfModel();
}

void
LogNvmCntlr::disablePerfModel()
{
   m_enabled = false;
   DramCntlr::disablePerfModel();
}

boost::tuple<SubsecondTime, HitWhere::where_t>
LogNvmCntlr::getDataFromDram(const IntPtr address, const core_id_t requester, Byte* data_buf, const SubsecondTime now,
                             ShmemPerf* perf, const bool is_metadata)
{
   const bool timed = setTimed(requester);
   if (!hasLog() || m_current != LogStrategy::LOR)
      return DramCntlr::getDataFromDram(address, requester, data_buf, now, perf, is_metadata);
   if (!timed)
   {
      m_log.append(address, now, m_epoch);
      return DramCntlr::getDataFromDram(address, requester, data_buf, now, perf, is_metadata);
   }

   // The command that reads and records waits for the log bank
   const SubsecondTime wait = m_log.getBusyDelay(now);
   perf->updateTime(now);
   perf->updateTime(now + wait, ShmemPerf::DRAM_QUEUE);

   const auto [latency, hit_where] = DramCntlr::getDataFromDram(address, requester, data_buf, now + wait, perf, is_metadata);
   m_log.append(address, now + wait + latency, m_epoch);
   m_total_read_delay += wait;
   return { wait + latency, hit_where };
}

boost::tuple<SubsecondTime, HitWhere::where_t>
LogNvmCntlr::putDataToDram(const IntPtr address, const core_id_t requester, Byte* data_buf, const SubsecondTime now,
                           const bool is_metadata)
{
   const bool timed           = setTimed(requester);
   const LogStrategy strategy = m_persisting ? m_ending : m_current;
   const UInt64 epoch         = m_persisting ? m_epoch - 1 : m_epoch;

   if (hasLog() && strategy == LogStrategy::LOR)
   {
      const SubsecondTime ordered = m_log.order(address, now);
      if (timed)
         m_nvm.setWriteBarrier(std::max(m_checkpoint_done, ordered));
   }
   else if (hasLog() && timed && m_config.waves)
      m_banks->setWaveRegion(epoch);// the record is made when the write is issued
   else if (hasLog())
   {
      // The write command makes the record: it waits for the log bank, as the read that records does in LoR
      const SubsecondTime wait = m_log.getBusyDelay(now);
      if (timed)
         m_nvm.setWriteBarrier(now + wait);
      m_log.append(address, now + wait, epoch);
   }

   const auto result = DramCntlr::putDataToDram(address, requester, data_buf, now, is_metadata);
   m_nvm.setWriteBarrier(SubsecondTime::Zero());
   if (m_banks)
      m_banks->setWaveRegion(std::nullopt);
   return result;
}

void
LogNvmCntlr::handleLogReq(const IntPtr address, const core_id_t requester, const SubsecondTime now)
{
   setTimed(requester);
   if (m_scheduler)
      m_scheduler->advance(now);
   ++m_num_requests;
   m_log.append(address, now + m_log.getBusyDelay(now), m_epoch);
}

void
LogNvmCntlr::handleLogCheckpointReq(const IntPtr strategies, const core_id_t requester, const SubsecondTime now)
{
   const bool timed = setTimed(requester);
   // The waves that are left of an earlier epoch end before this one starts to persist
   if (m_scheduler)
      m_scheduler->drain(now);

   m_ending  = static_cast<LogStrategy>(strategies & 1);
   m_current = static_cast<LogStrategy>(strategies >> 1 & 1);
   if (m_ending == LogStrategy::LOR)
   {
      const SubsecondTime done = m_log.checkpoint(now);
      if (timed)
         m_checkpoint_done = std::max(m_checkpoint_done, done);
   }
   m_persisting = true;
   ++m_epoch;
}

SubsecondTime
LogNvmCntlr::finishEpoch(const SubsecondTime now)
{
   if (m_banks && m_enabled)
      m_banks->endEpoch(now);
   // Without waves the records of LoW are closed here
   if (hasLog() && m_ending == LogStrategy::LOW && !m_config.waves)
      m_log.checkpoint(now);
   m_persisting = false;
   return DramCntlr::finishEpoch(now);
}

}// namespace donuts
