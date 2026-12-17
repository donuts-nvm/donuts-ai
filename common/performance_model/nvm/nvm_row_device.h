#pragma once

#include "dram_address_mapping.h"
#include "dram_perf_model_detailed.h"
#include "wave_planner.h"

#include <memory>
#include <vector>

// The banks and rows of an NVM: the detailed DDR model, in which closing a modified row writes it to
// the cells. Reads and writes to the row buffers cost as in DDR (perf_model/dram/ddr); the write of the
// cells takes perf_model/nvm/banks/cell_write_latency, and two of them in a rank start at least
// cell_write_interval apart. Rows stay open until another one is needed (bank_keep_open is not used).
//
// Not modelled: the minimum interval between activations, and the time to write back part of a row.
class NvmRowDevice final : public DramPerfModelDetailed
{
public:
   NvmRowDevice(core_id_t core_id, UInt32 cache_block_size, AddressHomeLookup* address_home_lookup, const String& name);
   ~NvmRowDevice() override;

   [[nodiscard]] donuts::RowAddress locate(IntPtr address) const;
   [[nodiscard]] UInt32 getNumBanks() const { return static_cast<UInt32>(m_dirty.size()); }

   // Writes all the modified rows to the cells. Returns when they and the rows written before are there
   SubsecondTime closeRows(SubsecondTime now);
   // Writes to the cells something that is not in a row buffer: the pointer to the last persisted epoch
   SubsecondTime writePointer(SubsecondTime now);

private:
   const std::unique_ptr<DramAddressMapping> m_mapping;
   const UInt32 m_num_ranks;// per channel
   const UInt32 m_num_banks;// per rank
   const SubsecondTime m_cell_write_latency;
   const SubsecondTime m_cell_write_interval;
   std::vector<std::unique_ptr<QueueModel>> m_cell_writes_of_rank;// empty without an interval
   std::vector<bool> m_dirty;                                     // by bank: of its open row
   std::vector<SubsecondTime> m_last_use;
   SubsecondTime m_cells_done = SubsecondTime::Zero();// the end of the latest write to the cells
   UInt64 m_cell_writes = 0;// rows

   SubsecondTime closeRow(UInt64 bank, SubsecondTime now) override;
   void accessColumn(UInt64 bank, DramCntlrInterface::access_t access_type, SubsecondTime now) override;
   [[nodiscard]] SubsecondTime writeCells(UInt64 bank, SubsecondTime now);
};
