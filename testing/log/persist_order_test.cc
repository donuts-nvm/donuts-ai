// The order in which the blocks of a committed epoch are written, worked out by hand
#include "persist_order.h"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{
using donuts::PersistOrder;
using donuts::PersistPolicy;

// Blocks of each of the five sets. The insertion in set 1 caused the commit
const std::vector<UInt32> BLOCKS{ 1, 3, 0, 4, 2 };

void expect(const PersistPolicy policy, const std::vector<UInt32>& expected, const int line)
{
   PersistOrder order(policy, 5, 4);
   order.start(BLOCKS, 1);
   std::vector<UInt32> sets;
   while (const auto set = order.next())
      sets.push_back(*set);
   if (sets == expected && order.size() == 0)
      return;
   std::printf("line %d: the order was", line);
   for (const UInt32 set: sets)
      std::printf(" %u", set);
   std::printf("\n");
   std::exit(1);
}
}

int main()
{
   expect(PersistPolicy::SEQUENTIAL, { 1, 1, 1, 3, 3, 3, 3, 4, 4, 0 }, __LINE__);
   expect(PersistPolicy::FULLEST_FIRST, { 3, 3, 3, 3, 1, 1, 1, 4, 4, 0 }, __LINE__);
   expect(PersistPolicy::BALANCED, { 1, 3, 3, 4, 1, 3, 0, 4, 1, 3 }, __LINE__);

   // Blocks written out of turn are not written again, and another commit may follow
   for (const auto policy: { PersistPolicy::SEQUENTIAL, PersistPolicy::FULLEST_FIRST, PersistPolicy::BALANCED })
   {
      PersistOrder order(policy, 5, 4);
      order.start(BLOCKS, 1);
      order.take(3);
      order.take(0);
      std::vector<UInt32> written(5, 0);
      while (const auto set = order.next())
         ++written[*set];
      if (written != std::vector<UInt32>{ 0, 3, 0, 3, 2 } || order.pending(3) != 0)
      {
         std::printf("policy %d: blocks were lost or repeated\n", static_cast<int>(policy));
         return 1;
      }
      order.start(BLOCKS, 4);
      if (order.size() != 10 || order.next().value() != (policy == PersistPolicy::FULLEST_FIRST ? 3U : 4U))
      {
         std::printf("policy %d: wrong first set of the second commit\n", static_cast<int>(policy));
         return 1;
      }
   }
   return 0;
}
