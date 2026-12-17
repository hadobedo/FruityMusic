// Force-included into the rumble.c under test (cc -include) by tests/rumble_bench.sh: its clock, sleeps and thread
// go to the bench's mock clock and driver, so a run is offline, single-threaded and repeatable. Nothing here ships.
#pragma once
#include <pthread.h>
#include <time.h>
#include <unistd.h>

int bench_clock_gettime(clockid_t id, struct timespec *t);
int bench_usleep(useconds_t us);
unsigned bench_sleep(unsigned s);
int bench_nanosleep(const struct timespec *req, struct timespec *rem);
int bench_clock_nanosleep(clockid_t id, int flags, const struct timespec *req, struct timespec *rem);
int bench_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int bench_pthread_detach(pthread_t t);

#define clock_gettime   bench_clock_gettime
#define usleep          bench_usleep
#define sleep           bench_sleep
#define nanosleep       bench_nanosleep
#define clock_nanosleep bench_clock_nanosleep
#define pthread_create  bench_pthread_create
#define pthread_detach  bench_pthread_detach
