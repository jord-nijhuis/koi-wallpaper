#include "koi.h"
#include <stdlib.h>
#include <time.h>

volatile sig_atomic_t stopped;

void koi_die(const char *s) {
    fprintf(stderr, "koi: %s\n", s);
    exit(1);
}

double koi_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}

static void stop(int sig) {
    (void)sig;
    stopped = 1;
}

void koi_catch_stop(void) {
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    action.sa_flags = 0; // Let signals interrupt poll()/ppoll() for a prompt exit.
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
}
