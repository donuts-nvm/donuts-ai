#include "nvm_row_device.h"
#include "config.hpp"
#include "dram_address_mapping_factory.h"
#include "log.h"
#include "queue_model.h"
#include "simulator.h"
#include "stats.h"

#include <algorithm>

namespace
{
SubsecondTime
loadNanoseconds(const String& key)
{
   const double ns = Sim()->getCfg()->getFloat(key);
   LOG_ASSERT_ERROR(ns >= 0, "Invalid %s: %g (expected: nanoseconds, zero or more)", key.c_str(), ns);
   return SubsecondTime::FS() * static_cast<uint64_t>(TimeConverter<float>::NStoFS(ns));
}

UInt32
loadDdrCount(const String& name)
{
   return static_cast<UInt32>(Sim()->getCfg()->getInt("perf_model/dram/ddr/" + name));
}
}

NvmRowDevice::NvmRowDevice(const core_id_t core_id, const UInt32 cache_block_size, AddressHomeLookup* address_home_lookup,
                           const String& name) :
    DramPerfModelDetailed(core_id, cache_block_size, address_home_lookup, "-device"),
    m_mapping(DramAddressMappingFactory::create(address_home_lookup)),
    m_num_ranks(loadDdrCount("num_ranks")),
    m_num_banks(loadDdrCount("num_banks")),
    m_cell_write_latency(loadNanoseconds("perf_model/nvm/banks/cell_write_latency")),
    m_cell_write_interval(loadNanoseconds("perf_model/nvm/banks/cell_write_interval"))
{
   LOG_ASSERT_ERROR(Sim()->getCfg()->getBool("perf_model/dram/ddr/open_row_policy"),
                    "perf_model/nvm/banks needs perf_model/dram/ddr/open_row_policy = true");
   LOG_ASSERT_ERROR(Sim()->getCfg()->getFloat("perf_model/dram/ddr/bank_keep_open") >= 1e9,
                    "perf_model/nvm/banks needs perf_model/dram/ddr/bank_keep_open >= 1e9 (ns): a row closed by "
                    "timeout would not be written to the cells");

   const UInt32 num_ranks = loadDdrCount("num_channels") * m_num_ranks;
   m_dirty.assign(num_ranks * m_num_banks, false);
   m_last_use.assign(m_dirty.size(), SubsecondTime::Zero());
   for (UInt32 rank = 0; m_cell_write_interval > SubsecondTime::Zero() && rank < num_ranks; ++rank)
      m_cell_writes_of_rank.emplace_back(
         QueueModel::create(name + "-cell-writes-" + itostr(rank), core_id, "history_list", m_cell_write_interval));

   m_rows_until_closed = true;// a modified row has to be written to the cells before it is replaced
   registerStatsMetric(name, core_id, "cell-writes", &m_cell_writes);
}

NvmRowDevice::~NvmRowDevice() = default;

donuts::RowAddress
NvmRowDevice::locate(const IntPtr address) const
{
   const DramAddress at = m_mapping->parse(address);
   const UInt64 bank    = (at.channel * m_num_ranks + at.rank) * m_num_banks + at.bank;
   return { .bank = static_cast<UInt32>(bank), .row = at.page };
}

SubsecondTime
NvmRowDevice::writeCells(const UInt64 bank, const SubsecondTime now)
{
   SubsecondTime start = now;
   if (!m_cell_writes_of_rank.empty())
      start += m_cell_writes_of_rank[bank / m_num_banks]->computeQueueDelay(now, m_cell_write_interval, 0);
   m_dirty[bank] = false;
   ++m_cell_writes;
   m_cells_done = std::max(m_cells_done, start + m_cell_write_latency);
   return start + m_cell_write_latency;
}

SubsecondTime
NvmRowDevice::writePointer(const SubsecondTime now)
{
   return writeCells(0, now);
}

SubsecondTime
NvmRowDevice::closeRow(const UInt64 bank, const SubsecondTime now)
{
   return m_dirty[bank] ? writeCells(bank, now) : DramPerfModelDetailed::closeRow(bank, now);
}

void
NvmRowDevice::accessColumn(const UInt64 bank, const DramCntlrInterface::access_t access_type, const SubsecondTime now)
{
   if (access_type == DramCntlrInterface::WRITE)
      m_dirty[bank] = true;
   m_last_use[bank] = std::max(m_last_use[bank], now);
}

SubsecondTime
NvmRowDevice::closeRows(const SubsecondTime now)
{
   SubsecondTime done = now;
   for (UInt64 bank = 0; bank < m_dirty.size(); ++bank)
   {
      if (!m_dirty[bank])
         continue;
      const SubsecondTime start   = std::max(now, m_last_use[bank]);
      const SubsecondTime written = writeCells(bank, start);
      holdBank(bank, start, written);
      done = std::max(done, written);
   }
   return std::max(done, m_cells_done);
}
