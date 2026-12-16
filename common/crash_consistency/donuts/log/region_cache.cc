#include "region_cache.h"

#include "cache.h"
#include "log.h"

#include <bit>

using donuts::SimRegionCache;

namespace
{
UInt32
numberOfSets(const UInt32 num_entries, const UInt32 associativity)
{
   LOG_ASSERT_ERROR(associativity > 0 && num_entries % associativity == 0 && std::has_single_bit(num_entries / associativity),
                    "Invalid epoch predictor: %u entries of associativity %u (the number of sets has to be a power of two)",
                    num_entries, associativity);
   return num_entries / associativity;
}
}

SimRegionCache::SimRegionCache(const String& name, const core_id_t core_id, const UInt32 num_entries,
                               const UInt32 associativity, const String& replacement_policy) :
    m_cache(std::make_unique<Cache>(name, "perf_model/epoch_predictor", core_id, numberOfSets(num_entries, associativity),
                                    associativity, 1, replacement_policy, CacheBase::SHARED_CACHE))
{}

SimRegionCache::~SimRegionCache() = default;

bool
SimRegionCache::access(const UInt64 region)
{
   // A load of no bytes: there is no data, and this is what updates the replacement state
   return m_cache->accessSingleLine(region, Cache::LOAD, nullptr, 0, SubsecondTime::Zero(), true) != nullptr;
}

bool
SimRegionCache::insert(const UInt64 region)
{
   Byte data = 0, evicted_data = 0;
   bool eviction = false;
   IntPtr evicted_address;
   CacheBlockInfo evicted;
   m_cache->insertSingleLine(region, &data, &eviction, &evicted_address, &evicted, &evicted_data, SubsecondTime::Zero());
   return eviction;
}

void
SimRegionCache::erase(const UInt64 region)
{
   m_cache->invalidateSingleLine(region);
}
