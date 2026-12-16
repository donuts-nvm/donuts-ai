#include "log_nvm_cntlr.h"
#include "config.h"
#include "config.hpp"
#include "log.h"
#include "memory_manager_base.h"
#include "core.h"
#include "nvm_perf_model.h"
#include "shmem_perf.h"
#include "simulator.h"
#include "stats.h"

#include <algorithm>

namespace donuts
{

std::optional<LogRowBuffer::Parameters>
loadLogParameters(const UInt32 cache_block_size)
{
   auto* const cfg     = Sim()->getCfg();
   const String policy = cfg->getString("perf_model/nvm/log_policy");
   if (policy == "none")
      return std::nullopt;

   LOG_ASSERT_ERROR(policy == "lor", "Invalid perf_model/nvm/log_policy: '%s' (expected: none, lor)", policy.c_str());
   LOG_ASSERT_ERROR(Sim()->getMechanismType() == crash_consistency::MechanismType::DONUTS,
                    "perf_model/nvm/log_policy needs crash_consistency/mechanism = donuts");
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

   return LogRowBuffer::Parameters{ .capacity      = static_cast<UInt32>(size / record_size),
                                    .flush_latency = SubsecondTime::FS() * static_cast<uint64_t>(TimeConverter<float>::NStoFS(ns)) };
}

LogNvmCntlr::LogNvmCntlr(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model, const UInt32 cache_block_size,
                         AddressHomeLookup* address_home_lookup, const LogRowBuffer::Parameters& parameters) :
    DramCntlr(memory_manager, shmem_perf_model, cache_block_size, address_home_lookup),
    m_log(parameters),
    m_nvm(dynamic_cast<NvmPerfModel&>(*getDramPerfModel())),
    m_checkpoint_done(SubsecondTime::Zero()),
    m_total_read_delay(SubsecondTime::Zero())
{
   const core_id_t core_id = memory_manager->getCore()->getId();
   auto& statistics        = m_log.getStatistics();
   registerStatsMetric("log", core_id, "records", &statistics.records);
   registerStatsMetric("log", core_id, "requests", &m_num_requests);
   registerStatsMetric("log", core_id, "flushes-full", &statistics.flushes_full);
   registerStatsMetric("log", core_id, "flushes-checkpoint", &statistics.flushes_checkpoint);
   registerStatsMetric("log", core_id, "flushes-order", &statistics.flushes_order);
   registerStatsMetric("log", core_id, "total-read-delay", &m_total_read_delay);
   registerStatsMetric("log", core_id, "total-write-delay", &m_nvm.getWriteQueue()->getStatistics().total_barrier_delay);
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
   if (!setTimed(requester))
   {
      m_log.append(address, now);
      return DramCntlr::getDataFromDram(address, requester, data_buf, now, perf, is_metadata);
   }

   // The command that reads and records waits for the log bank
   const SubsecondTime wait = m_log.getBusyDelay(now);
   perf->updateTime(now);
   perf->updateTime(now + wait, ShmemPerf::DRAM_QUEUE);

   const auto [latency, hit_where] = DramCntlr::getDataFromDram(address, requester, data_buf, now + wait, perf, is_metadata);
   m_log.append(address, now + wait + latency);
   m_total_read_delay += wait;
   return { wait + latency, hit_where };
}

boost::tuple<SubsecondTime, HitWhere::where_t>
LogNvmCntlr::putDataToDram(const IntPtr address, const core_id_t requester, Byte* data_buf, const SubsecondTime now,
                           const bool is_metadata)
{
   const bool timed            = setTimed(requester);
   const SubsecondTime ordered = m_log.order(address, now);
   if (timed)
      m_nvm.setWriteBarrier(std::max(m_checkpoint_done, ordered));
   const auto result = DramCntlr::putDataToDram(address, requester, data_buf, now, is_metadata);
   m_nvm.setWriteBarrier(SubsecondTime::Zero());
   return result;
}

void
LogNvmCntlr::handleLogReq(const IntPtr address, const core_id_t requester, const SubsecondTime now)
{
   setTimed(requester);
   ++m_num_requests;
   m_log.append(address, now + m_log.getBusyDelay(now));
}

void
LogNvmCntlr::handleLogCheckpointReq(const core_id_t requester, const SubsecondTime now)
{
   const bool timed         = setTimed(requester);
   const SubsecondTime done = m_log.checkpoint(now);
   if (timed)
      m_checkpoint_done = std::max(m_checkpoint_done, done);
}

}// namespace donuts
