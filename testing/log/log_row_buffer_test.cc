// LogRowBuffer alone, and the barrier that it puts on the writes of the NvmWriteQueue: delays worked
// out by hand.
#include "log_row_buffer.h"
#include "nvm_write_queue.h"

#include <cstdio>
#include <cstdlib>

namespace
{
SubsecondTime ns(const UInt64 value) { return SubsecondTime::NS(value); }

void expect(const char* what, const int line, const SubsecondTime actual, const UInt64 expected_ns)
{
   if (actual == ns(expected_ns))
      return;
   std::printf("line %d: %s is %lu fs, expected %lu ns\n", line, what,
               static_cast<unsigned long>(actual.getFS()), static_cast<unsigned long>(expected_ns));
   std::exit(1);
}
#define EXPECT(call, expected_ns) expect(#call, __LINE__, call, expected_ns)

void expectCount(const char* what, const int line, const UInt64 actual, const UInt64 expected)
{
   if (actual == expected)
      return;
   std::printf("line %d: %s is %lu, expected %lu\n", line, what, static_cast<unsigned long>(actual),
               static_cast<unsigned long>(expected));
   std::exit(1);
}
#define COUNT(value, expected) expectCount(#value, __LINE__, value, expected)

void fullAndCheckpoint()
{
   donuts::LogRowBuffer buffer({ .capacity = 4, .flush_latency = ns(40) });
   const auto& statistics = buffer.getStatistics();

   buffer.append(0, ns(0));
   buffer.append(64, ns(1));
   buffer.append(128, ns(2));
   EXPECT(buffer.getBusyDelay(ns(3)), 0);
   buffer.append(192, ns(10));// full: closed from 10 to 50
   COUNT(statistics.flushes_full, 1);
   EXPECT(buffer.getBusyDelay(ns(9)), 0);
   EXPECT(buffer.getBusyDelay(ns(10)), 40);
   EXPECT(buffer.getBusyDelay(ns(30)), 20);
   EXPECT(buffer.getBusyDelay(ns(50)), 0);
   EXPECT(buffer.order(0, ns(20)), 50);// its record is being written
   EXPECT(buffer.order(4096, ns(20)), 0);

   // A write to a block with a record still in the buffer closes it first
   buffer.append(256, ns(60));
   EXPECT(buffer.order(256, ns(70)), 110);
   COUNT(statistics.flushes_order, 1);
   EXPECT(buffer.getBusyDelay(ns(70)), 40);

   // A checkpoint with nothing pending waits for the flush in progress and adds none
   EXPECT(buffer.checkpoint(ns(80)), 110);
   COUNT(statistics.flushes_checkpoint, 0);
   buffer.append(320, ns(200));
   EXPECT(buffer.checkpoint(ns(200)), 240);
   COUNT(statistics.flushes_checkpoint, 1);
   EXPECT(buffer.checkpoint(ns(300)), 240);
   COUNT(statistics.flushes_checkpoint, 1);
   COUNT(statistics.records, 6);
}

void contiguousFlushes()
{
   donuts::LogRowBuffer buffer({ .capacity = 2, .flush_latency = ns(40) });
   buffer.append(0, ns(1000));
   buffer.append(64, ns(1000));// 1000 to 1040
   buffer.append(128, ns(1010));
   EXPECT(buffer.order(128, ns(1010)), 1080);// after the flush in progress
   EXPECT(buffer.getBusyDelay(ns(1000)), 80);
}

void oneRecordAndNoLatency()
{
   donuts::LogRowBuffer one({ .capacity = 1, .flush_latency = ns(40) });
   one.append(0, ns(0));
   one.append(64, ns(100));
   COUNT(one.getStatistics().flushes_full, 2);

   donuts::LogRowBuffer free({ .capacity = 1, .flush_latency = SubsecondTime::Zero() });
   free.append(0, ns(5));
   EXPECT(free.getBusyDelay(ns(5)), 0);
}

// Outside the region of interest the records and flushes are counted, but the bank is never busy
void untimed()
{
   donuts::LogRowBuffer buffer({ .capacity = 2, .flush_latency = ns(40) });
   buffer.setTimed(false);
   buffer.append(0, ns(1000));
   buffer.append(64, ns(1000));
   COUNT(buffer.getStatistics().records, 2);
   COUNT(buffer.getStatistics().flushes_full, 1);
   EXPECT(buffer.getBusyDelay(ns(1000)), 0);
   buffer.setTimed(true);
   buffer.append(128, ns(10));
   buffer.append(192, ns(10));// 10 to 50: nothing left over from before
   EXPECT(buffer.getBusyDelay(ns(10)), 40);
}

void writeBarrier()
{
   NvmWriteQueue queue({ .num_entries = 8, .parallel_writes = 1, .merging = false, .enqueue_latency = ns(0) });
   EXPECT(queue.write(0, ns(0), ns(500), ns(100)), 0);// accepted at once, in the cells from 100 to 600
   EXPECT(queue.getStatistics().total_barrier_delay, 100);
   EXPECT(queue.write(64, ns(10), ns(500)), 0);          // 600 to 1100
   EXPECT(queue.write(128, ns(10), ns(500), ns(200)), 0);// the memory is busy past the barrier anyway
   EXPECT(queue.getStatistics().total_barrier_delay, 100);

   // The barrier keeps the queue full
   NvmWriteQueue small({ .num_entries = 1, .parallel_writes = 1, .merging = false, .enqueue_latency = ns(0) });
   EXPECT(small.write(0, ns(0), ns(500), ns(1000)), 0);
   EXPECT(small.write(64, ns(10), ns(500)), 1490);
   EXPECT(small.read(ns(20)), 1480);
}
}

int main()
{
   fullAndCheckpoint();
   contiguousFlushes();
   oneRecordAndNoLatency();
   untimed();
   writeBarrier();
   return 0;
}
