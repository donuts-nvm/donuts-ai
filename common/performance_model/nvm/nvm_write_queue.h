#pragma once

#include "fixed_types.h"
#include "subsecond_time.h"

#include <algorithm>
#include <deque>
#include <functional>
#include <vector>

// How long a read is held back by the writes (perf_model/dram/write_queue/read_priority).
enum class ReadPriority
{
   NONE,     // one queue: until the writes that found the queue full have a place
   THRESHOLD,// while the queue holds more than read_priority_threshold of its entries, or writes wait for a place
   ONE_WRITE,// as THRESHOLD, but at most until the next write is done: reads and writes take turns
   ALWAYS    // never, as if the write in the way were cancelled at no cost
};

// Writes accepted by the memory controller and not yet in the cells of the NVM.
//
// A write leaves its sender as soon as it enters the queue, so the write latency of the memory
// costs nothing until the queue fills up. A write that finds it full waits for the oldest one to
// finish and, meanwhile, holds back every request that arrives at the controller, reads included unless
// they have priority (ReadPriority).
//
// Requests may come out of order in simulated time: one that is earlier than the last write is
// not charged for what that write found.
class NvmWriteQueue
{
public:
   struct Parameters
   {
      UInt32 num_entries;
      UInt32 parallel_writes;// writes that the memory does at the same time
      bool merging;          // a write replaces a waiting one to the same address
      SubsecondTime enqueue_latency;
      ReadPriority read_priority     = ReadPriority::NONE;
      double read_priority_threshold = 0.8;
      // A write goes to the memory when a writer is free for it, those to an open row first (setRowOpen),
      // and not when the queue accepts it
      bool reorder = false;
   };

   struct Statistics
   {
      UInt64 writes                   = 0;
      UInt64 merged                   = 0;
      UInt64 full                     = 0;// writes that found the queue full
      SubsecondTime total_write_delay = SubsecondTime::Zero();
      SubsecondTime total_read_delay  = SubsecondTime::Zero();
      // By which the barriers put off the start of the writes in the cells
      SubsecondTime total_barrier_delay = SubsecondTime::Zero();
   };

   using Cost = std::function<SubsecondTime(SubsecondTime start)>;
   using Done = std::function<void(SubsecondTime completion)>;

   explicit NvmWriteQueue(const Parameters& parameters);
   // Whether the row of this address is open in the memory, for reorder
   void setRowOpen(std::function<bool(IntPtr)> is_row_open) { m_is_row_open = std::move(is_row_open); }

   // Latency until the queue accepts a write that keeps the memory busy for write_cost. The write does
   // not reach the cells before not_before: nobody waits for that, but it keeps its entry meanwhile
   SubsecondTime write(IntPtr address, SubsecondTime now, SubsecondTime write_cost,
                       SubsecondTime not_before = SubsecondTime::Zero());

   // The same, when what the write keeps busy depends on when it starts: cost(start) is called once, unless
   // the write is merged. With reorder it is called later, so it may not keep references to the caller. done is
   // called when the completion of the write is known
   SubsecondTime write(IntPtr address, SubsecondTime now, Cost cost, SubsecondTime not_before = SubsecondTime::Zero(),
                       Done done = {});

   // With reorder: sends to the memory the writes whose turn came until now
   void advance(SubsecondTime now);
   // Sends all of them. Returns when the last one is done
   SubsecondTime flush();

   // When the queue accepts the last of the writes received until now: later than its arrival if it found the
   // queue full
   [[nodiscard]] SubsecondTime getLastAcceptance() const { return m_last; }

   // When the block of the last write() leaves the queue
   [[nodiscard]] SubsecondTime getLastCompletion() const { return m_last_completion; }

   // When the last of the writes accepted until now is done
   [[nodiscard]] SubsecondTime getCompletion() const { return *std::ranges::max_element(m_writers); }

   // How long a read that arrives now is held back
   SubsecondTime read(SubsecondTime now);

   // The addresses of the members are stable, for the statistics manager
   [[nodiscard]] Statistics& getStatistics() { return m_statistics; }

private:
   struct Entry
   {
      IntPtr address;
      SubsecondTime accepted;
      SubsecondTime start;
      SubsecondTime completion;
   };

   struct Pending
   {
      IntPtr address;
      SubsecondTime accepted;
      SubsecondTime not_before;
      Cost cost;
      Done done;
   };

   const Parameters m_parameters;
   std::function<bool(IntPtr)> m_is_row_open;
   std::vector<Pending> m_pending;// by acceptance, only with reorder
   std::vector<Entry> m_entries;        // by completion
   std::vector<SubsecondTime> m_writers;// when each becomes free
   SubsecondTime m_last;                // latest acceptance
   SubsecondTime m_last_completion;
   SubsecondTime m_blocked_from;        // latest period in which no request was accepted
   SubsecondTime m_blocked_until;
   std::deque<SubsecondTime> m_completions;// in order, only with ONE_WRITE: m_entries forgets the earlier ones
   Statistics m_statistics;

   [[nodiscard]] SubsecondTime getBlockedDelay(SubsecondTime now) const;
   void removeCompleted(SubsecondTime now);
   // The next write of a writer that is free at free_at; nothing is pending that could start before
   void issueOne();
   // Start of the next write to issue
   [[nodiscard]] SubsecondTime getNextStart() const;
   [[nodiscard]] size_t getNumTaken() const { return m_entries.size() + m_pending.size(); }
   [[nodiscard]] SubsecondTime getReadDelay(SubsecondTime now) const;
   // Until no write waits for a place and the queue is at the threshold
   [[nodiscard]] SubsecondTime getThresholdDelay(SubsecondTime now) const;
   void rememberCompletion(SubsecondTime accepted, SubsecondTime completion);
};
