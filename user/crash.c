#include "flint.h"

int main(void)
{
    puts("crash: writing to address 0, the kernel should stop only this process");
    *(volatile int *)0 = 1;
    puts("crash: still alive, this should never print");
    return 1;
}
