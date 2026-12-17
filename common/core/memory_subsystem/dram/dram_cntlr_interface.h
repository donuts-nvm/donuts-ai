#ifndef __DRAM_CNTLR_INTERFACE_H
#define __DRAM_CNTLR_INTERFACE_H

#include <functional>
#include "fixed_types.h"
#include "subsecond_time.h"
#include "hit_where.h"
#include "shmem_msg.h"
#include "shmem_perf.h"

#include "boost/tuple/tuple.hpp"

class MemoryManagerBase;
class ShmemPerfModel;

class DramCntlrInterface
{
   protected:
      MemoryManagerBase* m_memory_manager;
      ShmemPerfModel* m_shmem_perf_model;
      UInt32 m_cache_block_size;
      ShmemPerf m_ack_perf;// of COMMIT_ACK_REP, which no one measures

      
      MemoryManagerBase* getMemoryManager() { return m_memory_manager; }
      ShmemPerfModel* getShmemPerfModel() { return m_shmem_perf_model; }

   public:
      typedef enum
      {
         READ = 0,
         WRITE,
         NUM_ACCESS_TYPES
      } access_t;

      DramCntlrInterface(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model, UInt32 cache_block_size)
         : m_memory_manager(memory_manager)
         , m_shmem_perf_model(shmem_perf_model)
         , m_cache_block_size(cache_block_size)
      {
         m_ack_perf.disable();
      }
      virtual ~DramCntlrInterface() {}

      virtual boost::tuple<SubsecondTime, HitWhere::where_t> getDataFromDram(IntPtr address, core_id_t requester, Byte* data_buf, SubsecondTime now, ShmemPerf *perf,bool is_matadata) = 0;
      virtual boost::tuple<SubsecondTime, HitWhere::where_t> putDataToDram(IntPtr address, core_id_t requester, Byte* data_buf, SubsecondTime now,bool is_matadata) = 0;
      UInt32 getCacheBlockSize() { return m_cache_block_size; }
      void handleMsgFromTagDirectory(core_id_t sender, PrL1PrL2DramDirectoryMSI::ShmemMsg* shmem_msg);

      // The messages of a log, which only a controller that keeps one receives (donuts::LogNvmCntlr)
      virtual void handleLogReq(IntPtr address, core_id_t requester, SubsecondTime now);
      virtual void handleLogCheckpointReq(IntPtr strategies, core_id_t requester, SubsecondTime now);
      // All the writes of an epoch arrived. Returns when it is persisted
      virtual SubsecondTime finishEpoch(const SubsecondTime now) { return now; }
      // When the memory has a place for every write received until now
      virtual SubsecondTime getWriteAcceptance(const SubsecondTime now) { return now; }
      // The next write calls done when its completion is known, later than the write. False if it is known at
      // once, from getWriteCompletion()
      virtual bool notifyNextWrite(std::function<void(SubsecondTime)>) { return false; }
      // When the block of the last write leaves the write queue
      virtual SubsecondTime getWriteCompletion(const SubsecondTime now) { return now; }
};

#endif // __DRAM_CNTLR_INTERFACE_H
