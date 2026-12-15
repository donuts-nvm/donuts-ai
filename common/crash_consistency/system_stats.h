#pragma once

#include "core_manager.h"
#include "epoch_manager.h"
#include "log.h"
#include "shmem_perf_model.h"
#include "simulator.h"
#include "stats.h"
#include "system_stats_base.h"

#include <optional>
#include <span>

namespace stats::detail
{

inline Core* resolveCore(const std::optional<core_id_t> core_id = std::nullopt)
{
   auto* const core_manager = Sim()->getCoreManager();
   if (core_id)
   {
      LOG_ASSERT_ERROR(*core_id >= 0 && static_cast<UInt32>(*core_id) < Sim()->getConfig()->getTotalCores(),
                       "Invalid core id: %d", *core_id);
      return core_manager->getCoreFromID(*core_id);
   }

   if (auto* const current_core = core_manager->getCurrentCore())
      return current_core;
   return core_manager->getCoreFromID(0);
}

inline SubsecondTime getElapsedTime(const ShmemPerfModel::Thread_t thread,
                                    const std::optional<core_id_t> core_id = std::nullopt)
{
   return resolveCore(core_id)->getShmemPerfModel()->getElapsedTime(thread);
}

template<typename Function>
void forEachCore(const std::span<const core_id_t> core_ids, Function&& function)
{
   if (core_ids.empty())
   {
      const UInt32 total_cores = Sim()->getConfig()->getTotalCores();
      for (UInt32 i = 0; i < total_cores; ++i)
         function(static_cast<core_id_t>(i));
      return;
   }

   for (const core_id_t core_id: core_ids)
   {
      resolveCore(core_id);
      function(core_id);
   }
}

inline const char* dramAccessTypeToString(const DramCntlrInterface::access_t access_type)
{
   switch (access_type)
   {
      case DramCntlrInterface::READ: return "reads";
      case DramCntlrInterface::WRITE: return "writes";
      default: LOG_PRINT_ERROR("Unsupported DRAM access type: %d", static_cast<int>(access_type));
   }
}

}// namespace stats::detail

namespace stats
{

inline SubsecondTime getGlobalTime()
{
   return Sim()->getClockSkewMinimizationServer()->getGlobalTime();
}

inline SubsecondTime getSimTime(const std::optional<core_id_t> core_id = std::nullopt)
{
   return detail::getElapsedTime(ShmemPerfModel::_SIM_THREAD, core_id);
}

inline CoreTimeMap getSimTimePerCore(const std::span<const core_id_t> core_ids = {})
{
   CoreTimeMap result;
   detail::forEachCore(core_ids, [&result](const core_id_t core_id) {
      result.emplace(core_id, getSimTime(core_id));
   });
   return result;
}

inline SubsecondTime getUserTime(const std::optional<core_id_t> core_id = std::nullopt)
{
   return detail::getElapsedTime(ShmemPerfModel::_USER_THREAD, core_id);
}

inline CoreTimeMap getUserTimePerCore(const std::span<const core_id_t> core_ids = {})
{
   CoreTimeMap result;
   detail::forEachCore(core_ids, [&result](const core_id_t core_id) {
      result.emplace(core_id, getUserTime(core_id));
   });
   return result;
}

inline UInt64 getTotalInstructions(const std::span<const core_id_t> core_ids = {})
{
   return Sim()->getCoreManager()->getInstructionCount(core_ids);
}

inline InstructionCountMap getInstructionsPerCore(const std::span<const core_id_t> core_ids = {})
{
   InstructionCountMap result;
   detail::forEachCore(core_ids, [&result](const core_id_t core_id) {
      result.emplace(core_id, getTotalInstructions(std::span(&core_id, 1)));
   });
   return result;
}

inline InstructionCountSummary getInstructionsSummary(const std::span<const core_id_t> core_ids = {})
{
   auto counts = getInstructionsPerCore(core_ids);
   UInt64 total = 0;
   for (const auto& [core_id, count]: counts)
      total += count;
   return { total, std::move(counts) };
}

inline UInt64 getCycles(const std::optional<core_id_t> core_id = std::nullopt)
{
   return SubsecondTime::divideRounded(
         getGlobalTime(), detail::resolveCore(core_id)->getDvfsDomain()->getPeriod());
}

inline CyclesCountMap getCyclesPerCore(const std::span<const core_id_t> core_ids = {})
{
   CyclesCountMap result;
   detail::forEachCore(core_ids, [&result](const core_id_t core_id) {
      result.emplace(core_id, getCycles(core_id));
   });
   return result;
}

inline UInt64 getEpochId(const std::optional<core_id_t> core_id = std::nullopt)
{
   const core_id_t id = detail::resolveCore(core_id)->getId();
   if (auto* const epoch_manager = Sim()->getEpochManager())
      return epoch_manager->getEpochCntlr(id).getCurrentEID();
   return 0;
}

inline EpochIdCoreMap getEpochIdPerCore(const std::span<const core_id_t> core_ids = {})
{
   EpochIdCoreMap result;
   detail::forEachCore(core_ids, [&result](const core_id_t core_id) {
      result.emplace(core_id, getEpochId(core_id));
   });
   return result;
}

inline CoreInfo getCoreInfo(const std::optional<core_id_t> core_id = std::nullopt)
{
   auto* const core = detail::resolveCore(core_id);
   return {
      .id           = core->getId(),
      .instructions = core->getInstructionCount(),
      .cycles       = getCycles(core->getId()),
      .epoch_id     = getEpochId(core->getId())
   };
}

inline CoreInfoMap getCoreInfoPerCore(const std::span<const core_id_t> core_ids = {})
{
   CoreInfoMap result;
   detail::forEachCore(core_ids, [&result](const core_id_t core_id) {
      result.emplace(core_id, getCoreInfo(core_id));
   });
   return result;
}

inline CoreInfoSummary getCoreInfoSummary(const std::span<const core_id_t> core_ids = {})
{
   auto core_infos = getCoreInfoPerCore(core_ids);
   UInt64 total_instructions = 0;
   for (const auto& [core_id, info]: core_infos)
      total_instructions += info.instructions;
   return { total_instructions, std::move(core_infos) };
}

inline UInt64 getDramAccesses(const DramCntlrInterface::access_t access_type)
{
   const char* const metric_name = detail::dramAccessTypeToString(access_type);
   UInt64 result = 0;
   const UInt32 total_cores = Sim()->getConfig()->getTotalCores();
   for (UInt32 i = 0; i < total_cores; ++i)
   {
      auto* const metric = Sim()->getStatsManager()->getMetricObject("dram", i, metric_name);
      if (metric)
         result += metric->recordMetric();
   }
   return result;
}

inline MemAccessCountMap getDramAccesses()
{
   return {
      { DramCntlrInterface::READ, getDramAccesses(DramCntlrInterface::READ) },
      { DramCntlrInterface::WRITE, getDramAccesses(DramCntlrInterface::WRITE) }
   };
}

inline MemAccessCountSummary getDramAccessSummary()
{
   auto accesses = getDramAccesses();
   UInt64 total = 0;
   for (const auto& [type, count]: accesses)
      total += count;
   return { total, std::move(accesses) };
}

inline DramInfo getDramInfo()
{
   const auto [total, accesses] = getDramAccessSummary();
   return {
      .reads    = accesses.at(DramCntlrInterface::READ),
      .writes   = accesses.at(DramCntlrInterface::WRITE),
      .accesses = total
   };
}

}// namespace stats
