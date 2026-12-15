#pragma once

#include "dram_cntlr.h"
#include "hybrid_memory.h"

namespace PrL1PrL2DramDirectoryMSI
{

// Memory controller of a main memory with DRAM and NVM side by side: this class is the controller
// of the DRAM and holds that of the NVM. Each has its own bus, queues and statistics ("dram" and
// "nvm"), and the physical address says which one serves a request.
class HybridDramCntlr final : public DramCntlr
{
public:
   HybridDramCntlr(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model, UInt32 cache_block_size,
                   AddressHomeLookup* address_home_lookup);

   boost::tuple<SubsecondTime, HitWhere::where_t> getDataFromDram(IntPtr address, core_id_t requester, Byte* data_buf,
                                                                  SubsecondTime now, ShmemPerf* perf, bool is_metadata) override;
   boost::tuple<SubsecondTime, HitWhere::where_t> putDataToDram(IntPtr address, core_id_t requester, Byte* data_buf,
                                                                SubsecondTime now, bool is_metadata) override;

   void enablePerfModel() override;
   void disablePerfModel() override;

private:
   const HybridMemory::Range m_nvm_range;
   DramCntlr m_nvm_cntlr;

   [[nodiscard]] bool isNvm(IntPtr address) const;
};

}
