#include "dram_cntlr.h"
#include "memory_manager.h"
#include "core.h"
#include "log.h"
#include "subsecond_time.h"
#include "stats.h"
#include "fault_injection.h"
#include "nvm_perf_model.h"
#include "shmem_perf.h"

#if 0
   extern Lock iolock;
#  include "core_manager.h"
#  include "simulator.h"
#  define MYLOG(...) { ScopedLock l(iolock); fflush(stdout); printf("[%s] %d%cdr %-25s@%3u: ", itostr(getShmemPerfModel()->getElapsedTime()).c_str(), getMemoryManager()->getCore()->getId(), Sim()->getCoreManager()->amiUserThread() ? '^' : '_', __FUNCTION__, __LINE__); printf(__VA_ARGS__); printf("\n"); fflush(stdout); }
#else
#  define MYLOG(...) {}
#endif

class TimeDistribution;

namespace PrL1PrL2DramDirectoryMSI
{

DramCntlr::DramCntlr(MemoryManagerBase* memory_manager,
      ShmemPerfModel* shmem_perf_model,
      UInt32 cache_block_size,AddressHomeLookup* _address_home_lookup)
   : DramCntlr(memory_manager, shmem_perf_model, cache_block_size, _address_home_lookup,
               DramPerfModel::createDramPerfModel(memory_manager->getCore()->getId(), cache_block_size, _address_home_lookup),
               "dram")
{
}

DramCntlr::DramCntlr(MemoryManagerBase* memory_manager,
      ShmemPerfModel* shmem_perf_model,
      UInt32 cache_block_size, AddressHomeLookup* _address_home_lookup,
      DramPerfModel* dram_perf_model, const String& name)
   : DramCntlrInterface(memory_manager, shmem_perf_model, cache_block_size)
   , address_home_lookup(_address_home_lookup)
   , m_dram_perf_model(dram_perf_model)
   , m_reads(0)
   , m_writes(0)

{
   m_fault_injector = Sim()->getFaultinjectionManager()
      ? Sim()->getFaultinjectionManager()->getFaultInjector(memory_manager->getCore()->getId(), MemComponent::DRAM)
      : NULL;

   m_dram_access_count = new AccessCountMap[DramCntlrInterface::NUM_ACCESS_TYPES];
   registerStatsMetric(name, memory_manager->getCore()->getId(), "reads", &m_reads);
   registerStatsMetric(name, memory_manager->getCore()->getId(), "writes", &m_writes);

   // Only the whole main memory: the tiers of a hybrid memory have their own controllers
   if (name == "dram" && !NvmPerfModel::loadTechnology())
      if (const auto queue = NvmPerfModel::loadWriteQueue())
      {
         LOG_ASSERT_ERROR(Sim()->getCfg()->getString("perf_model/dram/write_queue/scheduler") == "fifo",
                          "perf_model/dram/write_queue/scheduler = frfcfs needs an NVM");
         m_write_queue.emplace(*queue);
      }
   if (m_write_queue)
   {
      auto& statistics        = m_write_queue->getStatistics();
      const core_id_t core_id = memory_manager->getCore()->getId();
      registerStatsMetric("dram-write-queue", core_id, "writes", &statistics.writes);
      registerStatsMetric("dram-write-queue", core_id, "merged", &statistics.merged);
      registerStatsMetric("dram-write-queue", core_id, "full", &statistics.full);
      registerStatsMetric("dram-write-queue", core_id, "total-write-delay", &statistics.total_write_delay);
      registerStatsMetric("dram-write-queue", core_id, "total-read-delay", &statistics.total_read_delay);
   }
}

DramCntlr::~DramCntlr()
{
   printDramAccessCount();
   delete [] m_dram_access_count;

   delete m_dram_perf_model;
}

SubsecondTime
DramCntlr::getWriteCompletion(const SubsecondTime now)
{
   auto* const nvm   = dynamic_cast<NvmPerfModel*>(m_dram_perf_model);
   auto* const queue = nvm ? nvm->getWriteQueue() : nullptr;
   return queue ? std::max(now, queue->getLastCompletion()) : now;
}

bool
DramCntlr::notifyNextWrite(std::function<void(SubsecondTime)> done)
{
   auto* const nvm = dynamic_cast<NvmPerfModel*>(m_dram_perf_model);
   return nvm && nvm->notifyNextWrite(std::move(done));
}

SubsecondTime
DramCntlr::getWriteAcceptance(const SubsecondTime now)
{
   auto* const nvm = dynamic_cast<NvmPerfModel*>(m_dram_perf_model);
   if (nvm)
      return nvm->acceptWrites(now);
   return m_write_queue ? std::max(now, m_write_queue->getLastAcceptance()) : now;
}

SubsecondTime
DramCntlr::finishEpoch(const SubsecondTime now)
{
   auto* const nvm = dynamic_cast<NvmPerfModel*>(m_dram_perf_model);
   return nvm ? nvm->persist(now) : now;
}

boost::tuple<SubsecondTime, HitWhere::where_t>
DramCntlr::getDataFromDram(IntPtr address, core_id_t requester, Byte* data_buf, SubsecondTime now, ShmemPerf *perf,bool is_metadata)
{
   if (Sim()->getFaultinjectionManager())
   {
      if (m_data_map.count(address) == 0)
      {
         m_data_map[address] = new Byte[getCacheBlockSize()];
         memset((void*) m_data_map[address], 0x00, getCacheBlockSize());
      }

      // NOTE: assumes error occurs in memory. If we want to model bus errors, insert the error into data_buf instead
      if (m_fault_injector)
         m_fault_injector->preRead(address, address, getCacheBlockSize(), (Byte*)m_data_map[address], now);

      memcpy((void*) data_buf, (void*) m_data_map[address], getCacheBlockSize());
   }
   SubsecondTime dram_access_latency = runDramPerfModel(requester, now, address, READ, perf,is_metadata);

   ++m_reads;
   #ifdef ENABLE_DRAM_ACCESS_COUNT
   addToDramAccessCount(address, READ);
   #endif
   MYLOG("R @ %08lx latency %s", address, itostr(dram_access_latency).c_str());

   return boost::tuple<SubsecondTime, HitWhere::where_t>(dram_access_latency, HitWhere::DRAM);
}

boost::tuple<SubsecondTime, HitWhere::where_t>
DramCntlr::putDataToDram(IntPtr address, core_id_t requester, Byte* data_buf, SubsecondTime now,bool is_metadata)
{
   if (Sim()->getFaultinjectionManager())
   {
      if (m_data_map[address] == NULL)
      {
         LOG_PRINT_ERROR("Data Buffer does not exist");
      }
      memcpy((void*) m_data_map[address], (void*) data_buf, getCacheBlockSize());

      // NOTE: assumes error occurs in memory. If we want to model bus errors, insert the error into data_buf instead
      if (m_fault_injector)
         m_fault_injector->postWrite(address, address, getCacheBlockSize(), (Byte*)m_data_map[address], now);
   }
   SubsecondTime dram_access_latency = runDramPerfModel(requester, now, address, WRITE, &m_dummy_shmem_perf,is_metadata);

   ++m_writes;
   #ifdef ENABLE_DRAM_ACCESS_COUNT
   addToDramAccessCount(address, WRITE);
   #endif
   MYLOG("W @ %08lx", address);

   return boost::tuple<SubsecondTime, HitWhere::where_t>(dram_access_latency, HitWhere::DRAM);
}

SubsecondTime
DramCntlr::runDramPerfModel(core_id_t requester, SubsecondTime time, IntPtr address, DramCntlrInterface::access_t access_type, ShmemPerf *perf, bool is_metadata)
{
   UInt64 pkt_size = getCacheBlockSize();
   
   SubsecondTime dram_access_latency = m_dram_perf_model->getAccessLatency(time, pkt_size, requester, address, access_type, perf,is_metadata);
   // As in NvmPerfModel: a write is done for its sender when the queue takes it, and the queue may hold reads
   if (m_write_queue && access_type == WRITE)
      return m_write_queue->write(address, time, dram_access_latency);
   if (m_write_queue)
      return dram_access_latency + m_write_queue->read(time);
   return dram_access_latency;
}

void
DramCntlr::addToDramAccessCount(IntPtr address, DramCntlrInterface::access_t access_type)
{
   m_dram_access_count[access_type][address] = m_dram_access_count[access_type][address] + 1;
}

void
DramCntlr::printDramAccessCount()
{
   for (UInt32 k = 0; k < DramCntlrInterface::NUM_ACCESS_TYPES; k++)
   {
      for (AccessCountMap::iterator i = m_dram_access_count[k].begin(); i != m_dram_access_count[k].end(); i++)
      {
         if ((*i).second > 100)
         {
            LOG_PRINT("Dram Cntlr(%i), Address(0x%x), Access Count(%llu), Access Type(%s)",
                  m_memory_manager->getCore()->getId(), (*i).first, (*i).second,
                  (k == READ)? "READ" : "WRITE");
         }
      }
   }
}

}
