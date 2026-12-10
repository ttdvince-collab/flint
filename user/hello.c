#include "flint.h"

int main(void)
{
    int pid = getpid();
    printf("hello from pid %d in ring 3\n", pid);
    for (int i = 1; i <= 5; i++) {
        sleep_ms(500);
        printf("hello %d: tick %d at %lu ms\n", pid, i, uptime_ms());
    }
    printf("hello %d: done\n", pid);
    return 0;
}
