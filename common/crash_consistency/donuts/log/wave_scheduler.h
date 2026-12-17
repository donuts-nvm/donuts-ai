#pragma once

#include "log_row_buffer.h"
#include "wave_planner.h"

#include <algorithm>
#include <deque>
#include <vector>

namespace donuts
{

// The banks of the NVM, each with one open row, as the WaveScheduler sees them
class RowMemory
{
public:
   virtual ~RowMemory() = default;

   [[nodiscard]] virtual RowAddress locate(IntPtr address) const = 0;
   [[nodiscard]] virtual UInt32 getNumBanks() const = 0;
   // Writes the block in the row buffer of its bank, which may first have to close another row. Returns
   // when the block is there
   virtual SubsecondTime write(IntPtr address, SubsecondTime now) = 0;
   // Writes the modified rows to the cells. Returns when they are there
   virtual SubsecondTime closeRows(SubsecondTime now) = 0;
};

// Logging-on-Write in waves (thesis, subsubsec:DonutsOndas). The writes of an epoch wait here and go to
// the row buffers of the banks in waves of at most one row per bank. The old values gather in the row
// buffer of the log, which is closed only when the next write needs another row in a bank whose open row
// has records in it, when it is full, when a read needs that other row, and at the end of the epoch. So
// the records are in the cells before any row that they protect is closed.
//
// Nothing happens by itself: advance() does what would have been done until then.
class WaveScheduler
{
public:
   struct Statistics
   {
      UInt64 writes           = 0;
      UInt64 waves            = 0;
      UInt64 flushes_conflict = 0;// the next wave needed another row
      UInt64 flushes_read     = 0;// a read needed another row
      UInt64 flushes_end      = 0;// end of the epoch
      UInt64 full             = 0;// writes that found the write buffer full
   };

   // capacity: writes that wait in the write buffer
   WaveScheduler(RowMemory& memory, LogRowBuffer& log, UInt32 capacity);

   // A write of the epoch whose records go to this log region. Returns how long its sender waits, which
   // is until the buffer has room
   SubsecondTime write(IntPtr address, SubsecondTime now, UInt64 region);

   // A read arrives. Returns how long it waits for the log to be closed before it can open its row
   SubsecondTime read(IntPtr address, SubsecondTime now);

   // All the writes of the epoch have arrived
   void endEpoch(const SubsecondTime now)
   {
      m_ending = true;
      if (m_waiting.empty())
         m_next = std::max(m_next, now);
   }

   // Issues the waves whose turn comes until now, and, after the end of the epoch, closes the log and the rows
   void advance(SubsecondTime now);

   // Does all that is left. Returns when the epoch is in the cells
   SubsecondTime drain(SubsecondTime now);

   [[nodiscard]] Statistics& getStatistics() { return m_statistics; }

private:
   struct Write
   {
      IntPtr address;
      UInt64 region;
      SubsecondTime arrival;
   };

   RowMemory& m_memory;
   LogRowBuffer& m_log;
   const UInt32 m_capacity;
   std::deque<Write> m_waiting;
   std::vector<bool> m_pending;// by bank: its open row has records in the log row buffer
   std::vector<bool> m_closing;// by bank: its open row has records in the latest flush
   std::vector<UInt64> m_rows; // of those banks
   UInt64 m_seen_flushes = 0;
   bool m_ending         = false;
   SubsecondTime m_next;     // when the next wave can start
   SubsecondTime m_last_done;// when the latest write of an ended epoch was in the cells
   Statistics m_statistics;

   // Writes the next wave, or closes the log if it needs other rows. Returns whether it wrote
   bool issueWave();
   // Closes the log and the rows
   void finishEpoch();
   // The rows of the banks have no pending record once the log row buffer was closed
   void updatePending();
};

}// namespace donuts
