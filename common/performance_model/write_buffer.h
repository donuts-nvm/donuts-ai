#pragma once

#include "fixed_types.h"
#include "subsecond_time.h"

#include <deque>

// The write buffer between a level of the hierarchy and the one below it (perf_model/<cache>/write_buffer):
// the blocks that leave the level wait here while the level below takes them. Only time is modelled: the
// coherence states change as without it.
//
// The sender waits for nothing while there is a free entry. An entry is free again when the level below has
// the block. With no entries, the sender itself waits for that.
//
// Those that wait for a place form a queue: a write finds ahead of it all that arrived up to its time and have
// not left. Writes come out of order in simulated time (https://snipersim.org/w/Causality): one that arrives
// later does not delay one that is made before it.
class WriteBuffer
{
public:
   struct Statistics
   {
      UInt64 writes            = 0;
      UInt64 full              = 0;// writes that found no free entry
      SubsecondTime total_wait = SubsecondTime::Zero();
   };

   explicit WriteBuffer(UInt32 num_entries);

   // A write that the level below serves in service_time, one at a time and in order. Returns what the
   // sender waits
   SubsecondTime write(SubsecondTime now, SubsecondTime service_time);

   // For a level below that answers later. Returns what the sender waits, if the answers that are already
   // there tell it. waits = false: the sender goes on in any case, and nothing is added to the statistics of waiting
   SubsecondTime reserve(SubsecondTime now, bool waits = true);
   // The answer to the oldest reserve() without one: the entry is free at this time. Returns until when a
   // sender that found the buffer full, and could not tell how long, has to wait; else zero
   SubsecondTime complete(SubsecondTime time);

   [[nodiscard]] UInt32 getNumEntries() const { return m_num_entries; }
   // The writes that arrived up to this time and have not left: those in the entries and those waiting for one
   [[nodiscard]] UInt32 getNumUsed(SubsecondTime now) const;
   // The addresses of the members are stable, for the statistics manager
   [[nodiscard]] Statistics& getStatistics() { return m_statistics; }

private:
   struct Entry
   {
      SubsecondTime arrival;// of the sender, which may still have to wait for a place
      SubsecondTime end;
   };

   struct Waiter
   {
      SubsecondTime since;
      UInt64 answer;// the number, from 1, of the answer that frees its place
   };

   const UInt32 m_num_entries;
   std::deque<Entry> m_entries;        // those whose end is known, by their end
   std::deque<SubsecondTime> m_pending;// the arrival of each reserve() without an answer, all of them, in order
   // Of the senders that will learn how long they wait, in order
   std::deque<Waiter> m_waiting;
   UInt64 m_num_answers = 0;
   SubsecondTime m_latest_arrival = SubsecondTime::Zero();
   Statistics m_statistics;

   void add(SubsecondTime arrival, SubsecondTime end);
   // Of the entries taken at this time whose end is known, the n-th latest end; zero if there are fewer
   [[nodiscard]] SubsecondTime getLatestEnd(SubsecondTime now, size_t n) const;
   // The entries taken at this time that wait for an answer, counted up to the limit
   [[nodiscard]] size_t getNumPending(SubsecondTime now, size_t limit) const;
};
