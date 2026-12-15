#pragma once

#include "nvm_perf_model.h"

#include <memory>

// Fixed latencies; reads and writes wait in the same queue for the bus
class NvmPerfModelConstant : public NvmPerfModel
{
public:
   NvmPerfModelConstant(core_id_t core_id, UInt32 cache_block_size, const String& technology, const String& name);

private:
   const std::unique_ptr<QueueModel> m_queue_model;
   SubsecondTime m_total_queueing_delay;

   SubsecondTime computeQueueDelay(SubsecondTime pkt_time, SubsecondTime processing_time, core_id_t requester,
                                   DramCntlrInterface::access_t access_type) final;
};
