#pragma once

#include "distribution.h"
#include "nvm_perf_model_constant.h"

// As the constant model, but the latencies follow a normal distribution around the configured ones.
// perf_model/dram/normal/standard_deviation applies to both reads and writes.
class NvmPerfModelNormal final : public NvmPerfModelConstant
{
public:
   NvmPerfModelNormal(core_id_t core_id, UInt32 cache_block_size, const String& technology, const String& name);

private:
   NormalFloatDistribution m_deviation;// in fs, around zero

   SubsecondTime computeAccessCost(DramCntlrInterface::access_t access_type) override;
};
