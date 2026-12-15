#pragma once

#include "nvm_perf_model.h"

#include <memory>

// Fixed latencies; reads and writes wait in separate queues, as in DramPerfModelReadWrite
class NvmPerfModelReadWrite final : public NvmPerfModel
{
public:
   NvmPerfModelReadWrite(core_id_t core_id, UInt32 cache_block_size, const String& technology, const String& name);

private:
   const std::unique_ptr<QueueModel> m_queue_model_read;
   const std::unique_ptr<QueueModel> m_queue_model_write;
   const bool m_shared_readwrite;

   SubsecondTime m_total_read_queueing_delay;
   SubsecondTime m_total_write_queueing_delay;

   SubsecondTime computeQueueDelay(SubsecondTime pkt_time, SubsecondTime processing_time, core_id_t requester,
                                   DramCntlrInterface::access_t access_type) override;
};
