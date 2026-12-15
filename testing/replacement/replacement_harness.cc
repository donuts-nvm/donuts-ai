// Tests the replacement policies of DONUTS against those of the simulator, inside the simulator.
// testing/test_replacement.py links this file into a copy of it, where it replaces EpochManager::create()
// (ld --wrap), and ends the process. REPLACEMENT_CASE selects one case, or "all" those that do not abort;
// REPLACEMENT_LOG is the output: "PASS <case>" or "FAIL <case>: <reason>" per line.
//
// The sets are driven as Cache does it, through find(), read_line(), insert() and invalidate(). A victim is
// compared with that of the original class (no dirty blocks) or of an oracle (dirty blocks). The oracles keep
// other state than the policies, e.g. the time of the last use instead of the order or of the tree.
#include "config.hpp"
#include "dirty_aware_set_factory.h"
#include "epoch_manager.h"
#include "shared_cache_block_info.h"
#include "simulator.h"
#include "stats.h"

// To run the MPLRU under each of its policies, whatever the controller would choose
#define private public
#include "mplru_controller_factory.h"
#undef private

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <ranges>
#include <string>
#include <vector>

#include <unistd.h>

namespace
{

using donuts::DirtyAwareCacheSet;
using donuts::DirtyAwareSetFactory;

struct Failure { std::string reason; };

#define CHECK(cond, ...) do if (!(cond)) throw Failure{ std::format("line {}: " #cond ": ", __LINE__) + std::format(__VA_ARGS__) }; while (0)

constexpr UInt32 BLOCK_SIZE = 64;
constexpr UInt32 NO_WAY     = UINT32_MAX;
const String CFG            = "perf_model/replacement_test";

void configure(const std::string& key, const String& value) { Sim()->getCfg()->set(CFG + "/" + key.c_str(), value); }

bool isDirty(const CacheBlockInfo& block)
{
   return block.getCState() == CacheState::MODIFIED || block.getCState() == CacheState::OWNED;
}

UInt32 countDirty(CacheSet& set)
{
   UInt32 count = 0;
   for (UInt32 way = 0; way < set.getAssociativity(); ++way)
      count += isDirty(*set.peekBlock(way));
   return count;
}

// As the cache does it: a set of DONUTS is told of every change
void setState(CacheSet& set, const UInt32 way, const CacheState::cstate_t state)
{
   if (auto* const tested = dynamic_cast<DirtyAwareCacheSet*>(&set))
   {
      tested->trackState(set.peekBlock(way)->getCState(), state);
      set.peekBlock(way)->setCState(state);
      CHECK(tested->getNumDirty() == countDirty(set), "{} dirty blocks counted, {} in the set", tested->getNumDirty(), countDirty(set));
   }
   else
      set.peekBlock(way)->setCState(state);
}

// Commits before an insertion that needs it, as the cache does: the blocks of the set become clean
struct Cleaner
{
   UInt32 commits = 0;
   bool works     = true;

   void prepareInsertion(CacheSet& set)
   {
      const auto* const tested = dynamic_cast<DirtyAwareCacheSet*>(&set);
      if (!works || !tested || !tested->needsCommit())
         return;
      ++commits;
      for (UInt32 way = 0; way < set.getAssociativity(); ++way)
      {
         if (isDirty(*set.peekBlock(way)))
            setState(set, way, CacheState::SHARED);
      }
   }
};

// A third of the blocks is in the previous level
struct QueryCntlr : CacheCntlr
{
   UInt32 cost = 0;
   static bool has(const IntPtr tag) { return tag % 3 == 0; }
   bool isInLowerLevelCache(CacheBlockInfo* block) override { return has(block->getTag()); }
   void incrementQBSLookupCost() override { ++cost; }
};

bool isMetadata(const IntPtr tag) { return tag % 4 == 1; }

struct Access
{
   bool hit    = false;
   UInt32 way  = NO_WAY;
   bool evicts = false;
   IntPtr evicted_tag = 0;
   bool evicted_dirty = false;
};

Access access(CacheSet& set, const IntPtr tag, const bool write, CacheCntlr* cntlr = nullptr, Cleaner* cleaner = nullptr)
{
   Access result;
   if (set.find(tag, &result.way))
   {
      result.hit = true;
      set.read_line(result.way, 0, nullptr, 0, true);
   }
   else
   {
      if (cleaner)
         cleaner->prepareInsertion(set);
      SharedCacheBlockInfo block(tag, CacheState::SHARED), evicted;
      block.setBlockType(isMetadata(tag) ? CacheBlockInfo::PAGE_TABLE_DATA : CacheBlockInfo::DATA);
      set.insert(&block, nullptr, &result.evicts, &evicted, nullptr, cntlr);
      result.evicted_tag   = evicted.getTag();
      result.evicted_dirty = result.evicts && isDirty(evicted);
      CHECK(set.find(tag, &result.way), "block {} was not inserted", tag);
   }
   if (write)
      setState(set, result.way, CacheState::MODIFIED);
   if (const auto* const tested = dynamic_cast<DirtyAwareCacheSet*>(&set))
      CHECK(tested->getNumDirty() == countDirty(set), "{} dirty blocks counted, {} in the set", tested->getNumDirty(), countDirty(set));
   return result;
}

struct Tested
{
   Cleaner cleaner;
   std::unique_ptr<DirtyAwareSetFactory> factory;
   std::unique_ptr<DirtyAwareCacheSet> set;
   String name;

   Tested(const std::string& policy, const UInt32 associativity, const double threshold = 1, const UInt32 index = 0)
   {
      static int count = 0;
      name = ("tested-" + std::to_string(count++)).c_str();
      configure("replacement_policy", policy.c_str());
      configure("cache_set_threshold", std::to_string(threshold).c_str());
      factory = std::make_unique<DirtyAwareSetFactory>(name, CFG, 0, CacheBase::SHARED_CACHE, associativity, BLOCK_SIZE);
      set     = factory->create(index);
   }

   CacheSet* operator->() const { return set.get(); }
   CacheSet& operator*() const { return *set; }
};

Access access(Tested& tested, const IntPtr tag, const bool write, CacheCntlr* cntlr = nullptr)
{
   return access(*tested, tag, write, cntlr, &tested.cleaner);
}

std::string describe(CacheSet& set)
{
   std::string text;
   for (UInt32 way = 0; way < set.getAssociativity(); ++way)
   {
      auto* block = set.peekBlock(way);
      text += block->isValid() ? std::format(" {}{}", block->getTag(), isDirty(*block) ? "w" : "r") : " -";
   }
   return text;
}

// ---- Without dirty blocks: the same victims, statistics and queries as the original class

UInt64 readMetric(const String& object, const String& metric)
{
   auto* const value = Sim()->getStatsManager()->getMetricObject(object, 0, metric);
   return value ? value->recordMetric() : UINT64_MAX;
}

std::vector<String> getMetrics(const UInt32 associativity)
{
   std::vector<String> metrics{ "mplru-metadata-protected", "mplru-data-evicted", "mplru-metadata-evicted", "mplru-data-protected",
                                "mplru-metadata-evicted-for-data", "chirp-dead-correct", "chirp-dead-incorrect",
                                "chirp-alive-correct", "chirp-alive-incorrect", "chirp-bypass-lru" };
   for (UInt32 i = 0; i < associativity; ++i)
      metrics.push_back(("access-mru-" + std::to_string(i)).c_str());
   for (UInt32 i = 0; i < 4; ++i)
      metrics.push_back(("qbs-attempt-" + std::to_string(i)).c_str());
   return metrics;
}

void compareWithOriginal(const std::string& policy, const UInt32 associativity, const bool invalidate, const UInt32 seed)
{
   static int count     = 0;
   const String name    = ("original-" + std::to_string(count++)).c_str();
   Tested tested(policy, associativity);
   const std::unique_ptr<CacheSetInfo> info(CacheSet::createCacheSetInfo(name, CFG, 0, policy.c_str(), associativity));
   const std::unique_ptr<CacheSet> original(CacheSet::createCacheSet(CFG, 0, policy.c_str(), CacheBase::SHARED_CACHE, associativity, BLOCK_SIZE, info.get()));

   std::mt19937 rng(seed);
   QueryCntlr tested_cntlr, original_cntlr;
   UInt32 evictions = 0;
   for (int step = 0; step < 20000; ++step)
   {
      IntPtr tag = rng() % (2 * associativity + 1);
      if (invalidate && rng() % 16 == 0)
      {
         original->invalidate(tag);
         tested->invalidate(tag);
         continue;
      }
      const std::string before = describe(*original);
      const Access expected = access(*original, tag, false, &original_cntlr);
      const Access got      = access(tested, tag, false, &tested_cntlr);
      CHECK(got.way == expected.way && got.hit == expected.hit && got.evicts == expected.evicts,
            "{}-way, step {}, block {} into [{}]: way {}, expected {}", associativity, step, tag, before, got.way, expected.way);
      for (UInt32 way = 0; way < associativity; ++way)
         CHECK(policy == "plru" || tested->getRecencyBits(way) == original->getRecencyBits(way), "step {}, way {}", step, way);
      evictions += got.evicts;
   }
   CHECK(evictions > 1000, "only {} evictions", evictions);
   CHECK(tested.cleaner.commits == 0, "{} commits", tested.cleaner.commits);
   CHECK(tested_cntlr.cost == original_cntlr.cost, "{} != {}", tested_cntlr.cost, original_cntlr.cost);
   CHECK(!policy.ends_with("_qbs") || tested_cntlr.cost > 0, "no query was rejected");
   for (const String& metric: getMetrics(associativity))
      CHECK(readMetric(tested.name, metric) == readMetric(name, metric), "{}: {} != {}", metric.c_str(),
            readMetric(tested.name, metric), readMetric(name, metric));
}

std::vector<UInt32> getAssociativities(const std::string& policy)
{
   if (policy == "plru")
      return { 4, 8 };
   if (policy.starts_with("srrip"))
      return { 8, 16, 20 };// the intervals, up to 7, index the statistics, which have one counter per way
   if (policy.ends_with("_qbs"))
      return { 4, 8, 16 };
   return { 2, 4, 8, 16, 20 };
}

void testClean(const std::string& policy)
{
   for (const UInt32 associativity: getAssociativities(policy))
   {
      for (UInt32 seed = 1; seed <= 3; ++seed)
      {
         compareWithOriginal(policy, associativity, false, seed);
         // The original evicts in turns even if there is a free way; DONUTS always fills it first
         if (policy != "round_robin")
            compareWithOriginal(policy, associativity, true, seed);
      }
   }
}

struct FixedController : IMPLRUController
{
   int level = 0;
   void initialize(UInt32) override {}
   void cleanup() override {}
   void loadConfig(core_id_t, const String&) override {}
   void tryProcessEpoch(core_id_t) override {}
   int getMetaLevel(core_id_t) const override { return level; }
   bool isEngaged(core_id_t) const override { return true; }
   bool isInitialized() const override { return true; }
   const char* getTypeName() const override { return "fixed"; }
};

void testMplruPolicies()
{
   FixedController controller;
   MPLRUControllerFactory::s_controller  = &controller;
   MPLRUControllerFactory::s_initialized = true;
   configure("mplru/mode", "adaptive");
   for (controller.level = 0; controller.level < 12; ++controller.level)
   {
      try
      {
         for (const UInt32 associativity: { 4, 8, 16 })
            compareWithOriginal("mplru", associativity, true, 7);
      }
      catch (const Failure& failure)
      {
         throw Failure{ std::format("policy {}: {}", controller.level, failure.reason) };
      }
   }
   MPLRUControllerFactory::s_controller = nullptr;
   configure("mplru/mode", "disabled");
   compareWithOriginal("mplru", 8, true, 7);
   configure("mplru/mode", "always");
}

// ---- With dirty blocks: an oracle per policy

struct Oracle
{
   const UInt32 ways;
   explicit Oracle(const UInt32 associativity) : ways(associativity), last_use(associativity, 0) {}
   virtual ~Oracle() = default;

   std::vector<UInt64> last_use;
   UInt64 time = 0;

   virtual void use(const UInt32 way) { last_use[way] = ++time; }
   virtual void insert(const UInt32 way) { use(way); }
   virtual UInt32 victim(const std::vector<bool>& clean, CacheSet& set) = 0;

   UInt32 best(const std::function<bool(UInt32)>& allowed, const bool oldest = true) const
   {
      UInt32 found = NO_WAY;
      for (UInt32 way = 0; way < ways; ++way)
         if (allowed(way) && (found == NO_WAY || (last_use[way] < last_use[found]) == oldest))
            found = way;
      return found;
   }
   UInt32 newest() const { return best([](UInt32) { return true; }, false); }
};

struct OracleLRU : Oracle
{
   using Oracle::Oracle;
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override { return best([&](auto way) { return clean[way]; }); }
};

struct OracleMRU : Oracle
{
   using Oracle::Oracle;
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override { return best([&](auto way) { return clean[way]; }, false); }
};

struct OracleLRUQuery : Oracle
{
   using Oracle::Oracle;
   UInt32 victim(const std::vector<bool>& clean, CacheSet& set) override
   {
      for (int attempt = 0;; ++attempt)
      {
         const UInt32 way = best([&](auto w) { return clean[w]; });
         if (attempt == 3 || !QueryCntlr::has(set.peekBlock(way)->getTag()))
            return way;
         use(way);
      }
   }
};

struct OracleNMRU : Oracle
{
   using Oracle::Oracle;
   UInt32 turn = 0;
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override
   {
      UInt32 found = newest();
      for (UInt32 i = ways; i-- > 0;)
         if (const UInt32 way = (turn + i) % ways; clean[way] && way != newest())
            found = way;
      turn = (found + 1) % ways;
      return found;
   }
};

struct OracleNRU : Oracle
{
   using Oracle::Oracle;
   UInt32 turn = 0;
   std::vector<UInt32> uses;// since the marks were cleared
   void use(const UInt32 way) override
   {
      uses.push_back(way);
      if (uses.size() == ways)
         uses.clear();
   }
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override
   {
      for (const bool accept_used: { false, true })
         for (UInt32 i = 0; i < ways; ++i)
            if (const UInt32 way = (turn + i) % ways; clean[way] && (accept_used || !std::ranges::contains(uses, way)))
            {
               turn = (way + 1) % ways;
               return way;
            }
      return NO_WAY;
   }
};

// Each node points to the half whose last use is the oldest
struct OraclePLRU : Oracle
{
   using Oracle::Oracle;
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override { return search(clean, 0, ways); }
   UInt32 search(const std::vector<bool>& clean, const UInt32 first, const UInt32 size) const
   {
      if (size == 1)
         return clean[first] ? first : NO_WAY;
      const UInt32 half = size / 2;
      const auto last   = [&](const UInt32 from) { return *std::max_element(&last_use[from], &last_use[from] + half); };
      const bool second = last(first) > last(first + half);
      const UInt32 way  = search(clean, first + second * half, half);
      return way != NO_WAY ? way : search(clean, first + !second * half, half);
   }
};

struct OracleRoundRobin : Oracle
{
   using Oracle::Oracle;
   UInt32 turn = ways - 1;
   void use(UInt32) override {}
   void insert(const UInt32 way) override { if (way == turn) turn = (turn + ways - 1) % ways; }
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override
   {
      while (!clean[turn])
         turn = (turn + ways - 1) % ways;
      return turn;
   }
};

// Closed form: all grow old by the distance from the oldest clean block to the maximum
struct OracleSRRIP : Oracle
{
   static constexpr int MAX = 7;
   UInt32 turn = 0;
   std::vector<int> age;
   explicit OracleSRRIP(const UInt32 associativity) : Oracle(associativity), age(associativity, MAX - 1) {}
   void use(const UInt32 way) override { age[way] = std::max(age[way] - 1, 0); }
   void insert(const UInt32 way) override { age[way] = MAX - 1; }
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override
   {
      int oldest = 0;
      for (UInt32 way = 0; way < ways; ++way)
         if (clean[way])
            oldest = std::max(oldest, age[way]);
      UInt32 found = NO_WAY;
      for (UInt32 i = ways; i-- > 0;)
         if (const UInt32 way = (turn + i) % ways; clean[way] && age[way] == oldest)
            found = way;
      for (int& a: age)
         a = std::min(a + MAX - oldest, MAX);
      turn = (found + 1) % ways;
      return found;
   }
};

// mode = always: clean data, then clean metadata, neither the most recently used, then any clean block
struct OracleMPLRU : Oracle
{
   using Oracle::Oracle;
   UInt32 victim(const std::vector<bool>& clean, CacheSet& set) override
   {
      for (const bool metadata: { false, true })
         if (const UInt32 way = best([&](auto w) { return clean[w] && w != newest() && set.peekBlock(w)->isPageTableBlock() == metadata; }); way != NO_WAY)
            return way;
      return best([&](auto way) { return clean[way]; });
   }
};

// Without a program counter there is one counter: how many evicted blocks were not reused
struct OracleCHiRP : Oracle
{
   std::vector<bool> dead, reused;
   int counter = 0;
   explicit OracleCHiRP(const UInt32 associativity) : Oracle(associativity), dead(associativity, false), reused(associativity, false) {}
   void use(const UInt32 way) override
   {
      if (!reused[way])
         counter = std::max(counter - 1, 0);
      reused[way] = true;
      dead[way]   = counter >= 2;
      Oracle::use(way);
   }
   void insert(const UInt32 way) override
   {
      reused[way] = false;
      dead[way]   = counter >= 2;
      Oracle::use(way);
   }
   UInt32 victim(const std::vector<bool>& clean, CacheSet&) override
   {
      UInt32 way = best([&](auto w) { return clean[w] && dead[w]; });
      if (way == NO_WAY)
         way = best([&](auto w) { return clean[w]; });
      if (!reused[way])
         counter = std::min(counter + 1, 3);
      return way;
   }
};

std::unique_ptr<Oracle> createOracle(const std::string& policy, const UInt32 associativity)
{
   if (policy == "lru") return std::make_unique<OracleLRU>(associativity);
   if (policy == "lru_qbs") return std::make_unique<OracleLRUQuery>(associativity);
   if (policy == "mru") return std::make_unique<OracleMRU>(associativity);
   if (policy == "nmru") return std::make_unique<OracleNMRU>(associativity);
   if (policy == "nru") return std::make_unique<OracleNRU>(associativity);
   if (policy == "plru") return std::make_unique<OraclePLRU>(associativity);
   if (policy == "round_robin") return std::make_unique<OracleRoundRobin>(associativity);
   if (policy == "srrip") return std::make_unique<OracleSRRIP>(associativity);
   if (policy == "mplru") return std::make_unique<OracleMPLRU>(associativity);
   if (policy == "chirp") return std::make_unique<OracleCHiRP>(associativity);
   return nullptr;// random and srrip_qbs: only the rules that hold for every policy
}

void stressDirty(const std::string& policy, const UInt32 associativity, const double threshold, const UInt32 write_percentage)
{
   Tested tested(policy, associativity, threshold, 5);
   const auto oracle = createOracle(policy, associativity);
   const UInt32 limit = tested.set->getThreshold();
   std::mt19937 rng(associativity * 1000 + write_percentage);
   QueryCntlr cntlr;
   UInt32 commits = 0, clean_evictions = 0;

   for (int step = 0; step < 20000; ++step)
   {
      IntPtr tag = rng() % (2 * associativity + 1);
      UInt32 way = NO_WAY;
      switch (rng() % 64)
      {
         case 0:
            if (tested->find(tag, &way))// the cache gives the data away first
               setState(*tested, way, CacheState::SHARED);
            tested->invalidate(tag);
            continue;
         case 1:
            if (tested->find(tag, &way) && isDirty(*tested->peekBlock(way)))
               setState(*tested, way, CacheState::OWNED);
            continue;
         case 2:// an upgrade in progress, which soon ends
            for (way = 0; way < associativity; ++way)
               if (tested->peekBlock(way)->getCState() == CacheState::SHARED_UPGRADING)
                  setState(*tested, way, CacheState::MODIFIED);
            if (tested->find(tag, &way) && !isDirty(*tested->peekBlock(way)))
               setState(*tested, way, CacheState::SHARED_UPGRADING);
            continue;
      }

      // What has to happen, from the rules alone
      std::vector<bool> clean(associativity);
      bool free = false;
      UInt32 dirty = 0, upgrading = 0;
      for (way = 0; way < associativity; ++way)
      {
         auto* block = tested->peekBlock(way);
         free |= !block->isValid();
         dirty += isDirty(*block);
         upgrading += block->getCState() == CacheState::SHARED_UPGRADING;
         clean[way] = !isDirty(*block) && block->getCState() != CacheState::SHARED_UPGRADING;
      }
      const bool miss   = !tested->find(tag);
      const bool commit = miss && !free && (dirty >= limit || dirty + upgrading == associativity);
      UInt32 expected   = NO_WAY;
      if (miss && !free)
      {
         if (commit)
            for (way = 0; way < associativity; ++way)
               clean[way] = tested->peekBlock(way)->getCState() != CacheState::SHARED_UPGRADING;
         if (oracle)
            expected = oracle->victim(clean, *tested);
      }

      const std::string before = describe(*tested);
      const auto where = [&] { return std::format("{}-way, limit {}, step {}, block {} into [{}]", associativity, limit, step, tag, before); };
      // A write to a block being upgraded ends the upgrade
      const Access got = access(tested, tag, rng() % 100 < write_percentage, &cntlr);
      CHECK(got.evicts == (miss && !free), "{}", where());
      CHECK(tested.cleaner.commits == commits + commit, "{}: {} commits, expected {}", where(), tested.cleaner.commits - commits, commit);
      CHECK(!got.evicted_dirty, "{}: evicted dirty block {}", where(), got.evicted_tag);
      CHECK(!got.evicts || clean[got.way], "{}: way {} was not a candidate", where(), got.way);
      CHECK(expected == NO_WAY || got.way == expected, "{}: way {}, expected {}", where(), got.way, expected);
      commits = tested.cleaner.commits;
      clean_evictions += got.evicts && !commit;
      if (oracle)
      {
         if (miss)
            oracle->insert(got.way);
         else
            oracle->use(got.way);
      }
   }
   CHECK(write_percentage == 0 || commits > 10, "only {} commits", commits);
   CHECK(limit == 1 || write_percentage > 50 || clean_evictions > 100, "only {} evictions without a commit", clean_evictions);
}

void testDirty(const std::string& policy)
{
   for (const UInt32 associativity: getAssociativities(policy))
   {
      for (const double threshold: { 0.01, 0.5, 0.75, 1.0 })
         for (const UInt32 write_percentage: { 5, 40, 90 })
            stressDirty(policy, associativity, threshold, write_percentage);
   }
}

// The old classes ended the simulation, or never returned, when the whole set was dirty
void testAllDirty(const std::string& policy)
{
   const UInt32 associativity = 8;
   Tested tested(policy, associativity);
   QueryCntlr cntlr;
   for (IntPtr tag = 1; tag <= associativity; ++tag)
      access(tested, tag, true, &cntlr);
   CHECK(tested.cleaner.commits == 0, "a commit before the set was full");
   CHECK(tested.set->getNumDirty() == associativity, "{}", tested.set->getNumDirty());
   access(tested, 1, true, &cntlr);
   CHECK(tested.cleaner.commits == 0, "a hit ended the epoch");
   const Access got = access(tested, 100, false, &cntlr);
   CHECK(tested.cleaner.commits == 1 && got.evicts && !got.evicted_dirty, "{} commits", tested.cleaner.commits);
   CHECK(tested.set->getNumDirty() == 0, "{}", tested.set->getNumDirty());
}

// ---- Cases with a known answer

IntPtr evict(Tested& tested, const IntPtr tag, const bool write)
{
   const Access got = access(tested, tag, write);
   CHECK(!got.hit, "block {}", tag);
   return got.evicts ? got.evicted_tag : 0;
}

// Figure fig:DonutsLRUR of the thesis: 4 ways, limit of 100%
void testThesisFigure()
{
   Tested tested("lru", 4);
   enum { A = 1, B, C, D, E, F, G };
   CHECK(evict(tested, A, true) == 0 && evict(tested, B, false) == 0 && evict(tested, C, false) == 0 && evict(tested, D, false) == 0, "steps 1 to 4");
   CHECK(evict(tested, E, true) == B, "step 5:{}", describe(*tested));
   CHECK(evict(tested, F, true) == C, "step 6:{}", describe(*tested));
   CHECK(access(tested, D, true).hit && tested.set->getNumDirty() == 4, "step 7:{}", describe(*tested));
   CHECK(tested.cleaner.commits == 0, "a commit before step 8");
   CHECK(evict(tested, G, false) == A, "step 8:{}", describe(*tested));
   CHECK(tested.cleaner.commits == 1 && tested.set->getNumDirty() == 0, "step 8a:{}", describe(*tested));
}

// D1: the only clean block is the most recently used one
void testOnlyCleanIsNewest(const std::string& policy)
{
   configure("srrip/bits", "2");
   Tested tested(policy, 4);
   configure("srrip/bits", "3");
   for (IntPtr tag = 1; tag <= 4; ++tag)
      access(tested, tag, tag < 4);
   const Access got = access(tested, 5, false);
   CHECK(got.evicted_tag == 4 && !got.evicted_dirty, "evicted {}:{}", got.evicted_tag, describe(*tested));
   CHECK(tested.cleaner.commits == 0, "{} commits", tested.cleaner.commits);
}

// D2: the block that is inserted by the allocation that commits is the most recently used one
void testInsertedAfterCommit()
{
   Tested tested("lru", 4);
   for (IntPtr tag = 1; tag <= 4; ++tag)
      access(tested, tag, true);
   for (IntPtr tag = 5; tag <= 8; ++tag)
      CHECK(evict(tested, tag, false) == tag - 4, "block {}:{}", tag, describe(*tested));
   CHECK(tested.cleaner.commits == 1, "{} commits", tested.cleaner.commits);
}

void testPlruOtherHalf()
{
   // After 0, 1, 2, 3 the tree points to way 0. With it dirty, the victim is way 1; with both, way 2
   for (const auto& [dirty, victim]: { std::pair{ 0, 1 }, { 1, 2 }, { 2, 3 } })
   {
      Tested tested("plru", 4);
      for (IntPtr tag = 1; tag <= 4; ++tag)
         access(tested, tag, static_cast<int>(tag) - 1 <= dirty);
      const Access got = access(tested, 9, false);
      CHECK(got.way == static_cast<UInt32>(victim), "{} dirty: way {}, expected {}", dirty + 1, got.way, victim);
   }
}

void testRandomDraw()
{
   constexpr UInt32 ASSOCIATIVITY = 8;
   Tested first("random", ASSOCIATIVITY), second("random", ASSOCIATIVITY), other("random", ASSOCIATIVITY, 1, 1);
   std::array<UInt32, ASSOCIATIVITY> victims{};
   UInt32 same = 0;
   constexpr UInt32 DRAWS = 60000;
   for (auto* tested: { &first, &second, &other })
      for (IntPtr tag = 1; tag <= ASSOCIATIVITY; ++tag)
         access(*tested, tag, tag <= 2);// ways 0 and 1 stay dirty
   for (IntPtr tag = 100; tag < 100 + DRAWS; ++tag)
   {
      const UInt32 way = access(first, tag, false).way;
      CHECK(way == access(second, tag, false).way, "two equal sets differ");
      same += way == access(other, tag, false).way;
      ++victims[way];
   }
   CHECK(victims[0] == 0 && victims[1] == 0, "evicted a dirty block");
   for (UInt32 way = 2; way < ASSOCIATIVITY; ++way)
      CHECK(std::abs(static_cast<int>(victims[way]) - static_cast<int>(DRAWS / 6)) < 500, "way {}: {} of {}", way, victims[way], DRAWS);
   CHECK(same < DRAWS / 4, "the sets draw the same: {} of {}", same, DRAWS);
}

// Free ways are filled without losing the turn
void testRoundRobinFreeWay()
{
   Tested tested("round_robin", 4);
   for (IntPtr tag = 1; tag <= 4; ++tag)
      CHECK(access(tested, tag, false).way == 4 - tag, "block {}", tag);
   IntPtr tag = 3;// way 1
   tested->invalidate(tag);
   CHECK(access(tested, 5, false).way == 1 && access(tested, 6, false).way == 3, "{}", describe(*tested));
   CHECK(access(tested, 7, false).way == 2, "{}", describe(*tested));
}

void testThreshold()
{
   const std::vector<std::tuple<UInt32, double, UInt32>> expected{
      { 4, 1, 4 }, { 4, 0.75, 3 }, { 4, 0.5, 2 }, { 4, 0.3, 2 }, { 4, 0.01, 1 }, { 16, 1, 16 }, { 16, 0.75, 12 }, { 16, 0.9, 15 },
      { 20, 0.35, 7 }, { 20, 0.05, 1 }, { 10, 0.7, 7 }
   };
   for (const auto& [associativity, fraction, limit]: expected)
      CHECK(Tested("lru", associativity, fraction).set->getThreshold() == limit, "{} of {} ways: {}", fraction, associativity,
            Tested("lru", associativity, fraction).set->getThreshold());
}

// An absent threshold is 100%
void testDefaultThreshold()
{
   const String cfg = "perf_model/replacement_test_default";
   Sim()->getCfg()->set(cfg + "/replacement_policy", String("lru"));
   const DirtyAwareSetFactory factory("default", cfg, 0, CacheBase::SHARED_CACHE, 16, BLOCK_SIZE);
   CHECK(factory.getThreshold() == 16, "{}", factory.getThreshold());
}

void measure(const std::string& policy, FILE* out)
{
   constexpr UInt32 ASSOCIATIVITY = 8;
   constexpr int STEPS = 2000000;
   static int count    = 0;
   Tested tested(policy, ASSOCIATIVITY);
   const std::unique_ptr<CacheSetInfo> info(CacheSet::createCacheSetInfo(("timed-" + std::to_string(count++)).c_str(), CFG, 0, policy.c_str(), ASSOCIATIVITY));
   const std::unique_ptr<CacheSet> original(CacheSet::createCacheSet(CFG, 0, policy.c_str(), CacheBase::SHARED_CACHE, ASSOCIATIVITY, BLOCK_SIZE, info.get()));
   const auto time = [](CacheSet& set) {
      QueryCntlr cntlr;
      double best = 1e9;
      for (int repetition = 0; repetition < 5; ++repetition)
      {
         SharedCacheBlockInfo evicted;
         bool eviction;
         const auto start = std::chrono::steady_clock::now();
         for (int i = 0; i < STEPS; ++i)
         {
            SharedCacheBlockInfo block(i + 1, CacheState::SHARED);
            set.insert(&block, nullptr, &eviction, &evicted, nullptr, &cntlr);
         }
         best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / STEPS);
      }
      return best;
   };
   const double before = time(*original), after = time(*tested);
   fprintf(out, "TIME %-12s original %5.1f ns, donuts %5.1f ns per insertion\n", policy.c_str(), before, after);
}

constexpr std::array POLICIES{ "lru", "lru_qbs", "mru", "nmru", "nru", "plru", "srrip", "srrip_qbs", "random", "round_robin", "mplru", "chirp" };

std::map<std::string, std::function<void()>> getCases()
{
   std::map<std::string, std::function<void()>> cases{
      { "mplru-policies", testMplruPolicies }, { "thesis-figure", testThesisFigure }, { "inserted-after-commit", testInsertedAfterCommit },
      { "plru-other-half", testPlruOtherHalf }, { "random-draw", testRandomDraw }, { "round-robin-free-way", testRoundRobinFreeWay },
      { "threshold", testThreshold }, { "threshold-default", testDefaultThreshold }
   };
   for (const std::string policy: POLICIES)
   {
      if (policy != "random")// the original draws according to the time of day
         cases["clean-" + policy] = [policy] { testClean(policy); };
      cases["dirty-" + policy]     = [policy] { testDirty(policy); };
      cases["all-dirty-" + policy] = [policy] { testAllDirty(policy); };
      if (!policy.ends_with("_qbs"))
         cases["only-clean-is-newest-" + policy] = [policy] { testOnlyCleanIsNewest(policy); };
   }
   return cases;
}

// Cases that have to end the simulation with an error
std::map<std::string, std::function<void()>> getErrors()
{
   const auto fill = [](Tested& tested, const bool write) {
      for (IntPtr tag = 1; tag <= tested->getAssociativity() + 1; ++tag)
         access(tested, tag, write);
   };
   return {
      { "error-threshold-zero", [] { Tested("lru", 8, 0); } },
      { "error-threshold-negative", [] { Tested("lru", 8, -0.5); } },
      { "error-threshold-large", [] { Tested("lru", 8, 1.01); } },
      { "error-policy", [] { Tested("lrur", 8); } },
      { "error-plru-16", [] { Tested("plru", 16); } },
      { "error-srrip-bits", [] { configure("srrip/bits", "0"); Tested("srrip", 8); } },
      { "error-srrip-ways", [] { Tested("srrip", 4); } },
      { "error-qbs-without-controller", [fill] { Tested tested("lru_qbs", 8); fill(tested, false); } },
      { "error-without-commit", [fill] { Tested tested("lru", 8); tested.cleaner.works = false; fill(tested, true); } },
      { "error-all-upgrading", [fill] {
           Tested tested("lru", 4);
           fill(tested, false);
           for (UInt32 way = 0; way < 4; ++way)
              setState(*tested, way, CacheState::SHARED_UPGRADING);
           access(tested, 50, false);
        } },
   };
}

[[noreturn]] void run()
{
   FILE* const out            = fopen(getenv("REPLACEMENT_LOG"), "w");
   const std::string selected = getenv("REPLACEMENT_CASE");

   configure("qbs/attempts", "4");
   configure("srrip/bits", "3");
   configure("srrip/tlb_enabled", "false");
   configure("mplru/mode", "always");
   configure("mplru/mpki_threshold", "5.0");

   if (const auto errors = getErrors(); errors.contains(selected))
   {
      errors.at(selected)();
      fprintf(out, "FAIL %s: the simulation did not end\n", selected.c_str());
   }
   for (const auto& [name, test]: getCases())
   {
      if (selected != "all" && selected != name)
         continue;
      try
      {
         test();
         fprintf(out, "PASS %s\n", name.c_str());
      }
      catch (const Failure& failure)
      {
         fprintf(out, "FAIL %s: %s\n", name.c_str(), failure.reason.c_str());
      }
      fflush(out);
   }
   if (selected == "time")
      for (const char* policy: POLICIES)
         measure(policy, out);
   fprintf(out, "END\n");
   fclose(out);
   _exit(0);
}

}// namespace

std::unique_ptr<EpochManager> createWrapped() __asm__("__wrap__ZN12EpochManager6createEv");
std::unique_ptr<EpochManager> createWrapped() { run(); }
