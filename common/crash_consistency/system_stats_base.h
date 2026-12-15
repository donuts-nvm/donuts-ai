#pragma once

#include "dram_cntlr_interface.h"
#include "fixed_types.h"
#include "subsecond_time.h"

#include <map>
#include <utility>

namespace stats
{

struct CoreInfo
{
   core_id_t id        = INVALID_CORE_ID;
   UInt64 instructions = 0;
   UInt64 cycles       = 0;
   UInt64 epoch_id     = 0;

   constexpr bool operator==(const CoreInfo&) const = default;
};

struct DramInfo
{
   UInt64 reads    = 0;
   UInt64 writes   = 0;
   UInt64 accesses = 0;

   constexpr bool operator==(const DramInfo&) const = default;
};

}// namespace stats

using CoreTimeMap              = std::map<core_id_t, SubsecondTime>;
using InstructionCountMap      = std::map<core_id_t, UInt64>;
using CyclesCountMap            = std::map<core_id_t, UInt64>;
using EpochIdCoreMap            = std::map<core_id_t, UInt64>;
using CoreInfoMap               = std::map<core_id_t, stats::CoreInfo>;
using MemAccessCountMap         = std::map<DramCntlrInterface::access_t, UInt64>;
using InstructionCountSummary  = std::pair<UInt64, InstructionCountMap>;
using CoreInfoSummary           = std::pair<UInt64, CoreInfoMap>;
using MemAccessCountSummary     = std::pair<UInt64, MemAccessCountMap>;
