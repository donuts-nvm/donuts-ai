#include "nvm_perf_model_constant.h"
#include "stats.h"

NvmPerfModelConstant::NvmPerfModelConstant(const core_id_t core_id, const UInt32 cache_block_size, const String& technology,
                                           const String& name) :
    NvmPerfModel(core_id, cache_block_size, technology, name),
    m_queue_model(createQueueModel("")),
    m_total_queueing_delay(SubsecondTime::Zero())
{
   registerStatsMetric(name, core_id, "total-queueing-delay", &m_total_queueing_delay);
}

SubsecondTime
NvmPerfModelConstant::computeQueueDelay(const SubsecondTime pkt_time, const SubsecondTime processing_time,
                                        const core_id_t requester, DramCntlrInterface::access_t /*access_type*/)
{
   if (!m_queue_model)
      return SubsecondTime::Zero();

   const SubsecondTime queue_delay = m_queue_model->computeQueueDelay(pkt_time, processing_time, requester);
   m_total_queueing_delay += queue_delay;
   return queue_delay;
}
