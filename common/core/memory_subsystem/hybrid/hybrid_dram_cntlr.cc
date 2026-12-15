#include "hybrid_dram_cntlr.h"
#include "config.hpp"
#include "core.h"
#include "log.h"
#include "memory_manager_base.h"
#include "nvm_perf_model.h"
#include "simulator.h"

namespace PrL1PrL2DramDirectoryMSI
{

namespace
{
String
loadType()
{
   return Sim()->getCfg()->getString("perf_model/dram/type");
}

NvmPerfModel*
createNvmPerfModel(const core_id_t core_id, const UInt32 cache_block_size)
{
   const auto technology = NvmPerfModel::loadTechnology();
   LOG_ASSERT_ERROR(technology.has_value(), "perf_model/hybrid needs an NVM in perf_model/dram/technology, not 'dram'");
   return NvmPerfModel::create(core_id, cache_block_size, *technology, loadType(), "nvm");
}
}

HybridDramCntlr::HybridDramCntlr(MemoryManagerBase* memory_manager, ShmemPerfModel* shmem_perf_model,
                                 const UInt32 cache_block_size, AddressHomeLookup* address_home_lookup) :
    DramCntlr(memory_manager, shmem_perf_model, cache_block_size, address_home_lookup,
              DramPerfModel::createDramPerfModel(memory_manager->getCore()->getId(), cache_block_size, address_home_lookup, loadType()),
              "dram"),
    m_nvm_range(HybridMemory::loadNvmRange()),
    m_nvm_cntlr(memory_manager, shmem_perf_model, cache_block_size, address_home_lookup,
                createNvmPerfModel(memory_manager->getCore()->getId(), cache_block_size), "nvm")
{}

boost::tuple<SubsecondTime, HitWhere::where_t>
HybridDramCntlr::getDataFromDram(const IntPtr address, const core_id_t requester, Byte* data_buf, const SubsecondTime now,
                                 ShmemPerf* perf, const bool is_metadata)
{
   return isNvm(address) ? m_nvm_cntlr.getDataFromDram(address, requester, data_buf, now, perf, is_metadata)
                         : DramCntlr::getDataFromDram(address, requester, data_buf, now, perf, is_metadata);
}

boost::tuple<SubsecondTime, HitWhere::where_t>
HybridDramCntlr::putDataToDram(const IntPtr address, const core_id_t requester, Byte* data_buf, const SubsecondTime now,
                               const bool is_metadata)
{
   return isNvm(address) ? m_nvm_cntlr.putDataToDram(address, requester, data_buf, now, is_metadata)
                         : DramCntlr::putDataToDram(address, requester, data_buf, now, is_metadata);
}

void
HybridDramCntlr::enablePerfModel()
{
   DramCntlr::enablePerfModel();
   m_nvm_cntlr.enablePerfModel();
}

void
HybridDramCntlr::disablePerfModel()
{
   DramCntlr::disablePerfModel();
   m_nvm_cntlr.disablePerfModel();
}

bool
HybridDramCntlr::isNvm(const IntPtr address) const
{
   LOG_ASSERT_ERROR(address < m_nvm_range.end, "Physical address 0x%" PRIxPTR " is beyond the DRAM and the NVM", address);
   return address >= m_nvm_range.begin;
}

}
