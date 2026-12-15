// NvmWriteQueue alone: delays worked out by hand, and random requests checked against a
// straightforward model of the same queue.
#include "nvm_write_queue.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace
{
SubsecondTime ns(const UInt64 value) { return SubsecondTime::NS(value); }

void expect(const char* what, const UInt64 line, const SubsecondTime actual, const UInt64 expected_ns)
{
   if (actual == ns(expected_ns))
      return;
   std::printf("line %lu: %s is %lu fs, expected %lu ns\n", static_cast<unsigned long>(line), what,
               static_cast<unsigned long>(actual.getFS()), static_cast<unsigned long>(expected_ns));
   std::exit(1);
}
#define EXPECT(call, expected_ns) expect(#call, __LINE__, call, expected_ns)

NvmWriteQueue make(const UInt32 entries, const UInt32 writers = 1, const bool merging = true, const UInt64 enqueue = 0)
{
   return NvmWriteQueue({ .num_entries = entries, .parallel_writes = writers, .merging = merging, .enqueue_latency = ns(enqueue) });
}

void byHand()
{
   // Two entries, one write at a time, 500 ns each: done at 500, 1000, 1500, 2000
   auto queue = make(2);
   EXPECT(queue.read(ns(0)), 0);
   EXPECT(queue.write(0, ns(0), ns(500)), 0);
   EXPECT(queue.write(64, ns(10), ns(500)), 0);
   EXPECT(queue.read(ns(20)), 0);                  // two waiting writes delay nobody
   EXPECT(queue.write(128, ns(100), ns(500)), 400);// full until 500
   EXPECT(queue.read(ns(99)), 0);                  // before the write that found it full
   EXPECT(queue.read(ns(100)), 400);
   EXPECT(queue.read(ns(499)), 1);
   EXPECT(queue.read(ns(500)), 0);
   EXPECT(queue.write(192, ns(200), ns(500)), 800);// waits for the controller, and then until 1000
   EXPECT(queue.read(ns(150)), 850);               // the two periods are a single one
   EXPECT(queue.write(256, ns(9000), ns(500)), 0); // everything is written by then
   EXPECT(queue.getStatistics().total_write_delay, 1200);
   EXPECT(queue.getStatistics().total_read_delay, 1251);
   EXPECT(ns(queue.getStatistics().full), 2);

   // Two writes at a time: done at 500, 500, 1000
   auto parallel = make(3, 2);
   EXPECT(parallel.write(0, ns(0), ns(500)), 0);
   EXPECT(parallel.write(64, ns(0), ns(500)), 0);
   EXPECT(parallel.write(128, ns(0), ns(500)), 0);
   EXPECT(parallel.write(192, ns(0), ns(500)), 500);
   EXPECT(parallel.write(256, ns(500), ns(500)), 0);// both writes ended at 500

   // A write replaces one to the same address that did not start
   auto merging = make(2);
   EXPECT(merging.write(0, ns(0), ns(500)), 0);
   EXPECT(merging.write(64, ns(0), ns(500)), 0);
   EXPECT(merging.write(64, ns(1), ns(500)), 0);
   EXPECT(ns(merging.getStatistics().merged), 1);
   EXPECT(merging.write(0, ns(2), ns(500)), 498);// this one did: no merging, and the queue is full

   auto separate = make(2, 1, false);
   EXPECT(separate.write(0, ns(0), ns(500)), 0);
   EXPECT(separate.write(64, ns(0), ns(500)), 0);
   EXPECT(separate.write(64, ns(1), ns(500)), 499);

   auto enqueue = make(1, 1, true, 5);
   EXPECT(enqueue.write(0, ns(0), ns(100)), 5);
   EXPECT(enqueue.write(64, ns(0), ns(100)), 105);

   // Out of order: a write earlier than the last one waits for the queue, not for the difference
   auto late = make(1);
   EXPECT(late.write(0, ns(1000), ns(100)), 0);
   EXPECT(late.write(64, ns(900), ns(100)), 100);
   EXPECT(late.read(ns(950)), 0);
}

// In order, without merging: each write waits until fewer than num_entries of the earlier ones are unfinished
void random(const unsigned seed)
{
   std::mt19937 generator(seed);
   const auto draw = [&](const UInt64 max) { return generator() % (max + 1); };
   const UInt32 entries = 1 + draw(7), writers = 1 + draw(3);
   auto queue = make(entries, writers, false);

   std::vector<UInt64> completions, writer_free(writers, 0);
   UInt64 now = 0, accepted = 0;
   for (int i = 0; i < 400; ++i)
   {
      now += draw(i % 100 < 50 ? 20 : 200);
      const UInt64 cost = 1 + draw(150);
      const bool is_read = draw(2) == 0;
      const UInt64 held  = std::max(now, accepted);// accepted: when the last write entered
      if (is_read)
      {
         EXPECT(queue.read(ns(now)), held - now);
         continue;
      }
      accepted = held;
      while (static_cast<UInt32>(std::ranges::count_if(completions, [&](const UInt64 c) { return c > accepted; })) >= entries)
         ++accepted;
      const auto writer = std::ranges::min_element(writer_free);
      *writer           = std::max(accepted, *writer) + cost;
      completions.push_back(*writer);
      EXPECT(queue.write(i * 64, ns(now), ns(cost)), accepted - now);
   }
}
}

int main()
{
   byHand();
   for (unsigned seed = 0; seed < 2000; ++seed)
      random(seed);
   std::puts("ok");
}
