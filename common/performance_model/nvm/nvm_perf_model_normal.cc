#include "nvm_perf_model_normal.h"
#include "config.hpp"
#include "log.h"
#include "simulator.h"

#include <algorithm>

namespace
{
double
loadStandardDeviation()
{
   constexpr auto key = "perf_model/dram/normal/standard_deviation";
   const double ns    = Sim()->getCfg()->getFloat(key);
   LOG_ASSERT_ERROR(ns >= 0, "Invalid %s: %g (expected: nanoseconds, zero or more)", key, ns);
   return TimeConverter<double>::NStoFS(ns);
}
}

NvmPerfModelNormal::NvmPerfModelNormal(const core_id_t core_id, const UInt32 cache_block_size, const String& technology,
                                       const String& name) :
    NvmPerfModelConstant(core_id, cache_block_size, technology, name),
    m_deviation(0, loadStandardDeviation())
{}

SubsecondTime
NvmPerfModelNormal::computeAccessCost(const DramCntlrInterface::access_t access_type)
{
   // The normal distribution has no lower bound, but a latency has
   const double cost = static_cast<double>(getMeanAccessCost(access_type).getFS()) + m_deviation.next();
   return SubsecondTime::FS(static_cast<uint64_t>(std::max(cost, 0.0)));
}
