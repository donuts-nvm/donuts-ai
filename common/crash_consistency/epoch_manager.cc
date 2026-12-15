#include "epoch_manager.h"
#include "config.h"
#include "config.hpp"
#include "hooks_manager.h"
#include "log.h"
#include "simulator.h"

#include <algorithm>
#include <numeric>
#include <ranges>

namespace
{

// The value for one domain (or core) of a key that may be an array
UInt64 loadValue(const String& key, const UInt64 index, const UInt64 max)
{
   const SInt64 value = Sim()->getCfg()->getIntArray(key, index);
   LOG_ASSERT_ERROR(value >= 0 && static_cast<UInt64>(value) <= max,
                    "Invalid %s[%" PRIu64 "]: %" PRId64 " (expected: 0 to %" PRIu64 ")", key.c_str(), index, value, max);
   return static_cast<UInt64>(value);
}

UInt32 loadDomainSize(const UInt32 domain_id, const core_id_t first_core, const UInt32 total_cores)
{
   const auto level = loadValue("epoch/similar_to_level", UINT64_MAX, Sim()->getCfg()->getInt("perf_model/cache/levels"));
   if (level == 0)
   {
      const auto shared_cores = loadValue("epoch/shared_cores", domain_id, total_cores);
      return shared_cores == 0 ? total_cores : shared_cores;
   }

   LOG_ASSERT_ERROR(loadValue("epoch/shared_cores", domain_id, total_cores) == 0,
                    "Set either epoch/shared_cores or epoch/similar_to_level");
   const String cache = level == 1 ? "l1_dcache" : "l" + itostr(level) + "_cache";
   return loadValue("perf_model/" + cache + "/shared_cores", first_core, total_cores)
        * Sim()->getCfg()->getInt("perf_model/core/logical_cpus");
}

}// namespace

EpochManager::EpochManager()
{
   const UInt32 total_cores = Sim()->getConfig()->getTotalCores();

   while (m_cntlr_by_core.size() < total_cores)
   {
      const UInt32 domain_id     = m_cntlrs.size();
      const core_id_t first_core = m_cntlr_by_core.size();
      const UInt32 num_cores     = loadDomainSize(domain_id, first_core, total_cores);
      LOG_ASSERT_ERROR(num_cores > 0 && num_cores <= total_cores - first_core,
                       "Invalid epoch domains: domain %u has %u cores, but only %u of the %u cores are left",
                       domain_id, num_cores, total_cores - first_core, total_cores);

      std::vector<core_id_t> core_ids(num_cores);
      std::iota(core_ids.begin(), core_ids.end(), first_core);
      const auto max_time         = loadValue("epoch/max_interval_time", domain_id, SubsecondTime::MaxTime().getNS() / 2);
      const auto max_instructions = loadValue("epoch/max_interval_instructions", domain_id, INT64_MAX);
      m_cntlrs.push_back(std::make_unique<EpochCntlr>(domain_id, std::move(core_ids), SubsecondTime::NS(max_time), max_instructions));
      m_cntlr_by_core.resize(m_cntlr_by_core.size() + num_cores, m_cntlrs.back().get());
   }

   // The watchdogs need the cores, which are built after the epoch manager
   Sim()->getHooksManager()->registerHook<&EpochManager::start>(HookType::HOOK_SIM_START, this);
}

EpochManager::~EpochManager()
{
   Sim()->getHooksManager()->unregisterHook<&EpochManager::start>(HookType::HOOK_SIM_START, this);
}

std::unique_ptr<EpochManager> EpochManager::create()
{
   if (Sim()->getMechanismType() == crash_consistency::MechanismType::NONE)
      return nullptr;
   return std::make_unique<EpochManager>();
}

void EpochManager::start(UInt64)
{
   for (const auto& cntlr: m_cntlrs)
      cntlr->start();
}

UInt64 EpochManager::getRecoverableEID() const
{
   return std::ranges::min(m_cntlrs | std::views::transform([](const auto& cntlr) { return cntlr->getPersistedEID(); }));
}

void EpochManager::commit(const CommitRequest& request)
{
   for (const auto& cntlr: m_cntlrs)
      cntlr->commit(request);
}
