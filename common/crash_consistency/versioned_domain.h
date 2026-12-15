#pragma once

#include "fixed_types.h"

#include <atomic>
#include <deque>
#include <mutex>
#include <vector>

// The epochs of a group of cores: the whole system, a few cores or a single one.
//
// Epochs are numbered from 1. One is executing; the committed ones stay pending until their data
// are in the NVM, in any number, and persist in order. All methods may be called by any thread.
//
// Domains are independent unless the mechanism relates them, in one of two ways:
//  - observe() makes the epoch numbers a Lamport clock, so equal numbers form a consistent state;
//  - depend() orders the persistence of single epochs and leaves the numbers unrelated.
class VersionedDomain
{
public:
   VersionedDomain() = default;

   VersionedDomain(const VersionedDomain&)            = delete;
   VersionedDomain& operator=(const VersionedDomain&) = delete;

   [[nodiscard]] UInt64 getCurrentEID() const { return m_current_eid.load(std::memory_order_acquire); }

   // Every epoch up to this one is persisted; 0 if none is
   [[nodiscard]] UInt64 getPersistedEID() const { return m_persisted_eid.load(std::memory_order_acquire); }

   // Number of committed epochs not persisted yet
   [[nodiscard]] UInt64 getNumPending() const;

   // A commit is beginCommit() or beginObserve(), then advance() and announceCommit() until
   // endCommit() returns true. The epoch changes in advance(). Only one commit is in progress at a time.

   // False if a commit is in progress or the current epoch is not expected_eid (0: any)
   [[nodiscard]] bool beginCommit(UInt64 expected_eid);

   // True if the current epoch has to be committed to reach remote_eid. If a commit is already in
   // progress, it takes the domain to remote_eid
   [[nodiscard]] bool beginObserve(UInt64 remote_eid);

   [[nodiscard]] bool isCommitting() const;

   void advance();

   // The epoch ended by advance() can be persisted from now on
   void announceCommit();

   [[nodiscard]] bool endCommit();

   // The current epoch cannot persist before epoch eid of source, which must be already committed.
   // The dependence thus always points to an earlier commit and cannot form a cycle
   void depend(const VersionedDomain& source, UInt64 eid);

   // True if no dependence prevents the epochs up to eid from being persisted
   [[nodiscard]] bool isPersistable(UInt64 eid) const;

   // The epochs up to eid, already committed, are persisted. If this returns true, the caller marks them
   // by calling persistNext() until it returns 0; otherwise another thread is doing it
   [[nodiscard]] bool beginPersist(UInt64 eid);

   // Marks the oldest pending epoch as persisted and returns its number, or 0 if there are no more
   [[nodiscard]] UInt64 persistNext();

private:
   struct Dependence
   {
      const VersionedDomain* source;
      UInt64 eid;
   };

   struct PendingEpoch
   {
      UInt64 eid;
      std::vector<Dependence> dependences;
   };

   std::atomic<UInt64> m_current_eid{ 1 };
   std::atomic<UInt64> m_persisted_eid{ 0 };

   mutable std::mutex m_mutex;               // protects the members below and the writes to the ones above
   UInt64 m_observed_eid{ 0 };               // latest epoch seen in other domains
   UInt64 m_persist_eid{ 0 };                // latest epoch given to beginPersist()
   bool m_committing{ false };
   bool m_announced{ true };                 // whether the newest pending epoch can be persisted
   bool m_persisting{ false };
   std::deque<PendingEpoch> m_pending;       // from the oldest to the newest
   std::vector<Dependence> m_dependences;    // of the current epoch
};
