// skew SECONDS: moves the wall clock by SECONDS (a fraction, either sign).
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
int main(int argc, char **argv) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    long long ns = t.tv_sec * 1000000000LL + t.tv_nsec + (long long)(atof(argc > 1 ? argv[1] : "0") * 1e9);
    t.tv_sec = ns / 1000000000LL;
    t.tv_nsec = ns % 1000000000LL;
    if (clock_settime(CLOCK_REALTIME, &t)) { perror("skew"); return 1; }
    return 0;
}
