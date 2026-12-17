// The WaveScheduler and the LogRowBuffer, on banks that check the order of Logging-on-Write: a row with
// a record that is not in the cells of the log is never closed. Times worked out by hand.
#include "wave_scheduler.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <vector>

namespace
{
using donuts::LogRowBuffer;
using donuts::RowAddress;
using donuts::WaveScheduler;

SubsecondTime ns(const UInt64 value) { return SubsecondTime::NS(value); }

void expect(const bool ok, const char* what, const int line)
{
   if (ok)
      return;
   std::printf("line %d: expected %s\n", line, what);
   std::exit(1);
}
#define EXPECT(condition) expect(condition, #condition, __LINE__)

// Address = 1000 * bank + row. A write takes 10 ns, closing the rows 100 ns
struct Banks final : donuts::RowMemory
{
   std::map<UInt32, UInt64> open;
   std::set<UInt32> dirty;
   std::vector<IntPtr> writes;
   std::vector<SubsecondTime> times;

   RowAddress locate(const IntPtr address) const override
   {
      return { .bank = static_cast<UInt32>(address / 1000), .row = address % 1000 };
   }
   UInt32 getNumBanks() const override { return 4; }
   SubsecondTime write(const IntPtr address, const SubsecondTime now) override
   {
      const RowAddress at = locate(address);
      open[at.bank]       = at.row;
      dirty.insert(at.bank);
      writes.push_back(address);
      times.push_back(now);
      return now + ns(10);
   }
   SubsecondTime closeRows(const SubsecondTime now) override
   {
      if (dirty.empty())
         return now;
      dirty.clear();
      return now + ns(100);
   }
};

constexpr IntPtr A = 1, C = 2, B = 1005;// the example of the thesis: C in the bank of A, in another row

// Waves of A and B, and of C. One flush between them, with both records, and one at the end
void exampleOfTheThesis()
{
   Banks banks;
   LogRowBuffer log({ .capacity = 64, .flush_latency = ns(40) });
   WaveScheduler scheduler(banks, log, 32);
   const auto& statistics = scheduler.getStatistics();

   EXPECT(scheduler.write(A, ns(0), 1) == ns(0));
   EXPECT(scheduler.write(C, ns(0), 1) == ns(0));
   EXPECT(scheduler.write(B, ns(0), 1) == ns(0));
   EXPECT(banks.writes.empty());
   scheduler.endEpoch(ns(0));

   scheduler.advance(ns(0));
   EXPECT((banks.writes == std::vector<IntPtr>{ A, B }));
   EXPECT(log.getNumFlushes() == 0);

   scheduler.advance(ns(9));// the first wave is still being written
   EXPECT(banks.writes.size() == 2);
   scheduler.advance(ns(10));// closes the log, from 10 to 50
   EXPECT(statistics.flushes_conflict == 1);
   scheduler.advance(ns(50));
   EXPECT((banks.writes == std::vector<IntPtr>{ A, B, C }));
   EXPECT(banks.times.back() == ns(50));

   // C is written at 60, its record closed until 100 and the rows until 200
   EXPECT(scheduler.drain(ns(60)) == ns(200));
   EXPECT(statistics.waves == 2);
   EXPECT(statistics.flushes_end == 1);
   EXPECT(log.getStatistics().records == 3);
   EXPECT(banks.dirty.empty());
}

void readClosesTheLog()
{
   Banks banks;
   LogRowBuffer log({ .capacity = 64, .flush_latency = ns(40) });
   WaveScheduler scheduler(banks, log, 1);
   scheduler.write(A, ns(0), 1);
   EXPECT(scheduler.write(C, ns(0), 1) == ns(10));// the buffer was full: A is in the row buffer

   EXPECT(scheduler.read(A, ns(5)) == ns(0));   // the open row
   EXPECT(scheduler.read(1009, ns(5)) == ns(0));// a bank without records
   EXPECT(scheduler.read(C, ns(20)) == ns(40)); // another row of the bank of A
   EXPECT(scheduler.getStatistics().flushes_read == 1);
   EXPECT(scheduler.read(C, ns(200)) == ns(0));
}

// A full write buffer issues a wave, which the sender waits for
void fullBuffer()
{
   Banks banks;
   LogRowBuffer log({ .capacity = 64, .flush_latency = ns(40) });
   WaveScheduler scheduler(banks, log, 2);
   EXPECT(scheduler.write(A, ns(0), 1) == ns(0));
   EXPECT(scheduler.write(B, ns(0), 1) == ns(0));
   EXPECT(scheduler.write(C, ns(0), 1) == ns(10));
   EXPECT(scheduler.getStatistics().full == 1);
   EXPECT((banks.writes == std::vector<IntPtr>{ A, B }));
}

// An epoch that ends long after its last wave closes the rows then, not back when the wave ran
void lateEnd()
{
   Banks banks;
   LogRowBuffer log({ .capacity = 1, .flush_latency = ns(40) });
   WaveScheduler scheduler(banks, log, 1);
   scheduler.write(A, ns(0), 1);
   scheduler.write(C, ns(0), 1);// issues the wave of A, whose record fills the log: closed from 10 to 50
   scheduler.drain(ns(0));
   scheduler.write(A, ns(100), 2);
   scheduler.endEpoch(ns(100));
   scheduler.advance(ns(100));
   scheduler.endEpoch(ns(10000));
   EXPECT(scheduler.drain(ns(10000)) == ns(10100));
}

// The log row buffer is shared: records of another epoch close it, and then the banks have none pending
void anotherRegion()
{
   Banks banks;
   LogRowBuffer log({ .capacity = 64, .flush_latency = ns(40) });
   WaveScheduler scheduler(banks, log, 32);
   scheduler.write(A, ns(0), 1);
   scheduler.endEpoch(ns(0));
   scheduler.advance(ns(0));
   log.append(7, ns(15), 2);
   EXPECT(log.getStatistics().flushes_switch == 1);
   EXPECT(scheduler.read(C, ns(100)) == ns(0));
}
}

int main()
{
   exampleOfTheThesis();
   readClosesTheLog();
   fullBuffer();
   anotherRegion();
   lateEnd();
   std::printf("ok\n");
}
