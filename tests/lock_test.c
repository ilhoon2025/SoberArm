#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
void *bionic_shim_lookup(const char *);
typedef int (*f1)(void *); typedef int (*f2)(void *, void *);
static f1 lk, ul, sig; static f2 wt;
static _Alignas(8) char mtx[40], rmtx[40], cnd[48];
static long counter, rcounter, produced, consumed; static int queue;
#define N 8
#define ITERS 200000
#ifndef RECN
#define RECN 1000
#endif
static void *worker(void *a) {
    for (int i = 0; i < ITERS; i++) { lk(mtx); counter++; ul(mtx); }
    for (int i = 0; i < RECN; i++) { lk(rmtx); lk(rmtx); rcounter++; ul(rmtx); ul(rmtx); }
    return a;
}
static void *producer(void *a) { for (int i = 0; i < 50000; i++) { lk(mtx); queue++; produced++; ul(mtx); sig(cnd); } return a; }
static void *consumer(void *a) {
    for (int i = 0; i < 50000; i++) { lk(mtx); while (!queue) wt(cnd, mtx); queue--; consumed++; ul(mtx); }
    return a;
}
int main(void) {
    lk = bionic_shim_lookup("pthread_mutex_lock"); ul = bionic_shim_lookup("pthread_mutex_unlock");
    sig = bionic_shim_lookup("pthread_cond_signal"); wt = bionic_shim_lookup("pthread_cond_wait");
    *(uint32_t *)rmtx = 0x4000; /* bionic 재귀 정적 초기화 */
    pthread_t t[N];
    struct timespec s, e; clock_gettime(CLOCK_MONOTONIC, &s);
    for (int i = 0; i < N; i++) pthread_create(&t[i], 0, worker, 0);
    for (int i = 0; i < N; i++) pthread_join(t[i], 0);
    clock_gettime(CLOCK_MONOTONIC, &e);
    printf("mutex: %ld (기대 %d) %.1f ms\n", counter + rcounter, N * (ITERS + RECN), (e.tv_sec - s.tv_sec) * 1e3 + (e.tv_nsec - s.tv_nsec) / 1e6);
    pthread_t p[2], c[2];
    for (int i = 0; i < 2; i++) { pthread_create(&p[i], 0, producer, 0); pthread_create(&c[i], 0, consumer, 0); }
    for (int i = 0; i < 2; i++) { pthread_join(p[i], 0); pthread_join(c[i], 0); }
    printf("cond: produced %ld consumed %ld\n", produced, consumed);
    return !(counter + rcounter == N * (ITERS + RECN) && produced == consumed && produced == 100000);
}
