#pragma once

#include "cache_set_lru.h"
#include "dirty_aware_cache_set.h"
#include "dirty_aware_srrip.h"

#include <memory>

namespace donuts
{

// Creates the sets of one cache. <cfgname>/replacement_policy names any policy of the simulator and
// <cfgname>/cache_set_threshold is the fraction of dirty blocks, in (0, 1], at which a set ends the epoch
// (1 if absent). The statistics of the policy are those of the original one. Has to outlive the sets.
class DirtyAwareSetFactory
{
public:
   DirtyAwareSetFactory(const String& name, const String& cfgname, core_id_t core_id, CacheBase::cache_t cache_type,
                        UInt32 associativity, UInt32 block_size);

   [[nodiscard]] std::unique_ptr<DirtyAwareCacheSet> create(UInt32 index) const;

   [[nodiscard]] UInt32 getThreshold() const { return m_threshold; }

   // The number of dirty blocks, of num_blocks, that reaches the fraction in this key of the configuration
   [[nodiscard]] static UInt32 loadThreshold(const String& key, core_id_t core_id, UInt32 num_blocks, double default_fraction);

private:
   const CacheBase::ReplacementPolicy m_policy;
   const CacheBase::cache_t m_cache_type;
   const UInt32 m_associativity;
   const UInt32 m_block_size;
   const UInt32 m_threshold;
   const std::unique_ptr<CacheSetInfo> m_set_info;// null for the policies without statistics
   const UInt8 m_num_attempts;
   DirtyAwareSRRIP::Settings m_srrip{};

   template <typename Info>
   [[nodiscard]] Info& getSetInfo() const;
};

}// namespace donuts
