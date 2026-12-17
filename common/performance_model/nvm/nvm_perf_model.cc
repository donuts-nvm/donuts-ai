#include "hooks_manager.h"
#include "nvm_perf_model.h"
#include "nvm_perf_model_banks.h"
#include "config.h"
#include "config.hpp"
#include "log.h"
#include "nvm_perf_model_constant.h"
#include "nvm_perf_model_normal.h"
#include "nvm_perf_model_readwrite.h"
#include "shmem_perf.h"
#include "simulator.h"
#include "stats.h"

#include <algorithm>
#include <array>
#include <limits>

namespace
{
constexpr auto TECHNOLOGY_KEY = "perf_model/dram/technology";
constexpr std::array TECHNOLOGIES{ "nvm", "optane", "pcm", "stt-ram", "memristor", "reram" };

SubsecondTime
loadLatency(const String& technology, const String& parameter)
{
   const String key = "perf_model/" + technology + "/" + parameter;
   const double ns  = Sim()->getCfg()->getFloat(key);
   LOG_ASSERT_ERROR(ns >= 0, "Invalid %s: %g (expected: nanoseconds, zero or more)", key.c_str(), ns);

   // Same conversion as perf_model/dram/latency, so that equal values give equal times
   return SubsecondTime::FS() * static_cast<uint64_t>(TimeConverter<float>::NStoFS(ns));
}

// The section of the technology may set its own bandwidth; otherwise it is that of the DRAM
float
loadBandwidth(const String& technology)
{
   const String own_key   = "perf_model/" + technology + "/per_controller_bandwidth";
   const String key       = Sim()->getCfg()->hasKey(own_key) ? own_key : "perf_model/dram/per_controller_bandwidth";
   const double bandwidth = Sim()->getCfg()->getFloat(key);
   LOG_ASSERT_ERROR(bandwidth > 0, "Invalid %s: %g (expected: GB/s, more than zero)", key.c_str(), bandwidth);
   return 8 * bandwidth;// bytes to bits
}

UInt32
loadCount(const String& key)
{
   const SInt64 value = Sim()->getCfg()->getInt(key);
   LOG_ASSERT_ERROR(value >= 1 && value <= std::numeric_limits<UInt16>::max(), "Invalid %s: %" PRId64 " (expected: 1 to %u)",
                    key.c_str(), value, std::numeric_limits<UInt16>::max());
   return static_cast<UInt32>(value);
}

bool
loadReorder()
{
   const String key = "perf_model/dram/write_queue/scheduler", value = Sim()->getCfg()->getString(key);
   LOG_ASSERT_ERROR(value == "fifo" || value == "frfcfs", "Invalid %s: '%s' (expected: fifo, frfcfs)", key.c_str(), value.c_str());
   return value == "frfcfs";
}

ReadPriority
loadReadPriority(const String& key)
{
   const String value = Sim()->getCfg()->getString(key);
   if (value == "none")
      return ReadPriority::NONE;
   if (value == "threshold")
      return ReadPriority::THRESHOLD;
   if (value == "one_write")
      return ReadPriority::ONE_WRITE;
   LOG_ASSERT_ERROR(value == "always", "Invalid %s: '%s' (expected: none, threshold, one_write, always)", key.c_str(),
                    value.c_str());
   return ReadPriority::ALWAYS;
}
}

std::optional<NvmWriteQueue>
NvmPerfModel::loadWriteQueue()
{
   const String section = "perf_model/dram/write_queue/";
   if (!Sim()->getCfg()->getBool(section + "enabled"))
      return std::nullopt;

   const double threshold = Sim()->getCfg()->getFloat(section + "read_priority_threshold");
   LOG_ASSERT_ERROR(threshold > 0 && threshold <= 1, "Invalid %sread_priority_threshold: %g (expected: in (0, 1])",
                    section.c_str(), threshold);

   return NvmWriteQueue({ .num_entries             = loadCount(section + "num_entries"),
                          .parallel_writes         = loadCount(section + "parallel_writes"),
                          .merging                 = Sim()->getCfg()->getBool(section + "merging"),
                          .enqueue_latency         = loadLatency("dram/write_queue", "enqueue_latency"),
                          .read_priority           = loadReadPriority(section + "read_priority"),
                          .read_priority_threshold = threshold,
                          .reorder                 = loadReorder() });
}

std::optional<String>
NvmPerfModel::loadTechnology()
{
   const String technology = Sim()->getCfg()->getString(TECHNOLOGY_KEY);
   if (technology == "dram")
      return std::nullopt;

   LOG_ASSERT_ERROR(std::ranges::contains(TECHNOLOGIES, technology),
                    "Invalid %s: '%s' (expected: dram, nvm, optane, pcm, stt-ram, memristor, reram)",
                    TECHNOLOGY_KEY, technology.c_str());
   return technology;
}

NvmPerfModel*
NvmPerfModel::create(const core_id_t core_id, const UInt32 cache_block_size, const String& technology, const String& type,
                     const String& name, AddressHomeLookup* address_home_lookup)
{
   if (Sim()->getCfg()->getBool("perf_model/nvm/banks/enabled"))
   {
      LOG_ASSERT_ERROR(address_home_lookup, "perf_model/nvm/banks needs the NVM to be the whole main memory");
      return new NvmPerfModelBanks(core_id, cache_block_size, technology, name, address_home_lookup);
   }

   if (type == "constant")
      return new NvmPerfModelConstant(core_id, cache_block_size, technology, name);
   if (type == "readwrite")
      return new NvmPerfModelReadWrite(core_id, cache_block_size, technology, name);
   if (type == "normal")
      return new NvmPerfModelNormal(core_id, cache_block_size, technology, name);

   LOG_PRINT_ERROR("Invalid NVM model type '%s' in perf_model/dram/type (expected: constant, readwrite, normal)",
                   type.c_str());
   return nullptr;
}

NvmPerfModel::NvmPerfModel(const core_id_t core_id, const UInt32 cache_block_size, const String& technology,
                           const String& name) :
    DramPerfModel(core_id, cache_block_size),
    m_core_id(core_id),
    m_name(name),
    m_cache_block_size(cache_block_size),
    m_bandwidth(loadBandwidth(technology)),
    m_read_cost(loadLatency(technology, "read_latency")),
    m_write_cost(loadLatency(technology, "write_latency")),
    m_write_queue(loadWriteQueue()),
    m_persist_at_cells(Sim()->getCfg()->getBool("crash_consistency/donuts/persist_at_cells")),
    m_reorder(m_write_queue && loadReorder()),
    m_total_access_latency(SubsecondTime::Zero()),
    m_total_read_access_latency(SubsecondTime::Zero()),
    m_total_write_access_latency(SubsecondTime::Zero())
{
   LOG_ASSERT_ERROR(!m_persist_at_cells || m_write_queue,
                    "crash_consistency/donuts/persist_at_cells needs perf_model/dram/write_queue/enabled = true: "
                    "without it nothing knows when a write ends");

   // Without accesses, the writes held back would stay so
   if (m_reorder)
      Sim()->getHooksManager()->registerHook<&NvmPerfModel::handlePeriodic>(HookType::HOOK_PERIODIC, this, HooksManager::ORDER_ACTION);

   registerStatsMetric(name, core_id, "total-access-latency", &m_total_access_latency);
   registerStatsMetric(name, core_id, "total-read-access-latency", &m_total_read_access_latency);
   registerStatsMetric(name, core_id, "total-write-access-latency", &m_total_write_access_latency);

   if (m_write_queue)
   {
      const String queue_name = name + "-write-queue";
      auto& statistics        = m_write_queue->getStatistics();
      registerStatsMetric(queue_name, core_id, "writes", &statistics.writes);
      registerStatsMetric(queue_name, core_id, "merged", &statistics.merged);
      registerStatsMetric(queue_name, core_id, "full", &statistics.full);
      registerStatsMetric(queue_name, core_id, "total-write-delay", &statistics.total_write_delay);
      registerStatsMetric(queue_name, core_id, "total-read-delay", &statistics.total_read_delay);
   }
}

NvmPerfModel::~NvmPerfModel()
{
   if (m_reorder)
      Sim()->getHooksManager()->unregisterHook<&NvmPerfModel::handlePeriodic>(HookType::HOOK_PERIODIC, this);
}

void
NvmPerfModel::handlePeriodic(const UInt64 time_fs)
{
   advance(SubsecondTime::FS(time_fs));
}

void
NvmPerfModel::advance(const SubsecondTime now)
{
   const std::lock_guard guard(m_lock);
   if (m_write_queue && m_enabled)
      m_write_queue->advance(now);
}

bool
NvmPerfModel::notifyNextWrite(NvmWriteQueue::Done done)
{
   const std::lock_guard guard(m_lock);
   if (!m_reorder || !m_enabled)
      return false;
   m_write_done = std::move(done);
   return true;
}

QueueModel*
NvmPerfModel::createQueueModel(const String& suffix) const
{
   if (!Sim()->getCfg()->getBool("perf_model/dram/queue_model/enabled"))
      return nullptr;

   return QueueModel::create(m_name + "-queue" + suffix, m_core_id, Sim()->getCfg()->getString("perf_model/dram/queue_model/type"),
                             m_bandwidth.getRoundedLatency(8 * m_cache_block_size));// bytes to bits
}

SubsecondTime
NvmPerfModel::getAccessLatency(const SubsecondTime pkt_time, const UInt64 pkt_size, const core_id_t requester,
                               const IntPtr address, const DramCntlrInterface::access_t access_type, ShmemPerf* perf,
                               bool /*is_metadata*/)
{
   if (!isTimed(requester))
      return SubsecondTime::Zero();
   const std::lock_guard guard(m_lock);

   const SubsecondTime processing_time = m_bandwidth.getRoundedLatency(8 * pkt_size);// bytes to bits
   SubsecondTime access_cost           = computeAccessCost(access_type);
   SubsecondTime write_queue_delay     = SubsecondTime::Zero();

   if (m_write_queue && access_type == DramCntlrInterface::READ)
   {
      write_queue_delay = m_write_queue->read(pkt_time);
   }
   else if (m_write_queue)
   {
      // The sender waits until the queue accepts the write, and not until the cells hold it
      write_queue_delay = m_write_queue->write(address, pkt_time, [=](SubsecondTime) { return access_cost; },
                                               m_write_barrier, takeWriteDone());
      access_cost       = SubsecondTime::Zero();
   }

   const SubsecondTime queue_delay = write_queue_delay
                                   + computeQueueDelay(pkt_time + write_queue_delay, processing_time, requester, access_type);
   const SubsecondTime access_latency = queue_delay + processing_time + access_cost;

   perf->updateTime(pkt_time);
   perf->updateTime(pkt_time + queue_delay, ShmemPerf::DRAM_QUEUE);
   perf->updateTime(pkt_time + queue_delay + processing_time, ShmemPerf::DRAM_BUS);
   perf->updateTime(pkt_time + access_latency, ShmemPerf::DRAM_DEVICE);

   account(access_type, access_latency);
   return access_latency;
}

SubsecondTime
NvmPerfModel::persist(const SubsecondTime now)
{
   if (!m_enabled)
      return now;
   const std::lock_guard guard(m_lock);
   if (!m_persist_at_cells)
      return acceptWrites(now);
   return writePointer(now, drainWrites(now));
}

SubsecondTime
NvmPerfModel::acceptWrites(const SubsecondTime now)
{
   return m_write_queue ? std::max(now, m_write_queue->getLastAcceptance()) : now;
}

SubsecondTime
NvmPerfModel::drainWrites(const SubsecondTime now)
{
   return std::max(now, m_write_queue->flush());
}

SubsecondTime
NvmPerfModel::writePointer(const SubsecondTime now, const SubsecondTime start)
{
   // An address that no block has, so that the queue merges it with nothing but another pointer
   constexpr IntPtr POINTER = ~static_cast<IntPtr>(0);
   const SubsecondTime delay = m_write_queue->write(POINTER, now, m_write_cost, start);
   account(DramCntlrInterface::WRITE, delay);
   return m_write_queue->flush();
}

bool
NvmPerfModel::isTimed(const core_id_t requester) const
{
   return m_enabled && requester < static_cast<core_id_t>(Config::getSingleton()->getApplicationCores());
}

void
NvmPerfModel::account(const DramCntlrInterface::access_t access_type, const SubsecondTime latency)
{
   m_num_accesses++;
   m_total_access_latency += latency;
   (access_type == DramCntlrInterface::READ ? m_total_read_access_latency : m_total_write_access_latency) += latency;
}
