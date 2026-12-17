#pragma once

#include "fixed_types.h"
#include "subsecond_time.h"

#include <vector>

namespace donuts
{

// The row buffer of the log bank, and when the bank is busy (thesis, subsec:DonutsCusto and
// subsec:DonutsOrdem; Kruger et al., https://doi.org/10.1002/cpe.7574, sections 4.4 and 5).
//
// Appending a record to the open row costs nothing. Closing the row, which writes its records to the
// cells, keeps the bank busy for flush_latency. It is closed when full, at a commit (CKP) and before a
// write replaces in the cells a value whose record is still in it. There is a single bank, without rows.
//
// Requests may come out of order in simulated time: one that is earlier than the busy period does not
// wait for it.
class LogRowBuffer
{
public:
   struct Parameters
   {
      UInt32 capacity;// records
      SubsecondTime flush_latency;
   };

   struct Statistics
   {
      UInt64 records            = 0;
      UInt64 flushes_full       = 0;
      UInt64 flushes_checkpoint = 0;
      UInt64 flushes_order      = 0;
      UInt64 flushes_switch     = 0;// records of another log region arrived
   };

   explicit LogRowBuffer(const Parameters& parameters);

   // Outside the region of interest the records are made, but take no time
   void setTimed(const bool timed) { m_timed = timed; }

   // How long a request that needs the log bank and arrives now waits for it
   [[nodiscard]] SubsecondTime getBusyDelay(SubsecondTime now) const;

   // The value of this address, ready at this time, enters the row buffer. region: of the log, one per
   // epoch; the row of one region is closed when a record of another arrives
   void append(IntPtr address, SubsecondTime now, UInt64 region = 0);

   // Closes the row for a reason that the caller counts. Returns when all the records are in the cells
   SubsecondTime close(SubsecondTime now);

   // Whether some record is not in the cells, how many times the row was closed and until when the bank is busy
   [[nodiscard]] bool hasPending() const { return !m_open.empty(); }
   [[nodiscard]] UInt64 getNumFlushes() const { return m_num_flushes; }
   [[nodiscard]] SubsecondTime getBusyUntil() const { return m_busy_until; }

   // Closes the row. Returns when all the records made until now are in the cells
   SubsecondTime checkpoint(SubsecondTime now);

   // A write to this address arrives. Returns the time before which it cannot reach the cells: zero if
   // no record of it waits for the row to be closed
   SubsecondTime order(IntPtr address, SubsecondTime now);

   // The addresses of the members are stable, for the statistics manager
   [[nodiscard]] Statistics& getStatistics() { return m_statistics; }

private:
   const Parameters m_parameters;
   std::vector<IntPtr> m_open;   // records in the row buffer
   std::vector<IntPtr> m_closing;// records of the latest flush
   SubsecondTime m_busy_from;    // latest period in which the bank was busy
   SubsecondTime m_busy_until;
   UInt64 m_region      = 0;// of the records in the row buffer
   UInt64 m_num_flushes = 0;
   bool m_timed = true;
   Statistics m_statistics;

   void flush(SubsecondTime now);
};

}// namespace donuts
