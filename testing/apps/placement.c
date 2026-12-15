/* Two arrays of 1 MB, one of them placed in the NVM of a hybrid main memory
   (perf_model/hybrid).  Each block of both is written and then read.

     placement nvm      the second array goes to the NVM
     placement dram     the second array goes to the DRAM, whatever the default is
     placement none     nothing is placed
     placement late     placed only after it was written: its pages cannot move
     placement again    placed in the NVM, and then its second half in the DRAM
     placement odd      a range that is not made of whole pages */
#include "sim_api.h"

#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#define SIZE (1UL << 20)

static volatile char *map(void)
{
   void *p = mmap(NULL, SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
   return p == MAP_FAILED ? NULL : p;
}

int main(int argc, char **argv)
{
   const char *mode = argc > 1 ? argv[1] : "none";
   volatile char *a = map(), *b = map();
   unsigned long i, sum = 0;

   if (!a || !b)
      return 1;

   if (!strcmp(mode, "nvm") || !strcmp(mode, "again"))
      SimPlaceInNvm(b, SIZE);
   if (!strcmp(mode, "dram"))
      SimPlaceInDram(b, SIZE);
   if (!strcmp(mode, "again"))
      SimPlaceInDram(b + SIZE / 2, SIZE / 2);
   if (!strcmp(mode, "odd"))
      SimPlaceInNvm(b + 64, SIZE);

   for (i = 0; i < SIZE; i += 64)
      a[i] = b[i] = 1;
   if (!strcmp(mode, "late"))
      SimPlaceInNvm(b, SIZE);
   for (i = 0; i < SIZE; i += 64)
      sum += a[i] + b[i];

   printf("placement %s: sum %lu\n", mode, sum);
   return sum != 2 * SIZE / 64;
}
