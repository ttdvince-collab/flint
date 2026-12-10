#include "kernel.h"

#define CMOS_ADDRESS 0x70
#define CMOS_DATA 0x71

static uint64_t boot_unix_time;
static uint64_t pool[4] = { 0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1 };
static uint64_t pool_counter;
static bool has_rdrand;

static uint8_t cmos_read(uint8_t index)
{
    outb(CMOS_ADDRESS, index);
    return inb(CMOS_DATA);
}

static uint8_t from_bcd(uint8_t value)
{
    return (uint8_t)((value >> 4) * 10 + (value & 15));
}

static int64_t days_from_civil(int64_t year, int64_t month, int64_t day)
{
    year -= month <= 2;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t year_of_era = year - era * 400;
    int64_t day_of_year = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468;
}

static uint64_t rtc_unix_time(void)
{
    while (cmos_read(0x0a) & 0x80)
        ;
    uint8_t second = cmos_read(0x00);
    uint8_t minute = cmos_read(0x02);
    uint8_t hour = cmos_read(0x04);
    uint8_t day = cmos_read(0x07);
    uint8_t month = cmos_read(0x08);
    uint8_t year = cmos_read(0x09);
    uint8_t status = cmos_read(0x0b);
    bool pm = hour & 0x80;
    hour &= 0x7f;
    if (!(status & 0x04)) {
        second = from_bcd(second);
        minute = from_bcd(minute);
        hour = from_bcd(hour);
        day = from_bcd(day);
        month = from_bcd(month);
        year = from_bcd(year);
    }
    if (!(status & 0x02) && pm)
        hour = (uint8_t)((hour + 12) % 24);
    int64_t days = days_from_civil(2000 + year, month, day);
    return (uint64_t)(days * 86400 + hour * 3600 + minute * 60 + second);
}

static uint64_t read_tsc(void)
{
    uint32_t low, high;
    __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
}

static uint64_t mix64(uint64_t value)
{
    value ^= value >> 30;
    value *= 0xbf58476d1ce4e5b9ULL;
    value ^= value >> 27;
    value *= 0x94d049bb133111ebULL;
    return value ^ (value >> 31);
}

void entropy_add(uint64_t value)
{
    uint64_t index = pool_counter++ & 3;
    pool[index] = mix64(pool[index] ^ value ^ read_tsc() ^ (pool[(index + 1) & 3] << 1));
}

static bool rdrand(uint64_t *value)
{
    for (int attempt = 0; attempt < 10; attempt++) {
        uint8_t ok;
        __asm__ volatile("rdrand %0; setc %1" : "=r"(*value), "=qm"(ok));
        if (ok)
            return true;
    }
    return false;
}

void clock_init(void)
{
    boot_unix_time = rtc_unix_time();
    uint32_t eax, ebx, ecx, edx;
    __asm__ volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1), "c"(0));
    has_rdrand = ecx & (1u << 30);
    entropy_add(boot_unix_time);
}

uint64_t clock_unix_time(void)
{
    return boot_unix_time + uptime_ms() / 1000;
}

bool clock_has_rdrand(void)
{
    return has_rdrand;
}

void random_fill(uint8_t *buffer, size_t length)
{
    for (size_t i = 0; i < length; i += 8) {
        uint64_t hardware = 0;
        if (has_rdrand)
            rdrand(&hardware);
        entropy_add(hardware);
        uint64_t value = mix64(pool[0] ^ pool[1] ^ pool[2] ^ pool[3] ^ hardware ^ read_tsc());
        for (size_t j = 0; j < 8 && i + j < length; j++)
            buffer[i + j] = (uint8_t)(value >> (j * 8));
    }
}
