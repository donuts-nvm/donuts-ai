// The waves of Logging-on-Write alone, on writes placed by hand.
#include "wave_planner.h"

#include <cstdio>
#include <cstdlib>

namespace
{
using donuts::RowAddress;
using Positions = std::vector<size_t>;

void expectWave(const int line, const std::vector<RowAddress>& pending, const Positions& expected)
{
   const Positions actual = donuts::selectWave(pending);
   if (actual == expected)
      return;
   std::printf("line %d: the wave is {", line);
   for (const size_t position: actual)
      std::printf(" %zu", position);
   std::printf(" }, expected {");
   for (const size_t position: expected)
      std::printf(" %zu", position);
   std::printf(" }\n");
   std::exit(1);
}
}

int main()
{
   expectWave(__LINE__, {}, {});

   // The example of the thesis: A and B in different banks, C in the bank of A, in another row
   const RowAddress a{ 0, 1 }, c{ 0, 2 }, b{ 1, 5 };
   expectWave(__LINE__, { a, c, b }, { 0, 2 });
   expectWave(__LINE__, { c }, { 0 });

   // Writes to the row of the wave join it, wherever they are in the queue
   expectWave(__LINE__, { a, c, a, b, c }, { 0, 2, 3 });
   // The same row number in two banks is two rows
   expectWave(__LINE__, { { 0, 7 }, { 1, 7 }, { 0, 7 } }, { 0, 1, 2 });
   // The oldest write of a bank chooses its row
   expectWave(__LINE__, { c, a, a }, { 0 });

   std::printf("ok\n");
}
