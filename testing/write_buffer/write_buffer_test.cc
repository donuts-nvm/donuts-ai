// WriteBuffer alone, with waits worked out by hand.
#include "write_buffer.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

namespace
{
SubsecondTime ns(const UInt64 value) { return SubsecondTime::NS(value); }

void expect(const char* what, const int line, const SubsecondTime actual, const UInt64 expected_ns)
{
   if (actual == ns(expected_ns))
      return;
   std::printf("line %d: %s is %lu fs, expected %lu ns\n", line, what, static_cast<unsigned long>(actual.getFS()),
               static_cast<unsigned long>(expected_ns));
   std::exit(1);
}
#define EXPECT(call, expected_ns) expect(#call, __LINE__, call, expected_ns)

#define CHECK(condition, ...)                                                                                          \
   do                                                                                                                  \
   {                                                                                                                   \
      if (!(condition))                                                                                                \
      {                                                                                                                \
         std::printf("line %d: ", __LINE__);                                                                           \
         std::printf(__VA_ARGS__);                                                                                     \
         std::printf("\n");                                                                                            \
         std::exit(1);                                                                                                 \
      }                                                                                                                \
   } while (false)

// The same rules as WriteBuffer, over every entry ever made and with no shortcut
struct Reference
{
   struct Entry
   {
      UInt64 start, end;// start: when the sender arrived, even if it then waits
      bool answered;
   };
   struct Waiter
   {
      UInt64 since, answer;
   };
   UInt32 num_entries;
   std::vector<Entry> entries{};
   std::vector<Waiter> waiters{};
   size_t first_unanswered = 0;
   UInt64 answers = 0, total = 0, full = 0;

   std::vector<UInt64> ends(const UInt64 now) const
   {
      std::vector<UInt64> result;
      for (const auto& e: entries)
         if (e.answered && e.start <= now && e.end > now)
            result.push_back(e.end);
      std::ranges::sort(result);
      return result;
   }
   UInt64 write(const UInt64 now, const UInt64 service)
   {
      if (num_entries == 0)
      {
         total += service;
         return service;
      }
      UInt64 accepted = now;
      if (const auto taken = ends(now); taken.size() >= num_entries)
      {
         ++full;
         accepted = taken[taken.size() - num_entries];
         total += accepted - now;
      }
      UInt64 start = accepted;
      for (const auto& e: entries)
         if (e.start <= now)
            start = std::max(start, e.end);
      entries.push_back({ now, start + service, true });
      return accepted - now;
   }
   UInt64 reserve(const UInt64 now, const bool waits)
   {
      UInt64 unanswered = 0, pending = 0;
      for (size_t i = first_unanswered; i < entries.size(); ++i)
      {
         ++unanswered;
         pending += entries[i].start <= now;
      }
      const auto taken  = ends(now);
      const UInt64 used = taken.size() + pending;
      UInt64 wait       = 0;
      if (waits && (num_entries == 0 || used >= num_entries))
      {
         if (num_entries != 0)
            ++full;
         if (num_entries == 0 || pending >= num_entries)
            waiters.push_back({ now, answers + unanswered + 1 - num_entries });
         else
            total += wait = taken[used - num_entries] - now;
      }
      entries.push_back({ now, 0, false });
      return wait;
   }
   UInt64 complete(const UInt64 time)
   {
      if (first_unanswered < entries.size())
      {
         entries[first_unanswered].answered = true;
         entries[first_unanswered++].end    = time;
      }
      if (++answers, waiters.empty() || waiters.front().answer > answers)
         return 0;
      if (time > waiters.front().since)
         total += time - waiters.front().since;
      waiters.erase(waiters.begin());
      return time;
   }
};

// Random operations, compared one by one with the reference. A sender goes on only after its wait, but up to
// `writers` of them overlap before the slowest holds the clock. Times come a little out of order.
// reserve() and complete() are only answered in order, as the memory does
UInt64 compare(const bool answered, const UInt32 writers, const UInt32 num_seeds, const UInt32 num_steps)
{
   UInt64 operations = 0;
   for (UInt32 seed = 0; seed < num_seeds; ++seed)
   {
      std::mt19937 random(seed);
      const UInt32 num_entries = random() % 9;
      WriteBuffer real(num_entries);
      Reference reference{ num_entries };
      UInt64 clock = 1000, held = 0, answered_at = 0, open = 0;
      for (UInt32 step = 0; step < num_steps; ++step, ++operations)
      {
         clock += random() % 30;
         const UInt64 now = clock - random() % 40;
         UInt64 got = 0, want = 0, wait = 0;
         if (!answered)
         {
            const UInt64 service = 1 + random() % 100;
            got  = real.write(ns(now), ns(service)).getNS();
            want = reference.write(now, service);
            wait = got;
         }
         else if (open && random() % 2)
         {
            answered_at = std::max(answered_at, now) + random() % 50;
            --open;
            got  = real.complete(ns(answered_at)).getNS();
            want = reference.complete(answered_at);
         }
         else
         {
            const bool waits = random() % 4;
            ++open;
            got  = real.reserve(ns(now), waits).getNS();
            want = reference.reserve(now, waits);
            wait = got;
         }
         held = std::max(held, now + wait);
         if (step % writers == 0)
            clock = std::max(clock, held);
         CHECK(got == want && real.getStatistics().total_wait.getNS() == reference.total &&
                  real.getStatistics().full == reference.full,
               "answered %d, writers %u, seed %u, step %u, %u entries: %lu, expected %lu (total %lu/%lu)", answered,
               writers, seed, step, num_entries, got, want, real.getStatistics().total_wait.getNS(), reference.total);
      }
   }
   return operations;
}

// One write after the other, each only after the previous wait, faster than the level below serves them: once
// the buffer is full, one write leaves every service time
void sequential()
{
   for (const UInt32 num_entries: { 1U, 2U, 8U, 64U, 65535U })
   {
      WriteBuffer buffer(num_entries);
      const UInt64 writes = num_entries + 1000, service = 100;
      UInt64 now = 0;
      for (UInt64 i = 0; i < writes; ++i)
         now += buffer.write(ns(now), ns(service)).getNS();
      CHECK(now == (writes - num_entries) * service, "%u entries: ended at %lu", num_entries, now);
      CHECK(buffer.getStatistics().full == writes - num_entries, "%u entries: %lu full", num_entries,
            buffer.getStatistics().full);
      // Far enough apart, nobody waits and nothing is left
      WriteBuffer idle(num_entries);
      for (UInt64 i = 0; i < 1000; ++i)
         EXPECT(idle.write(ns(i * 200), ns(service)), 0);
      CHECK(idle.getNumUsed(ns(999 * 200 + service)) == 0, "%u entries: not empty", num_entries);
   }
}

// Many writes at the same instant: with num_entries places and one served at a time, the i-th (from 0) enters
// when i - num_entries + 1 writes have left
void burstServed()
{
   for (const UInt32 num_entries: { 1U, 8U, 16U, 64U })
   {
      WriteBuffer buffer(num_entries);
      for (UInt64 i = 0; i < 20000; ++i)
         EXPECT(buffer.write(ns(0), ns(10)), i < num_entries ? 0 : (i - num_entries + 1) * 10);
      // All have arrived; after the first one leaves, one fewer
      CHECK(buffer.getNumUsed(ns(0)) == 20000, "%u entries: %u not left", num_entries, buffer.getNumUsed(ns(0)));
      CHECK(buffer.getNumUsed(ns(10)) == 19999, "%u entries: %u not left", num_entries, buffer.getNumUsed(ns(10)));
      CHECK(buffer.getNumUsed(ns(200000)) == 0, "%u entries: not empty at the end", num_entries);
   }
}

// The burst of a commit at its real size: the answers come one every 10 ns, and the last write has its place at
// the answer num_entries before it
void burstAnswered()
{
   for (const UInt32 num_entries: { 0U, 1U, 64U })
   {
      constexpr UInt64 WRITES = 100000;
      WriteBuffer buffer(num_entries);
      for (UInt64 i = 0; i < WRITES; ++i)
         EXPECT(buffer.reserve(ns(0)), 0);
      UInt64 until = 0;
      for (UInt64 i = 1; i <= WRITES; ++i)
         until = std::max(until, buffer.complete(ns(i * 10)).getNS());
      CHECK(until == (WRITES - num_entries) * 10, "%u entries: the sender goes on at %lu", num_entries, until);
      // Right after it, a write finds the buffer full until the next answer of the burst
      if (num_entries != 0)
         EXPECT(buffer.reserve(ns(until)), 10);
      // And long after, the buffer is empty again
      EXPECT(buffer.reserve(ns(WRITES * 20)), 0);
   }
}
}

// An independent model: a queue of num_entries places and one server, with arrivals in order of time. The write i
// enters when it arrives or when the write i - num_entries leaves, and is served after the write i - 1. Bursts of
// the same instant, idle times and services of different lengths
UInt64 compareWithQueue()
{
   UInt64 writes = 0;
   for (UInt32 seed = 0; seed < 3000; ++seed)
   {
      std::mt19937 random(seed);
      const UInt32 num_entries = 1 + random() % 64;
      const UInt32 burstiness  = 1 + random() % 100;// writes that arrive together, on average
      WriteBuffer served(num_entries), answered(num_entries);
      std::vector<UInt64> ends, arrivals, answers;
      UInt64 now = 0, total = 0;
      for (UInt32 i = 0; i < 1000; ++i, ++writes)
      {
         if (random() % burstiness == 0)
            now += random() % 2000;
         const UInt64 accepted = i < num_entries ? now : std::max(now, ends[i - num_entries]);
         const UInt64 end      = std::max(accepted, ends.empty() ? 0 : ends.back()) + 1 + random() % 100;
         const UInt64 got      = served.write(ns(now), ns(end - std::max(accepted, ends.empty() ? 0 : ends.back()))).getNS();
         CHECK(got == accepted - now, "seed %u, write %u, %u entries: waits %lu, expected %lu", seed, i, num_entries,
               got, accepted - now);
         total += accepted - now;
         ends.push_back(end);
         arrivals.push_back(now);
         answers.push_back(end);
      }
      CHECK(served.getStatistics().total_wait.getNS() == total, "seed %u: total", seed);

      // The same arrivals, answered at the same ends. The answers are processed as soon as they are known, which
      // is before (batch 1) or long after (batch 1000) the next writes
      const UInt32 lag = 1 + random() % 1000;
      UInt64 answered_total = 0;
      std::vector<UInt64> until(arrivals.size(), 0);
      size_t next_answer = 0;
      const auto answer = [&](const size_t i) {
         const UInt64 released = answered.complete(ns(answers[i])).getNS();
         if (released)
            until[i + num_entries] = released;// the answer i frees the place of the write i + num_entries
      };
      for (size_t i = 0; i < arrivals.size(); ++i)
      {
         while (next_answer + lag < i)
            answer(next_answer++);
         const UInt64 wait = answered.reserve(ns(arrivals[i])).getNS();
         if (wait)
            until[i] = arrivals[i] + wait;
      }
      while (next_answer < arrivals.size())
         answer(next_answer++);
      for (size_t i = 0; i < arrivals.size(); ++i)
      {
         const UInt64 expected = i < num_entries ? arrivals[i] : std::max(arrivals[i], answers[i - num_entries]);
         CHECK(std::max(until[i], arrivals[i]) == expected, "seed %u, write %zu, %u entries, lag %u: goes on at %lu, expected %lu",
               seed, i, num_entries, lag, std::max(until[i], arrivals[i]), expected);
         answered_total += expected - arrivals[i];
      }
      CHECK(answered.getStatistics().total_wait.getNS() == answered_total, "seed %u: total answered %lu, expected %lu",
            seed, answered.getStatistics().total_wait.getNS(), answered_total);
   }
   return writes;
}

int main()
{
   // No buffer: the sender waits for each write
   WriteBuffer none(0);
   EXPECT(none.write(ns(0), ns(10)), 10);
   EXPECT(none.write(ns(0), ns(10)), 10);
   EXPECT(none.getStatistics().total_wait, 20);

   // Two entries, 100 ns each, one at a time: done at 100, 200, 300, 400
   WriteBuffer two(2);
   EXPECT(two.write(ns(0), ns(100)), 0);
   EXPECT(two.write(ns(0), ns(100)), 0);
   EXPECT(two.write(ns(10), ns(100)), 90);// until the first one ends
   EXPECT(two.write(ns(150), ns(100)), 50);// entries end at 200 and 300
   EXPECT(two.write(ns(1000), ns(100)), 0);
   EXPECT(two.getStatistics().total_wait, 140);

   // With answers. The first two find a place
   WriteBuffer asked(2);
   EXPECT(asked.reserve(ns(0)), 0);
   EXPECT(asked.reserve(ns(0)), 0);
   EXPECT(asked.reserve(ns(0)), 0);// full, and nobody knows until when
   EXPECT(asked.complete(ns(100)), 100);// so this answer says it
   EXPECT(asked.complete(ns(200)), 0);
   EXPECT(asked.complete(ns(300)), 0);
   EXPECT(asked.reserve(ns(50)), 150);// ends at 100, 200 and 300: a place after the second
   EXPECT(asked.complete(ns(400)), 0);
   EXPECT(asked.reserve(ns(1000)), 0);

   // No buffer, with answers: every sender waits for its own
   WriteBuffer unbuffered(0);
   EXPECT(unbuffered.reserve(ns(0)), 0);
   EXPECT(unbuffered.complete(ns(70)), 70);

   // Accesses come out of order: a write does not find the entries that are only taken later
   WriteBuffer late(1);
   EXPECT(late.write(ns(1000), ns(100)), 0);
   EXPECT(late.write(ns(0), ns(100)), 0);
   EXPECT(late.write(ns(50), ns(100)), 50);
   WriteBuffer late_asked(1);
   EXPECT(late_asked.reserve(ns(1000)), 0);
   EXPECT(late_asked.complete(ns(1100)), 0);
   EXPECT(late_asked.reserve(ns(0)), 0);

   // Far more writes without an answer than entries, as in the burst of a commit. The answers come at 1, 2, ...
   // 1000 ns: the first 998 free a place for a sender that waits, which waited 1 + 2 + ... + 998 ns in all
   WriteBuffer burst(2);
   for (UInt32 i = 0; i < 1000; ++i)
      EXPECT(burst.reserve(ns(0)), 0);
   for (UInt64 i = 1; i <= 1000; ++i)
      EXPECT(burst.complete(ns(i)), i <= 998 ? i : 0);
   EXPECT(burst.getStatistics().total_wait, 998 * 999 / 2);
   // At 500 ns, a place is free when the 999th write is answered
   EXPECT(burst.reserve(ns(500)), 499);

   // Writes that do not wait (the paced ones of a commit) may take more places than there are. A sender that
   // waits then needs as many answers as writes beyond the capacity: here the third
   WriteBuffer over(2);
   for (UInt32 i = 0; i < 4; ++i)
      EXPECT(over.reserve(ns(0), false), 0);
   EXPECT(over.reserve(ns(0)), 0);
   EXPECT(over.complete(ns(10)), 0);
   EXPECT(over.complete(ns(20)), 0);
   EXPECT(over.complete(ns(30)), 30);
   EXPECT(over.getStatistics().total_wait, 30);

   sequential();
   burstServed();
   burstAnswered();

   UInt64 operations = 0;
   for (const UInt32 writers: { 1U, 8U, 32U, 200U, 2000U })
   {
      operations += compare(false, writers, 200, 3000);
      operations += compare(true, writers, 200, 3000);
   }
   std::printf("%lu writes equal to the independent queue model\n", compareWithQueue());

   // The cost of a write does not grow with the number of writes made
   const auto started = std::chrono::steady_clock::now();
   WriteBuffer busy(64);
   for (UInt64 i = 0, now = 0; i < 2000000; ++i)
      now += busy.write(ns(now), ns(10)).getNS() + 1;
   const auto per_write = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - started).count() / 2e6;
   std::printf("%lu random operations equal to the reference; %.0f ns of the host per write with a full buffer\n",
               operations, per_write);

   std::puts("ok");
}
