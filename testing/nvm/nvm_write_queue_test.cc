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

// What a read waits, by read_priority. 5 entries, one write of 100 ns at a time, 10 writes at 0: they are done
// at 100, 200, ... 1000, the last one finds a place at 500, and more than 80% of the queue is more than 4 writes
void readPriority()
{
   const auto fill = [](const ReadPriority priority) {
      NvmWriteQueue queue({ .num_entries = 5, .parallel_writes = 1, .merging = false, .enqueue_latency = ns(0),
                            .read_priority = priority, .read_priority_threshold = 0.8 });
      for (UInt64 i = 0; i < 10; ++i)
         queue.write(i * 64, ns(0), ns(100));
      return queue;
   };
   auto none = fill(ReadPriority::NONE);// until all the writes have a place
   EXPECT(none.read(ns(10)), 490);
   EXPECT(none.read(ns(550)), 0);
   auto threshold = fill(ReadPriority::THRESHOLD);// until 4 writes are left
   EXPECT(threshold.read(ns(10)), 590);
   EXPECT(threshold.read(ns(550)), 50);
   EXPECT(threshold.read(ns(650)), 0);
   auto one = fill(ReadPriority::ONE_WRITE);// until the next write is done
   EXPECT(one.read(ns(10)), 90);
   EXPECT(one.read(ns(250)), 50);
   EXPECT(one.read(ns(550)), 50);
   EXPECT(one.read(ns(650)), 0);
   EXPECT(one.getStatistics().total_read_delay, 190);
   auto always = fill(ReadPriority::ALWAYS);
   EXPECT(always.read(ns(10)), 0);
   // Without a backlog nobody waits, except above the threshold
   NvmWriteQueue idle({ .num_entries = 5, .parallel_writes = 1, .merging = false, .enqueue_latency = ns(0),
                        .read_priority = ReadPriority::THRESHOLD, .read_priority_threshold = 0.8 });
   for (UInt64 i = 0; i < 4; ++i)
      idle.write(i * 64, ns(0), ns(100));
   EXPECT(idle.read(ns(10)), 0);
   idle.write(256, ns(20), ns(100));
   EXPECT(idle.read(ns(30)), 70);
   EXPECT(idle.read(ns(15)), 0);// before the fifth write arrived
}

// With reorder, a write only goes to the memory when a writer is free for it, and those to an open row go first
void reorder()
{
   NvmWriteQueue queue({ .num_entries = 4, .parallel_writes = 1, .merging = false, .enqueue_latency = ns(0), .reorder = true });
   IntPtr open_row = 0;// the row of an address is address / 1000
   queue.setRowOpen([&](const IntPtr address) { return address / 1000 == open_row; });
   std::vector<IntPtr> issued;
   std::vector<SubsecondTime> done;
   const auto write = [&](const IntPtr address, const UInt64 now) {
      return queue.write(
         address, ns(now),
         [&, address](SubsecondTime) {
            issued.push_back(address);
            open_row = address / 1000;
            return ns(100);
         },
         SubsecondTime::Zero(), [&](const SubsecondTime completion) { done.push_back(completion); });
   };
   EXPECT(write(1000, 0), 0);
   EXPECT(write(2000, 10), 0);
   EXPECT(write(1001, 20), 0);
   EXPECT(queue.read(ns(50)), 0);
   if (issued != std::vector<IntPtr>{ 1000 })
      std::exit((std::puts("a write started before a writer was free"), 1));
   EXPECT(queue.read(ns(150)), 0);// the writer was free at 100: the write to the open row goes first
   if (issued != std::vector<IntPtr>{ 1000, 1001 })
      std::exit((std::puts("the write to the open row did not go first"), 1));
   EXPECT(queue.flush(), 300);
   if (issued != std::vector<IntPtr>{ 1000, 1001, 2000 } || done != std::vector<SubsecondTime>{ ns(100), ns(200), ns(300) })
      std::exit((std::puts("wrong order or completions"), 1));

   // Full: 4 writes at 1000, one at a time; the fifth enters when the first is done
   for (IntPtr address: { 3000, 3001, 3002, 3003 })
      EXPECT(write(address, 1000), 0);
   EXPECT(write(3004, 1000), 100);
   EXPECT(queue.read(ns(1050)), 50);
   EXPECT(queue.flush(), 1500);

   // THRESHOLD: more than 2 of 4 entries taken make a read wait until 2 are left
   NvmWriteQueue busy({ .num_entries = 4, .parallel_writes = 1, .merging = false, .enqueue_latency = ns(0),
                        .read_priority = ReadPriority::THRESHOLD, .read_priority_threshold = 0.5, .reorder = true });
   for (UInt64 i = 0; i < 4; ++i)
      busy.write(i * 64, ns(0), ns(100));
   EXPECT(busy.read(ns(10)), 190);// done at 100 and 200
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
   readPriority();
   reorder();
   for (unsigned seed = 0; seed < 2000; ++seed)
      random(seed);
   std::puts("ok");
}
