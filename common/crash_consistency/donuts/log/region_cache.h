#pragma once

#include "fixed_types.h"

#include <memory>

class Cache;

namespace donuts
{

// The small cache of code regions of the EpochPredictor: it holds tags only
class RegionCache
{
public:
   virtual ~RegionCache() = default;

   // Whether the region is there. Counts as a use for the replacement policy
   virtual bool access(UInt64 region) = 0;
   // Puts in a region that is not there. Returns whether another one left to make room
   virtual bool insert(UInt64 region) = 0;
   virtual void erase(UInt64 region) = 0;
};

// RegionCache on a cache of the simulator, with any of its replacement policies (lru, random, plru, ...)
class SimRegionCache final : public RegionCache
{
public:
   // name: of the statistics, one per cache. num_entries / associativity has to be a power of two.
   // The parameters of the replacement policy, if it has any, are read from perf_model/epoch_predictor
   SimRegionCache(const String& name, core_id_t core_id, UInt32 num_entries, UInt32 associativity,
                  const String& replacement_policy);
   ~SimRegionCache() override;

   bool access(UInt64 region) override;
   bool insert(UInt64 region) override;
   void erase(UInt64 region) override;

private:
   const std::unique_ptr<Cache> m_cache;// lines of one byte, so that addresses are regions
};

}// namespace donuts
