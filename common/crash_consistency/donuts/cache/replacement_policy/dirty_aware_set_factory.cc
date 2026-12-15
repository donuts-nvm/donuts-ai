#include "dirty_aware_set_factory.h"
#include "config.hpp"
#include "dirty_aware_chirp.h"
#include "dirty_aware_lru.h"
#include "dirty_aware_mplru.h"
#include "dirty_aware_mru.h"
#include "dirty_aware_nmru.h"
#include "dirty_aware_nru.h"
#include "dirty_aware_plru.h"
#include "dirty_aware_random.h"
#include "dirty_aware_round_robin.h"
#include "log.h"
#include "simulator.h"

#include <cmath>

namespace donuts
{

namespace
{
String
loadPolicy(const String& cfgname, const core_id_t core_id)
{
   return Sim()->getCfg()->getStringArray(cfgname + "/replacement_policy", core_id);
}
}

// 75% of 4 ways is 3, and 30% is 2
UInt32
DirtyAwareSetFactory::loadThreshold(const String& key, const core_id_t core_id, const UInt32 num_blocks, const double default_fraction)
{
   const double fraction = Sim()->getCfg()->hasKey(key) ? Sim()->getCfg()->getFloatArray(key, core_id) : default_fraction;
   LOG_ASSERT_ERROR(fraction > 0 && fraction <= 1, "Invalid %s: %g (expected: more than 0, up to 1)", key.c_str(), fraction);

   constexpr double rounding_error = 1e-9;
   return static_cast<UInt32>(std::max(1.0, std::ceil(fraction * num_blocks - rounding_error)));
}

DirtyAwareSetFactory::DirtyAwareSetFactory(const String& name, const String& cfgname, const core_id_t core_id,
                                           const CacheBase::cache_t cache_type, const UInt32 associativity,
                                           const UInt32 block_size) :
    m_policy(CacheSet::parsePolicyType(loadPolicy(cfgname, core_id))),
    m_cache_type(cache_type),
    m_associativity(associativity),
    m_block_size(block_size),
    m_threshold(loadThreshold(cfgname + "/cache_set_threshold", core_id, associativity, 1.0)),
    m_set_info(CacheSet::createCacheSetInfo(name, cfgname, core_id, loadPolicy(cfgname, core_id), associativity)),
    m_num_attempts(CacheSet::getNumQBSAttempts(m_policy, cfgname, core_id))
{
   if (m_policy == CacheBase::SRRIP || m_policy == CacheBase::SRRIP_QBS)
   {
      m_srrip = { .num_bits     = static_cast<UInt8>(Sim()->getCfg()->getIntArray(cfgname + "/srrip/bits", core_id)),
                  .num_attempts = m_num_attempts,
                  .tlb_enabled  = Sim()->getCfg()->getBoolArray(cfgname + "/srrip/tlb_enabled", core_id) };
   }
}

std::unique_ptr<DirtyAwareCacheSet>
DirtyAwareSetFactory::create(const UInt32 index) const
{
   const DirtyAwareCacheSet::Parameters parameters{ .cache_type     = m_cache_type,
                                                    .index          = index,
                                                    .associativity  = m_associativity,
                                                    .block_size     = m_block_size,
                                                    .threshold      = m_threshold };
   switch (m_policy)
   {
      case CacheBase::LRU:
      case CacheBase::LRU_QBS: return std::make_unique<DirtyAwareLRU>(parameters, getSetInfo<CacheSetInfoLRU>(), m_num_attempts);
      case CacheBase::MRU: return std::make_unique<DirtyAwareMRU>(parameters);
      case CacheBase::NMRU: return std::make_unique<DirtyAwareNMRU>(parameters);
      case CacheBase::NRU: return std::make_unique<DirtyAwareNRU>(parameters);
      case CacheBase::PLRU: return std::make_unique<DirtyAwarePLRU>(parameters);
      case CacheBase::SRRIP:
      case CacheBase::SRRIP_QBS: return std::make_unique<DirtyAwareSRRIP>(parameters, getSetInfo<CacheSetInfoLRU>(), m_srrip);
      case CacheBase::RANDOM: return std::make_unique<DirtyAwareRandom>(parameters);
      case CacheBase::ROUND_ROBIN: return std::make_unique<DirtyAwareRoundRobin>(parameters);
      case CacheBase::MPLRU: return std::make_unique<DirtyAwareMPLRU>(parameters, getSetInfo<CacheSetInfoMPLRU>());
      case CacheBase::CHIRP: return std::make_unique<DirtyAwareCHiRP>(parameters, getSetInfo<CacheSetInfoCHiRP>());
      case CacheBase::NUM_REPLACEMENT_POLICIES: break;
   }
   LOG_PRINT_ERROR("Unrecognized cache replacement policy: %d", m_policy);
}

template <typename Info>
Info&
DirtyAwareSetFactory::getSetInfo() const
{
   auto* info = dynamic_cast<Info*>(m_set_info.get());
   LOG_ASSERT_ERROR(info != nullptr, "The replacement policy %d has no statistics of its type", m_policy);
   return *info;
}

}// namespace donuts
