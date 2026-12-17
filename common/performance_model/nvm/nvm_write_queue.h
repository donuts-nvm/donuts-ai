#pragma once

#include "fixed_types.h"
#include "subsecond_time.h"

#include <algorithm>
#include <functional>
#include <vector>

// Writes accepted by the memory controller and not yet in the cells of the NVM.
//
// A write leaves its sender as soon as it enters the queue, so the write latency of the memory
// costs nothing until the queue fills up. A write that finds it full waits for the oldest one to
// finish and, meanwhile, holds back every request that arrives at the controller, reads included.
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

   explicit NvmWriteQueue(const Parameters& parameters);

   // Latency until the queue accepts a write that keeps the memory busy for write_cost. The write does
   // not reach the cells before not_before: nobody waits for that, but it keeps its entry meanwhile
   SubsecondTime write(IntPtr address, SubsecondTime now, SubsecondTime write_cost,
                       SubsecondTime not_before = SubsecondTime::Zero());

   // The same, when what the write keeps busy depends on when it starts: cost(start) is called once, unless
   // the write is merged
   SubsecondTime write(IntPtr address, SubsecondTime now, const std::function<SubsecondTime(SubsecondTime)>& cost,
                       SubsecondTime not_before = SubsecondTime::Zero());

   // When the last of the writes accepted until now is done
   // When the block of the last write() leaves the queue
   [[nodiscard]] SubsecondTime getLastCompletion() const { return m_last_completion; }

   [[nodiscard]] SubsecondTime getCompletion() const { return *std::ranges::max_element(m_writers); }

   // How long a read that arrives now is held back
   SubsecondTime read(SubsecondTime now);

   // The addresses of the members are stable, for the statistics manager
   [[nodiscard]] Statistics& getStatistics() { return m_statistics; }

private:
   struct Entry
   {
      IntPtr address;
      SubsecondTime start;
      SubsecondTime completion;
   };

   const Parameters m_parameters;
   std::vector<Entry> m_entries;        // by completion
   std::vector<SubsecondTime> m_writers;// when each becomes free
   SubsecondTime m_last;                // latest acceptance
   SubsecondTime m_last_completion;
   SubsecondTime m_blocked_from;        // latest period in which no request was accepted
   SubsecondTime m_blocked_until;
   Statistics m_statistics;

   [[nodiscard]] SubsecondTime getBlockedDelay(SubsecondTime now) const;
   void removeCompleted(SubsecondTime now);
};
