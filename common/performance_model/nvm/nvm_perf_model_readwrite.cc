#include "nvm_perf_model_readwrite.h"
#include "config.hpp"
#include "simulator.h"
#include "stats.h"

NvmPerfModelReadWrite::NvmPerfModelReadWrite(const core_id_t core_id, const UInt32 cache_block_size, const String& technology,
                                             const String& name) :
    NvmPerfModel(core_id, cache_block_size, technology, name),
    m_queue_model_read(createQueueModel("-read")),
    m_queue_model_write(createQueueModel("-write")),
    m_shared_readwrite(Sim()->getCfg()->getBool("perf_model/dram/readwrite/shared")),
    m_total_read_queueing_delay(SubsecondTime::Zero()),
    m_total_write_queueing_delay(SubsecondTime::Zero())
{
   registerStatsMetric(name, core_id, "total-read-queueing-delay", &m_total_read_queueing_delay);
   registerStatsMetric(name, core_id, "total-write-queueing-delay", &m_total_write_queueing_delay);
}

SubsecondTime
NvmPerfModelReadWrite::computeQueueDelay(const SubsecondTime pkt_time, const SubsecondTime processing_time,
                                         const core_id_t requester, const DramCntlrInterface::access_t access_type)
{
   if (!m_queue_model_read)
      return SubsecondTime::Zero();

   if (access_type != DramCntlrInterface::READ)
   {
      const SubsecondTime queue_delay = m_queue_model_write->computeQueueDelay(pkt_time, processing_time, requester);
      m_total_write_queueing_delay += queue_delay;
      return queue_delay;
   }

   const SubsecondTime queue_delay = m_queue_model_read->computeQueueDelay(pkt_time, processing_time, requester);
   m_total_read_queueing_delay += queue_delay;

   // Reads have priority over writes: a read only waits for other reads, and a write for both.
   // DramPerfModelReadWrite explains why this is done with two queues.
   if (m_shared_readwrite)
      m_queue_model_write->computeQueueDelay(pkt_time, processing_time, requester);

   return queue_delay;
}
