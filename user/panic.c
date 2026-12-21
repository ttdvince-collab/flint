#include "flint.h"

int main(void)
{
    puts("panic: stopping the kernel on purpose");
    kernel_panic();
    return 1;
}
