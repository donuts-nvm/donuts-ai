// The EpochPredictor alone.
#include "epoch_predictor.h"

#include <cstdio>
#include <cstdlib>
#include <set>

namespace
{
using donuts::EpochPredictor;
using donuts::LogStrategy;
constexpr auto LOR = LogStrategy::LOR;
constexpr auto LOW = LogStrategy::LOW;

void expect(const bool ok, const char* what, const int line)
{
   if (ok)
      return;
   std::printf("line %d: expected %s\n", line, what);
   std::exit(1);
}
#define EXPECT(condition) expect(condition, #condition, __LINE__)

// Room for any number of regions: the replacement is tested on the cache of the simulator
struct Regions final : donuts::RegionCache
{
   std::set<UInt64> present;
   bool access(const UInt64 region) override { return present.contains(region); }
   bool insert(const UInt64 region) override
   {
      present.insert(region);
      return false;
   }
   void erase(const UInt64 region) override { present.erase(region); }
};

EpochPredictor::Parameters parameters(const LogStrategy default_strategy = LOW)
{
   return { .region_size = 4096, .threshold = 0.5, .default_strategy = default_strategy };
}

// Table tab:DonutsExemplo of the thesis: r1 modifies much of what it reads and r2 little of it
void exampleOfTheThesis()
{
   Regions regions;
   EpochPredictor predictor(parameters(), regions);
   const auto& statistics = predictor.getStatistics();
   constexpr IntPtr r1 = 0x10000, r2 = 0x20000;

   EXPECT(predictor.startEpoch(r1) == LOW);
   predictor.endEpoch(8, 10);// high: inserts r1
   EXPECT(predictor.startEpoch(r2) == LOW);
   predictor.endEpoch(1, 10);
   EXPECT(predictor.startEpoch(r1 + 4095) == LOR);// the same region
   predictor.endEpoch(8, 10);
   EXPECT(predictor.startEpoch(r2) == LOW);
   predictor.endEpoch(1, 10);
   EXPECT(predictor.startEpoch(r1) == LOR);
   predictor.endEpoch(1, 10);// low: removes r1
   EXPECT(predictor.startEpoch(r1) == LOW);
   predictor.endEpoch(1, 10);

   EXPECT(statistics.epochs_lor == 2);
   EXPECT(statistics.epochs_low == 4);
   EXPECT(statistics.hits == 2);
   EXPECT(statistics.wrong_low == 1);
   EXPECT(statistics.wrong_lor == 1);
   EXPECT(statistics.insertions == 1);
   EXPECT(statistics.removals == 1);
}

void threshold()
{
   Regions regions;
   EpochPredictor predictor(parameters(), regions);
   predictor.startEpoch(0);
   predictor.endEpoch(4, 9);// below one half
   EXPECT(predictor.startEpoch(0) == LOW);
   predictor.endEpoch(5, 10);// reaches it
   EXPECT(predictor.startEpoch(0) == LOR);
   // An epoch that read and modified nothing says nothing about its region
   predictor.endEpoch(0, 0);
   EXPECT(predictor.startEpoch(0) == LOR);
}

// With LoR as the default, the cache holds the regions that are better with LoW
void defaultLor()
{
   Regions regions;
   EpochPredictor predictor(parameters(LOR), regions);
   EXPECT(predictor.startEpoch(0) == LOR);
   predictor.endEpoch(9, 10);
   EXPECT(predictor.startEpoch(0) == LOR);
   predictor.endEpoch(1, 10);
   EXPECT(predictor.startEpoch(0) == LOW);
   predictor.endEpoch(9, 10);
   EXPECT(predictor.startEpoch(0) == LOR);
}
}

int main()
{
   exampleOfTheThesis();
   threshold();
   defaultLor();
   std::printf("ok\n");
}
