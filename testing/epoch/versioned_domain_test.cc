// Tests of VersionedDomain without the simulator. Built and run by testing/test_epoch.py.
//   exhaustive  every sequence of operations up to a given length, against a reference model
//   random      long random sequences over more domains, against the same model
//   threads     concurrent operations; meant for -fsanitize=thread
//   speed       cost of the operations, in ns (informative)
#include "versioned_domain.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <thread>
#include <utility>

#define CHECK(cond)                                                                              \
   do                                                                                            \
      if (!(cond))                                                                               \
      {                                                                                          \
         fprintf(stderr, "%s:%d: CHECK failed: %s\n%s\n", __FILE__, __LINE__, #cond, trace().c_str()); \
         exit(1);                                                                                \
      }                                                                                          \
   while (0)

static std::string& trace()
{
   static std::string text;
   return text;
}

// As EpochCntlr does it. Returns the number of epochs committed
static int finish(VersionedDomain& domain)
{
   int n = 0;
   do
   {
      domain.advance();
      domain.announceCommit();
      ++n;
   } while (!domain.endCommit());
   return n;
}
static bool commit(VersionedDomain& domain, const UInt64 expected = 0)
{
   if (!domain.beginCommit(expected))
      return false;
   finish(domain);
   return true;
}
static void observe(VersionedDomain& domain, const UInt64 eid)
{
   if (domain.beginObserve(eid))
      finish(domain);
}
// Calls announce(epoch) for each epoch persisted
static void persist(VersionedDomain& domain, const UInt64 eid, auto&& announce)
{
   if (domain.beginPersist(eid))
      while (const auto persisted = domain.persistNext())
         announce(persisted);
}

// Reference model: deliberately naive. It keeps every epoch ever executed and derives the rest
struct Model
{
   struct Epoch
   {
      bool persisted = false;
      std::set<std::pair<int, UInt64>> after;// (domain, epoch) that must persist first
   };
   struct Domain
   {
      UInt64 current = 1;
      std::map<UInt64, Epoch> epochs;// committed ones
      std::set<std::pair<int, UInt64>> after;
   };
   std::vector<Domain> domains;

   void commit(const int d, const UInt64 next)
   {
      auto& domain = domains[d];
      domain.epochs[domain.current].after = std::exchange(domain.after, {});
      domain.current                      = next;
   }
   // Largest e such that every existing epoch up to e is persisted
   UInt64 persisted(const int d) const
   {
      for (const auto& [eid, epoch]: domains[d].epochs)
         if (!epoch.persisted)
            return eid - 1;
      return domains[d].current - 1;
   }
   UInt64 pending(const int d) const
   {
      return std::ranges::count_if(domains[d].epochs, [](const auto& e) { return !e.second.persisted; });
   }
   bool persistable(const int d, const UInt64 eid) const
   {
      for (const auto& [e, epoch]: domains[d].epochs)
         if (e <= eid && !epoch.persisted)
            for (const auto& [source, source_eid]: epoch.after)
               if (persisted(source) < source_eid)
                  return false;
      return true;
   }
};

struct Tester
{
   std::vector<std::unique_ptr<VersionedDomain>> real;
   Model model;
   UInt64 skipped = 0, blocked = 0, pending_max = 0;

   explicit Tester(const int num_domains)
   {
      model.domains.resize(num_domains);
      for (int i = 0; i < num_domains; ++i)
         real.push_back(std::make_unique<VersionedDomain>());
      check();
   }

   void check()
   {
      for (size_t d = 0; d < real.size(); ++d)
      {
         CHECK(real[d]->getCurrentEID() == model.domains[d].current);
         CHECK(real[d]->getPersistedEID() == model.persisted(d));
         CHECK(real[d]->getNumPending() == model.pending(d));
         CHECK(real[d]->getPersistedEID() < real[d]->getCurrentEID());
         for (UInt64 e = model.persisted(d); e < model.domains[d].current; ++e)
            CHECK(real[d]->isPersistable(e) == model.persistable(d, e));
         pending_max = std::max(pending_max, real[d]->getNumPending());
      }
   }

   void doCommit(const int d)
   {
      const auto eid = model.domains[d].current;
      CHECK(!commit(*real[d], eid + 1));// stale or future requests have no effect
      if (eid > 1)
         CHECK(!commit(*real[d], eid - 1));
      check();
      CHECK(commit(*real[d], eid % 2 ? eid : 0));
      model.commit(d, eid + 1);
   }
   void doObserve(const int d, const UInt64 remote)
   {
      observe(*real[d], remote);
      if (const auto eid = model.domains[d].current; remote > eid)
      {
         skipped += remote - eid - 1;
         model.commit(d, remote);
      }
   }
   void doDepend(const int d, const int source, const UInt64 eid)
   {
      real[d]->depend(*real[source], eid);
      model.domains[d].after.insert({ source, eid });
   }
   void doPersist(const int d, const UInt64 eid)
   {
      if (!real[d]->isPersistable(eid))
      {
         CHECK(!model.persistable(d, eid));
         ++blocked;
         return;
      }
      std::vector<UInt64> expected, got;
      for (auto& [e, epoch]: model.domains[d].epochs)
         if (e <= eid && !epoch.persisted)
         {
            epoch.persisted = true;
            expected.push_back(e);
         }
      persist(*real[d], eid, [&](const UInt64 e) { got.push_back(e); });
      CHECK(got == expected);// each epoch once, from the oldest to the newest
   }
};

// The operations that make sense in a state; every choice is explored
struct Op
{
   char kind;
   int domain, other;
   UInt64 eid;
};
static std::vector<Op> operations(const Tester& t)
{
   std::vector<Op> ops;
   const int n = t.real.size();
   for (int d = 0; d < n; ++d)
   {
      const auto current = t.model.domains[d].current;
      ops.push_back({ 'c', d, 0, 0 });
      for (UInt64 e = std::max<UInt64>(t.model.persisted(d), 1); e < current; ++e)
         ops.push_back({ 'p', d, 0, e });
      for (int s = 0; s < n; ++s)
         if (s != d)
         {
            ops.push_back({ 'o', d, s, t.model.domains[s].current });
            for (UInt64 e = 1; e < t.model.domains[s].current; ++e)
               ops.push_back({ 'd', d, s, e });
         }
      ops.push_back({ 'o', d, d, current + 3 });
   }
   return ops;
}
static void apply(Tester& t, const Op& op)
{
   char line[64];
   snprintf(line, sizeof line, " %c(%d,%d,%lu)", op.kind, op.domain, op.other, op.eid);
   trace() += line;
   switch (op.kind)
   {
      case 'c': t.doCommit(op.domain); break;
      case 'o': t.doObserve(op.domain, op.eid); break;
      case 'd': t.doDepend(op.domain, op.other, op.eid); break;
      case 'p': t.doPersist(op.domain, op.eid); break;
   }
   t.check();
}

static UInt64 sequences, steps;
static void explore(std::vector<Op>& prefix, const size_t depth)
{
   trace().clear();
   Tester t(2);
   for (const auto& op: prefix)
      apply(t, op);
   steps += prefix.size();
   ++sequences;
   if (prefix.size() == depth)
      return;
   for (const auto& op: operations(t))
   {
      prefix.push_back(op);
      explore(prefix, depth);
      prefix.pop_back();
   }
}

static void random(const int seeds)
{
   UInt64 skipped = 0, blocked = 0, pending = 0;
   for (int seed = 1; seed <= seeds; ++seed)
   {
      std::mt19937_64 rng(seed);
      trace() = "seed " + std::to_string(seed) + ":";
      Tester t(1 + seed % 8);
      for (int i = 0; i < 400; ++i)
      {
         const auto ops = operations(t);
         // Choose the kind first: otherwise the many possible dependences dominate
         std::vector<Op> of_kind;
         while (of_kind.empty())
         {
            const char kind = "ccopd"[rng() % 5];
            std::ranges::copy_if(ops, std::back_inserter(of_kind), [kind](const Op& op) { return op.kind == kind; });
         }
         apply(t, of_kind[rng() % of_kind.size()]);
      }
      // Whatever the dependences are, all epochs can persist in some order: no deadlock
      for (bool progress = true; progress;)
      {
         progress = false;
         for (size_t d = 0; d < t.real.size(); ++d)
            for (UInt64 e = t.real[d]->getPersistedEID() + 1; e < t.real[d]->getCurrentEID() && t.real[d]->isPersistable(e); ++e)
               persist(*t.real[d], e, [&](UInt64) { progress = true; });
      }
      for (const auto& domain: t.real)
         CHECK(domain->getNumPending() == 0 && domain->getPersistedEID() == domain->getCurrentEID() - 1);
      skipped += t.skipped;
      blocked += t.blocked;
      pending = std::max(pending, t.pending_max);
   }
   CHECK(skipped > 0 && blocked > 0 && pending > 10);// the interesting cases did happen
   printf("%d sequences of 400 operations, 1 to 8 domains: %lu numbers skipped, %lu persists blocked by a "
          "dependence, up to %lu pending epochs, no deadlock\n", seeds, skipped, blocked, pending);
}

static void threads(const int rounds)
{
   constexpr int DOMAINS = 4, COMMITTERS = 3;
   for (int round = 0; round < rounds; ++round)
   {
      VersionedDomain domains[DOMAINS];
      std::atomic<UInt64> committed[DOMAINS]{}, jumps[DOMAINS]{};
      std::atomic<UInt64> persisted[DOMAINS]{}, last_persisted[DOMAINS]{};
      const auto announce = [&](const int d) {
         return [&, d](const UInt64 eid) {
            CHECK(last_persisted[d].exchange(eid) < eid && eid < domains[d].getCurrentEID());
            ++persisted[d];
         };
      };
      std::atomic<bool> stop{ false };
      std::vector<std::thread> workers;
      for (int d = 0; d < DOMAINS; ++d)
      {
         for (int c = 0; c < COMMITTERS; ++c)
            workers.emplace_back([&, d, c] {
               std::mt19937 rng(round * 100 + d * 10 + c);
               UInt64 last = 0;
               for (int i = 0; i < 3000; ++i)
               {
                  auto& domain      = domains[d];
                  auto& other       = domains[rng() % DOMAINS];
                  const auto before = domain.getCurrentEID();
                  CHECK(before >= last);// the current epoch never goes back
                  last = before;
                  CHECK(domains[rng() % DOMAINS].getNumPending() < 1'000'000);
                  switch (rng() % 4)
                  {
                     case 0:
                     case 1:
                        if (domain.beginCommit(rng() % 2 ? before : 0))
                        {
                           committed[d] += finish(domain);
                           persist(domain, 0, announce(d));
                           CHECK(domain.getCurrentEID() > before);
                        }
                        break;
                     case 2:
                     {
                        const auto remote = other.getCurrentEID() + rng() % 2;
                        if (domain.beginObserve(remote))
                        {
                           committed[d] += finish(domain);
                           persist(domain, 0, announce(d));
                           ++jumps[d];
                           CHECK(domain.getCurrentEID() >= remote);
                        }
                        break;
                     }
                     case 3:
                        if (const auto eid = other.getCurrentEID() - 1; &other != &domain && eid > 0)
                           domain.depend(other, eid);
                        break;
                  }
               }
            });
      }
      // Two persisters, besides the committers: whoever marks the epochs, they come in order
      const auto persistAll = [&] {
         for (int d = 0; d < DOMAINS; ++d)
            for (UInt64 e = domains[d].getPersistedEID() + 1; e < domains[d].getCurrentEID() && domains[d].isPersistable(e); ++e)
               persist(domains[d], e, announce(d));
      };
      std::vector<std::thread> persisters;
      for (int i = 0; i < 2; ++i)
         persisters.emplace_back([&] {
            while (!stop)
               persistAll();
         });
      for (auto& worker: workers)
         worker.join();
      stop = true;
      for (auto& persister: persisters)
         persister.join();
      for (int i = 0; i < DOMAINS * 100000; ++i)
      {
         persistAll();
         if (std::ranges::all_of(domains, [](const auto& d) { return d.getNumPending() == 0; }))
            break;
      }
      for (int d = 0; d < DOMAINS; ++d)
      {
         CHECK(domains[d].getNumPending() == 0);
         CHECK(persisted[d] == committed[d]);// no epoch lost or duplicated
         // An observation made during another thread's commit is not lost
         CHECK(domains[d].getPersistedEID() == domains[d].getCurrentEID() - 1);
         CHECK(jumps[d] > 0);
      }
   }
   printf("%d rounds of %d threads over %d domains: no epoch lost, duplicated or out of order\n",
          rounds, DOMAINS * COMMITTERS + 2, DOMAINS);
}

// Calls that arrive while a commit is in progress must take effect at its end
static void duringCommit()
{
   VersionedDomain domain;
   CHECK(!domain.isCommitting() && domain.beginCommit(0) && domain.isCommitting());
   CHECK(!domain.beginCommit(0) && !domain.beginCommit(1));// commits do not nest
   CHECK(domain.getCurrentEID() == 1);                     // still executing until advance()
   CHECK(!domain.beginObserve(7) && !domain.beginObserve(5));
   domain.advance();
   CHECK(domain.beginPersist(1) && domain.persistNext() == 0);// not announced yet: deferred
   CHECK(domain.getPersistedEID() == 0);
   domain.announceCommit();
   CHECK(domain.beginPersist(0) && domain.persistNext() == 1);// the request was kept
   CHECK(domain.getPersistedEID() == 6);                      // 2 to 6 never existed
   CHECK(!domain.beginPersist(0));                            // one thread at a time
   CHECK(domain.persistNext() == 0);
   CHECK(domain.getCurrentEID() == 7 && domain.endCommit());// one jump, to the latest
   CHECK(domain.beginCommit(7));
   domain.advance();
   CHECK(!domain.beginObserve(12));// after advance(), before endCommit()
   CHECK(domain.getCurrentEID() == 8 && !domain.endCommit());
   domain.announceCommit();
   domain.advance();
   CHECK(domain.getCurrentEID() == 12 && domain.getNumPending() == 2);
   // Only the newest epoch is not announced
   CHECK(domain.beginPersist(11) && domain.persistNext() == 7 && domain.persistNext() == 0);
   domain.announceCommit();
   CHECK(domain.endCommit() && !domain.isCommitting());
   CHECK(domain.beginPersist(0) && domain.persistNext() == 8 && domain.persistNext() == 0);
   CHECK(domain.getPersistedEID() == 11 && domain.getNumPending() == 0);
}

static void speed()
{
   VersionedDomain domain;
   const auto measure = [](const char* name, const UInt64 n, auto&& body) {
      const auto start = std::chrono::steady_clock::now();
      for (UInt64 i = 0; i < n; ++i)
         body();
      const std::chrono::duration<double, std::nano> elapsed = std::chrono::steady_clock::now() - start;
      printf("%s %.2f ns; ", name, elapsed.count() / n);
   };
   UInt64 sum = 0;
   measure("getCurrentEID", 100'000'000, [&] { sum += domain.getCurrentEID(); asm volatile("" : : "r"(sum)); });
   measure("observe(not later)", 100'000'000, [&] { observe(domain, 1); asm volatile("" : : : "memory"); });
   measure("commit+persist", 5'000'000, [&] { commit(domain); persist(domain, domain.getCurrentEID() - 1, [](UInt64) {}); });
   printf("\n");
}

int main(const int argc, char** argv)
{
   const std::string mode = argc > 1 ? argv[1] : "";
   const int n            = argc > 2 ? atoi(argv[2]) : 0;
   if (mode == "exhaustive")
   {
      duringCommit();
      std::vector<Op> prefix;
      explore(prefix, n);
      printf("all %lu sequences of up to %d operations over 2 domains (%lu operations checked)\n", sequences, n, steps);
   }
   else if (mode == "random")
      random(n);
   else if (mode == "threads")
      threads(n);
   else if (mode == "speed")
      speed();
   else
      return 2;
}
