/*
 * Bionic ↔ glibc ABI 차이 흡수 레이어.
 *
 * pthread mutex/cond: glibc로 위임하지 않고 bionic 객체 메모리(40B/48B) 안에서 직접 futex 구현.
 *  - 간접 포인터 / malloc / 전역 lazy 락 없음 → 비경합 lock/unlock = CAS 1번 + store 1번
 *  - bionic 정적 초기화 값(0, 재귀 0x4000, 에러체크 0x8000)과 그대로 호환
 *  - cond timedwait: FUTEX_WAIT_BITSET(+CLOCK_REALTIME)으로 절대시간 직접 대기 (변환 비용 0)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <linux/futex.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

/* ---------- liblog ---------- */
static int g_log_on = -1;
static inline int log_on(void) {
    if (unlikely(g_log_on < 0)) g_log_on = getenv("SOBERARM_LOG") != NULL;
    return g_log_on;
}
static int android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap) {
    if (prio < 5 && !log_on()) return 0; /* WARN 미만은 기본 무시: 로그 I/O가 프레임 잡아먹는 것 방지 */
    fprintf(stderr, "[%d/%s] ", prio, tag ? tag : "?");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    return 0;
}
static int android_log_print(int prio, const char *tag, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = android_log_vprint(prio, tag, fmt, ap);
    va_end(ap);
    return r;
}
static int android_log_write(int prio, const char *tag, const char *msg) {
    if (prio < 5 && !log_on()) return 0;
    fprintf(stderr, "[%d/%s] %s\n", prio, tag ? tag : "?", msg);
    return 0;
}
static void android_log_assert(const char *cond, const char *tag, const char *fmt, ...) {
    (void)fmt;
    fprintf(stderr, "[ASSERT/%s] %s\n", tag ? tag : "?", cond ? cond : "");
    abort();
}

/* ---------- errno / stack guard ---------- */
static int *bionic_errno(void) { return __errno_location(); }
uintptr_t bionic_stack_chk_guard = 0x5eb0a12c0ffee000ULL;

/* ---------- system properties ---------- */
static int bionic_property_get(const char *name, char *value) {
    const char *v = "";
    if (!strcmp(name, "ro.build.version.sdk")) v = "33";
    else if (!strcmp(name, "ro.product.model")) v = "Retroid Pocket 5";
    else if (!strcmp(name, "ro.product.manufacturer")) v = "Retroid";
    else if (!strcmp(name, "ro.product.cpu.abi")) v = "arm64-v8a";
    else if (!strcmp(name, "ro.build.version.release")) v = "13";
    strcpy(value, v);
    return (int)strlen(v);
}

/* ---------- futex ---------- */
static inline long futex(void *addr, int op, uint32_t val, const struct timespec *ts, uint32_t bitset) {
    return syscall(SYS_futex, addr, op, val, ts, NULL, bitset);
}
static __thread pid_t t_tid;
static inline pid_t my_tid(void) {
    if (unlikely(!t_tid)) t_tid = (pid_t)syscall(SYS_gettid);
    return t_tid;
}

/* bionic pthread_mutex_t = 40B. 우리 레이아웃 (앞 16B만 사용, 첫 word는 bionic 타입 비트 보존) */
typedef struct {
    uint32_t type;   /* 0x4000 재귀, 0x8000 에러체크 (bionic 초기화 값 그대로) */
    uint32_t lock;   /* 0 해제, 1 잠김, 2 잠김+대기자 */
    int32_t owner;
    uint32_t count;
} fmutex;
_Static_assert(sizeof(fmutex) <= 40, "bionic mutex 크기 초과");

#define T_RECURSIVE 0x4000
#define T_ERRCHECK 0x8000

static void __attribute__((noinline)) lock_slow(fmutex *m) {
    /* 짧게 스핀 후 futex 대기 (SD865 big 코어 기준 스핀 100회 ≈ 수백 ns) */
    for (int i = 0; i < 100; i++) {
        uint32_t z = 0;
        if (__atomic_load_n(&m->lock, __ATOMIC_RELAXED) == 0 &&
            __atomic_compare_exchange_n(&m->lock, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
            return;
        __asm__ volatile("yield");
    }
    while (__atomic_exchange_n(&m->lock, 2, __ATOMIC_ACQUIRE) != 0)
        futex(&m->lock, FUTEX_WAIT_PRIVATE, 2, NULL, 0);
}

static inline int fm_lock(fmutex *m) {
    uint32_t type = m->type & (T_RECURSIVE | T_ERRCHECK);
    if (unlikely(type)) {
        pid_t me = my_tid();
        if (m->owner == me) {
            if (type & T_RECURSIVE) { m->count++; return 0; }
            return EDEADLK;
        }
    }
    uint32_t z = 0;
    if (unlikely(!__atomic_compare_exchange_n(&m->lock, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)))
        lock_slow(m);
    if (unlikely(type)) { m->owner = my_tid(); m->count = 1; }
    return 0;
}

static int b_mutex_lock(void *p) { return fm_lock(p); }

static int b_mutex_trylock(void *p) {
    fmutex *m = p;
    uint32_t type = m->type & (T_RECURSIVE | T_ERRCHECK);
    if (unlikely(type) && m->owner == my_tid()) {
        if (type & T_RECURSIVE) { m->count++; return 0; }
        return EBUSY;
    }
    uint32_t z = 0;
    if (!__atomic_compare_exchange_n(&m->lock, &z, 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return EBUSY;
    if (unlikely(type)) { m->owner = my_tid(); m->count = 1; }
    return 0;
}

static int b_mutex_unlock(void *p) {
    fmutex *m = p;
    if (unlikely(m->type & (T_RECURSIVE | T_ERRCHECK))) {
        if (m->owner != my_tid()) return EPERM;
        if (--m->count) return 0;
        m->owner = 0;
    }
    if (unlikely(__atomic_exchange_n(&m->lock, 0, __ATOMIC_RELEASE) == 2))
        futex(&m->lock, FUTEX_WAKE_PRIVATE, 1, NULL, 0);
    return 0;
}

/* bionic pthread_mutexattr_t = long. 하위 2비트 = type(0 normal,1 recursive,2 errorcheck) */
static int b_mutex_init(void *p, const long *attr) {
    fmutex *m = p;
    memset(m, 0, 40);
    if (attr) {
        int t = (int)(*attr & 3);
        m->type = t == 1 ? T_RECURSIVE : t == 2 ? T_ERRCHECK : 0;
    }
    return 0;
}
static int b_mutex_destroy(void *p) { (void)p; return 0; }
static int b_mutexattr_init(long *a) { *a = 0; return 0; }
static int b_mutexattr_settype(long *a, int t) { *a = (*a & ~3L) | (t & 3); return 0; }
static int b_mutexattr_gettype(const long *a, int *t) { *t = (int)(*a & 3); return 0; }
static int b_mutexattr_destroy(long *a) { (void)a; return 0; }
static int b_mutexattr_noop(long *a, int v) { (void)a; (void)v; return 0; }
static int b_mutexattr_getpshared(const long *a, int *v) { (void)a; *v = 0; return 0; }

/* bionic pthread_cond_t = 48B. 시퀀스 카운터 기반 */
typedef struct { uint32_t seq; uint32_t waiters; uint32_t clock_mono; } fcond; /* 0이면 REALTIME (정적 초기화 호환) */

static int cond_wait_impl(fcond *c, fmutex *m, const struct timespec *abs, int realtime) {
    uint32_t seq = __atomic_load_n(&c->seq, __ATOMIC_RELAXED);
    __atomic_fetch_add(&c->waiters, 1, __ATOMIC_RELAXED);

    /* 재귀 뮤텍스여도 cond_wait은 완전 해제 후 복원 */
    uint32_t saved = m->count;
    int recursive = m->type & (T_RECURSIVE | T_ERRCHECK);
    if (recursive) { m->count = 1; }
    b_mutex_unlock(m);

    int op = FUTEX_WAIT_BITSET_PRIVATE | (realtime ? FUTEX_CLOCK_REALTIME : 0);
    long r = futex(&c->seq, op, seq, abs, FUTEX_BITSET_MATCH_ANY);
    int err = (r == -1 && errno == ETIMEDOUT) ? ETIMEDOUT : 0;

    __atomic_fetch_sub(&c->waiters, 1, __ATOMIC_RELAXED);
    /* 깨어난 뒤엔 경합 상태로 잡아야 다른 대기자 wake 누락이 없음 */
    while (__atomic_exchange_n(&m->lock, 2, __ATOMIC_ACQUIRE) != 0)
        futex(&m->lock, FUTEX_WAIT_PRIVATE, 2, NULL, 0);
    if (recursive) { m->owner = my_tid(); m->count = saved; }
    return err;
}
static int b_cond_init(void *p, const long *attr) {
    memset(p, 0, 48);
    if (attr && (*attr & 1)) ((fcond *)p)->clock_mono = 1;   /* condattr 비트0 = MONOTONIC */
    return 0;
}
static int b_condattr_init(long *a) { *a = 0; return 0; }
static int b_condattr_destroy(long *a) { (void)a; return 0; }
static int b_condattr_setclock(long *a, clockid_t c) { *a = (*a & ~1L) | (c == CLOCK_MONOTONIC); return 0; }
static int b_condattr_getclock(const long *a, clockid_t *c) { *c = (*a & 1) ? CLOCK_MONOTONIC : CLOCK_REALTIME; return 0; }
static int b_cond_destroy(void *p) { (void)p; return 0; }
static int b_cond_wait(void *c, void *m) { return cond_wait_impl(c, m, NULL, 0); }
static int b_cond_timedwait(void *c, void *m, const struct timespec *t) { return cond_wait_impl(c, m, t, !((fcond *)c)->clock_mono); }
static int b_cond_timedwait_mono(void *c, void *m, const struct timespec *t) { return cond_wait_impl(c, m, t, 0); }
static int b_cond_clockwait(void *c, void *m, clockid_t clk, const struct timespec *t) {
    return cond_wait_impl(c, m, t, clk == CLOCK_REALTIME);
}
static int b_cond_signal(void *p) {
    fcond *c = p;
    __atomic_fetch_add(&c->seq, 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&c->waiters, __ATOMIC_RELAXED))  /* 대기자 없으면 syscall 생략 */
        futex(&c->seq, FUTEX_WAKE_PRIVATE, 1, NULL, 0);
    return 0;
}
static int b_cond_broadcast(void *p) {
    fcond *c = p;
    __atomic_fetch_add(&c->seq, 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&c->waiters, __ATOMIC_RELAXED))
        futex(&c->seq, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, 0);
    return 0;
}

static int b_android_get_device_api_level(void) { return 33; }

/* ---------- 예외 처리 / 심볼 조회: 우리가 직접 올린 lib도 보이게 ---------- */
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <sys/select.h>
#include <sys/socket.h>
#include "elf_loader.h"

static int b_dl_iterate_phdr(int (*cb)(struct dl_phdr_info *, size_t, void *), void *data) {
    for (so_lib *l = so_first(); l; l = l->next) {
        struct dl_phdr_info info = {0};
        info.dlpi_addr = (ElfW(Addr))l->base;
        info.dlpi_name = l->name;
        info.dlpi_phdr = l->phdr;
        info.dlpi_phnum = l->phnum;
        int r = cb(&info, sizeof info, data);
        if (r) return r;
    }
    return dl_iterate_phdr(cb, data);
}

static int b_dladdr(const void *addr, Dl_info *info) {
    for (so_lib *l = so_first(); l; l = l->next) {
        if ((const uint8_t *)addr < l->base || (const uint8_t *)addr >= l->base + l->span) continue;
        memset(info, 0, sizeof *info);
        info->dli_fname = l->name;
        info->dli_fbase = l->base;
        return 1;
    }
    return dladdr(addr, info);
}

/* ---------- FORTIFY (_chk) : 크기 검사는 생략하고 원본 호출 ---------- */
static size_t b_strlen_chk(const char *s, size_t n) { (void)n; return strlen(s); }
static char *b_strchr_chk(const char *s, int c, size_t n) { (void)n; return (char *)strchr(s, c); }
static char *b_strncpy_chk2(char *d, const char *s, size_t n, size_t dl, size_t sl) {
    (void)dl; (void)sl; return strncpy(d, s, n);
}
static ssize_t b_write_chk(int fd, const void *b, size_t n, size_t bl) { (void)bl; return write(fd, b, n); }
static ssize_t b_sendto_chk(int fd, const void *b, size_t n, size_t bl, int fl, const struct sockaddr *a, socklen_t al) {
    (void)bl; return sendto(fd, b, n, fl, a, al);
}
static void b_FD_SET_chk(int fd, fd_set *s, size_t sz) { (void)sz; FD_SET(fd, s); }
static void b_FD_CLR_chk(int fd, fd_set *s, size_t sz) { (void)sz; FD_CLR(fd, s); }
static int b_FD_ISSET_chk(int fd, const fd_set *s, size_t sz) { (void)sz; return FD_ISSET(fd, s); }
static char *b_gnu_strerror_r(int e, char *buf, size_t n) { return strerror_r(e, buf, n); }

/* ---------- bionic stdio: __sF[3] (FILE 152B) → glibc stdin/stdout/stderr 로 매핑 ---------- */
#define BIONIC_FILE_SIZE 152
uint8_t bionic_sF[3 * BIONIC_FILE_SIZE] __attribute__((aligned(16)));
static inline FILE *fmap(void *f) {
    uint8_t *p = f;
    if (p >= bionic_sF && p < bionic_sF + sizeof bionic_sF) {
        int i = (int)((p - bionic_sF) / BIONIC_FILE_SIZE);
        return i == 0 ? stdin : i == 1 ? stdout : stderr;
    }
    return f;
}
static int b_vfprintf(void *f, const char *fmt, va_list ap) { return vfprintf(fmap(f), fmt, ap); }
static int b_fprintf(void *f, const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int r = vfprintf(fmap(f), fmt, ap); va_end(ap); return r;
}
static int b_fputs(const char *s, void *f) { return fputs(s, fmap(f)); }
static int b_fputc(int c, void *f) { return fputc(c, fmap(f)); }
static size_t b_fwrite(const void *p, size_t s, size_t n, void *f) { return fwrite(p, s, n, fmap(f)); }
static size_t b_fwrite_chk(const void *p, size_t s, size_t n, void *f, size_t bl) { (void)bl; return fwrite(p, s, n, fmap(f)); }
static int b_fflush(void *f) { return fflush(f ? fmap(f) : NULL); }
static int b_fileno(void *f) { return fileno(fmap(f)); }
static int b_setvbuf(void *f, char *b, int m, size_t s) { return setvbuf(fmap(f), b, m, s); }

/* ---------- sysconf: bionic 상수 번호 → glibc 상수 ----------
 * bionic(bits/sysconf.h)과 glibc는 _SC_* 번호 체계가 완전히 다름.
 * 예) bionic _SC_PAGESIZE=0x27 이 glibc 로 그대로 가면 엉뚱한 값 → 내장 mimalloc 초기화 실패 */
static const int k_sc_map[][2] = {
    {0x00, _SC_ARG_MAX}, {0x05, _SC_CHILD_MAX}, {0x06, _SC_CLK_TCK}, {0x09, _SC_LINE_MAX},
    {0x0a, _SC_NGROUPS_MAX}, {0x0b, _SC_OPEN_MAX}, {0x19, _SC_VERSION}, {0x1b, _SC_STREAM_MAX},
    {0x1c, _SC_TZNAME_MAX}, {0x26, _SC_IOV_MAX}, {0x27, _SC_PAGESIZE}, {0x28, _SC_PAGESIZE},
    {0x34, _SC_RTSIG_MAX}, {0x47, _SC_GETGR_R_SIZE_MAX}, {0x48, _SC_GETPW_R_SIZE_MAX},
    {0x49, _SC_LOGIN_NAME_MAX}, {0x4b, _SC_THREAD_KEYS_MAX}, {0x4c, _SC_THREAD_STACK_MIN},
    {0x4e, _SC_TTY_NAME_MAX}, {0x60, _SC_NPROCESSORS_CONF}, {0x61, _SC_NPROCESSORS_ONLN},
    {0x62, _SC_PHYS_PAGES}, {0x63, _SC_AVPHYS_PAGES}, {0x64, _SC_MONOTONIC_CLOCK},
};
static long b_sysconf(int name) {
    for (size_t i = 0; i < sizeof k_sc_map / sizeof *k_sc_map; i++)
        if (k_sc_map[i][0] == name) return sysconf(k_sc_map[i][1]);
    fprintf(stderr, "[shim] sysconf(%#x) 미매핑 → -1\n", name);
    errno = EINVAL;
    return -1;
}


/* ======================================================================
 * 구조체 크기/배치가 bionic과 glibc에서 다른 API들 (스택 손상 원인)
 * ====================================================================== */
#include <netdb.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>

/* ---- sigset_t: bionic 8B / glibc 128B ---- */
typedef unsigned long bsigset;
static void b2g_set(const bsigset *b, sigset_t *g) {
    sigemptyset(g);
    for (int i = 1; i <= 64; i++) if (*b & (1UL << (i - 1))) sigaddset(g, i);
}
static void g2b_set(const sigset_t *g, bsigset *b) {
    *b = 0;
    for (int i = 1; i <= 64; i++) if (sigismember(g, i) == 1) *b |= 1UL << (i - 1);
}
static int b_sigemptyset(bsigset *s) { *s = 0; return 0; }
static int b_sigfillset(bsigset *s) { *s = ~0UL; return 0; }
static int b_sigaddset(bsigset *s, int n) { if (n < 1 || n > 64) { errno = EINVAL; return -1; } *s |= 1UL << (n - 1); return 0; }
static int b_sigdelset(bsigset *s, int n) { if (n < 1 || n > 64) { errno = EINVAL; return -1; } *s &= ~(1UL << (n - 1)); return 0; }
static int b_sigismember(const bsigset *s, int n) { if (n < 1 || n > 64) { errno = EINVAL; return -1; } return (*s >> (n - 1)) & 1; }
static int b_pthread_sigmask(int how, const bsigset *set, bsigset *old) {
    sigset_t gs, go;
    if (set) b2g_set(set, &gs);
    int r = pthread_sigmask(how, set ? &gs : NULL, old ? &go : NULL);
    if (!r && old) g2b_set(&go, old);
    return r;
}
static int b_sigprocmask(int how, const bsigset *set, bsigset *old) {
    int r = b_pthread_sigmask(how, set, old);
    if (r) { errno = r; return -1; }
    return 0;
}

/* ---- struct sigaction: bionic LP64 = {int flags; handler; sigset(8); restorer} ---- */
typedef struct { int sa_flags; void *handler; bsigset sa_mask; void (*restorer)(void); } bsigaction;
static int b_sigaction(int sig, const bsigaction *ba, bsigaction *bo) {
    struct sigaction ga, go;
    if (ba) {
        memset(&ga, 0, sizeof ga);
        ga.sa_handler = (void (*)(int))ba->handler;
        ga.sa_flags = ba->sa_flags & ~0x04000000;   /* SA_RESTORER는 glibc가 직접 넣음 */
        b2g_set(&ba->sa_mask, &ga.sa_mask);
    }
    int r = sigaction(sig, ba ? &ga : NULL, bo ? &go : NULL);
    if (!r && bo) {
        memset(bo, 0, sizeof *bo);
        bo->handler = (void *)go.sa_handler;
        bo->sa_flags = go.sa_flags;
        g2b_set(&go.sa_mask, &bo->sa_mask);
    }
    return r;
}

/* ---- sem_t: bionic 4B → 같은 4B 안에서 futex 세마포어 ---- */
static int b_sem_init(uint32_t *s, int pshared, unsigned v) { (void)pshared; *s = v; return 0; }
static int b_sem_destroy(uint32_t *s) { (void)s; return 0; }
static int b_sem_post(uint32_t *s) {
    __atomic_fetch_add(s, 1, __ATOMIC_RELEASE);
    futex(s, FUTEX_WAKE_PRIVATE, 1, NULL, 0);
    return 0;
}
static int b_sem_trywait(uint32_t *s) {
    uint32_t v = __atomic_load_n(s, __ATOMIC_RELAXED);
    while (v > 0)
        if (__atomic_compare_exchange_n(s, &v, v - 1, 1, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) return 0;
    errno = EAGAIN; return -1;
}
static int sem_wait_impl(uint32_t *s, const struct timespec *abs) {
    for (;;) {
        if (b_sem_trywait(s) == 0) return 0;
        long r = futex(s, FUTEX_WAIT_BITSET_PRIVATE | FUTEX_CLOCK_REALTIME, 0, abs, FUTEX_BITSET_MATCH_ANY);
        if (r == -1 && errno == ETIMEDOUT) return -1;
        if (r == -1 && errno == EINTR) return -1;
    }
}
static int b_sem_wait(uint32_t *s) { return sem_wait_impl(s, NULL); }
static int b_sem_timedwait(uint32_t *s, const struct timespec *t) { return sem_wait_impl(s, t); }
static int b_sem_getvalue(uint32_t *s, int *v) { *v = (int)__atomic_load_n(s, __ATOMIC_RELAXED); return 0; }

/* ---- pthread_attr_t: bionic 56B ---- */
typedef struct {
    uint32_t flags; void *stack_base; size_t stack_size; size_t guard_size;
    int32_t sched_policy; int32_t sched_priority; char reserved[16];
} battr;
_Static_assert(sizeof(battr) == 56, "bionic pthread_attr_t 크기");
#define BATTR_DETACHED 1
static int b_attr_init(battr *a) { memset(a, 0, sizeof *a); a->stack_size = 1024 * 1024 - 2 * 4096; /* bionic 기본값 */ a->guard_size = 4096; return 0; }
static int b_attr_destroy(battr *a) { (void)a; return 0; }
static int b_attr_setdetachstate(battr *a, int st) { if (st) a->flags |= BATTR_DETACHED; else a->flags &= ~BATTR_DETACHED; return 0; }
static int b_attr_getdetachstate(const battr *a, int *st) { *st = (a->flags & BATTR_DETACHED) ? 1 : 0; return 0; }
static int b_attr_setstacksize(battr *a, size_t sz) { if (sz < 16384) return EINVAL; a->stack_size = sz; return 0; }
static int b_attr_getstacksize(const battr *a, size_t *sz) { *sz = a->stack_size; return 0; }
static int b_attr_setstack(battr *a, void *base, size_t sz) { a->stack_base = base; a->stack_size = sz; return 0; }
static int b_attr_getstack(const battr *a, void **base, size_t *sz) { *base = a->stack_base; *sz = a->stack_size; return 0; }
static int b_attr_setguardsize(battr *a, size_t g) { a->guard_size = g; return 0; }
static int b_attr_setschedparam(battr *a, const struct sched_param *p) { a->sched_priority = p->sched_priority; return 0; }
static int b_attr_getschedparam(const battr *a, struct sched_param *p) { p->sched_priority = a->sched_priority; return 0; }
static int b_attr_setschedpolicy(battr *a, int pol) { a->sched_policy = pol; return 0; }

static int b_pthread_create(pthread_t *t, const battr *ba, void *(*fn)(void *), void *arg) {
    if (!ba) return pthread_create(t, NULL, fn, arg);
    pthread_attr_t ga;
    pthread_attr_init(&ga);
    pthread_attr_setdetachstate(&ga, (ba->flags & BATTR_DETACHED) ? PTHREAD_CREATE_DETACHED : PTHREAD_CREATE_JOINABLE);
    if (ba->stack_base) pthread_attr_setstack(&ga, ba->stack_base, ba->stack_size);
    else if (ba->stack_size >= 16384) pthread_attr_setstacksize(&ga, ba->stack_size);
    pthread_attr_setguardsize(&ga, ba->guard_size);
    int r = pthread_create(t, &ga, fn, arg);
    pthread_attr_destroy(&ga);
    return r;
}

/* glibc가 64B를 쓰면 bionic 56B 스택 슬롯 뒤의 스택 가드를 덮어씀 → 반드시 변환 */
static int b_pthread_getattr_np(pthread_t t, battr *ba) {
    pthread_attr_t ga;
    int r = pthread_getattr_np(t, &ga);
    if (r) return r;
    memset(ba, 0, sizeof *ba);
    int det = 0; size_t sz = 0, guard = 0; void *base = NULL;
    pthread_attr_getdetachstate(&ga, &det);
    pthread_attr_getstack(&ga, &base, &sz);
    pthread_attr_getguardsize(&ga, &guard);
    ba->flags = det == PTHREAD_CREATE_DETACHED ? BATTR_DETACHED : 0;
    ba->stack_base = base; ba->stack_size = sz; ba->guard_size = guard;
    pthread_attr_destroy(&ga);
    return 0;
}

/* ---- struct addrinfo: bionic은 ai_canonname 과 ai_addr 순서가 반대 ---- */
static void ai_swap(struct addrinfo *ai) {
    for (; ai; ai = ai->ai_next) {
        void *t = ai->ai_addr; ai->ai_addr = (struct sockaddr *)ai->ai_canonname; ai->ai_canonname = t;
    }
}
static int b_getaddrinfo(const char *node, const char *svc, const struct addrinfo *bh, struct addrinfo **res) {
    struct addrinfo h, *hp = NULL;
    if (bh) { h = *bh; h.ai_next = NULL; ai_swap(&h); hp = &h; }
    int r = getaddrinfo(node, svc, hp, res);
    if (r == 0) ai_swap(*res);
    return r;
}
static void b_freeaddrinfo(struct addrinfo *ai) { ai_swap(ai); freeaddrinfo(ai); }

/* ---------- 기타 안드로이드 전용 ---------- */
static void b_set_abort_message(const char *m) { fprintf(stderr, "[abort] %s\n", m ? m : ""); }
static int b_log_buf_write(int buf, int prio, const char *tag, const char *msg) {
    (void)buf; return android_log_write(prio, tag, msg);
}

/* ---------- 테이블 (이름순 정렬 → 이진 탐색) ---------- */
typedef struct { const char *name; void *fn; } shim;
static shim k_shims[] = {
    {"__android_log_assert", android_log_assert},
    {"__android_log_print", android_log_print},
    {"__android_log_vprint", android_log_vprint},
    {"__android_log_write", android_log_write},
    {"__errno", bionic_errno},
    {"__stack_chk_guard", &bionic_stack_chk_guard},
    {"__system_property_get", bionic_property_get},
    {"android_get_device_api_level", b_android_get_device_api_level},
    {"pthread_cond_broadcast", b_cond_broadcast},
    {"pthread_cond_clockwait", b_cond_clockwait},
    {"pthread_cond_destroy", b_cond_destroy},
    {"pthread_cond_init", b_cond_init},
    {"pthread_cond_signal", b_cond_signal},
    {"pthread_cond_timedwait", b_cond_timedwait},
    {"pthread_cond_timedwait_monotonic_np", b_cond_timedwait_mono},
    {"pthread_cond_wait", b_cond_wait},
    {"pthread_mutex_destroy", b_mutex_destroy},
    {"pthread_mutex_init", b_mutex_init},
    {"pthread_mutex_lock", b_mutex_lock},
    {"pthread_mutex_trylock", b_mutex_trylock},
    {"pthread_mutex_unlock", b_mutex_unlock},
    {"pthread_mutexattr_destroy", b_mutexattr_destroy},
    {"pthread_mutexattr_getpshared", b_mutexattr_getpshared},
    {"pthread_mutexattr_gettype", b_mutexattr_gettype},
    {"pthread_mutexattr_init", b_mutexattr_init},
    {"pthread_mutexattr_setprotocol", b_mutexattr_noop},
    {"pthread_mutexattr_setpshared", b_mutexattr_noop},
    {"pthread_mutexattr_settype", b_mutexattr_settype},
    {"dl_iterate_phdr", b_dl_iterate_phdr},
    {"dladdr", b_dladdr},
    {"__strlen_chk", b_strlen_chk},
    {"__strchr_chk", b_strchr_chk},
    {"__strncpy_chk2", b_strncpy_chk2},
    {"__write_chk", b_write_chk},
    {"__sendto_chk", b_sendto_chk},
    {"__FD_SET_chk", b_FD_SET_chk},
    {"__FD_CLR_chk", b_FD_CLR_chk},
    {"__FD_ISSET_chk", b_FD_ISSET_chk},
    {"__gnu_strerror_r", b_gnu_strerror_r},
    {"__sF", bionic_sF},
    {"vfprintf", b_vfprintf},
    {"fprintf", b_fprintf},
    {"fputs", b_fputs},
    {"fputc", b_fputc},
    {"putc", b_fputc},
    {"fwrite", b_fwrite},
    {"__fwrite_chk", b_fwrite_chk},
    {"fflush", b_fflush},
    {"fileno", b_fileno},
    {"setvbuf", b_setvbuf},
    {"sysconf", b_sysconf},
    {"setjmp", _setjmp},            /* glibc setjmp는 시그널 마스크까지 저장 → bionic jmp_buf(256B) 넘침 */
    {"sigemptyset", b_sigemptyset},
    {"sigfillset", b_sigfillset},
    {"sigaddset", b_sigaddset},
    {"sigdelset", b_sigdelset},
    {"sigismember", b_sigismember},
    {"pthread_sigmask", b_pthread_sigmask},
    {"sigprocmask", b_sigprocmask},
    {"sigaction", b_sigaction},
    {"sem_init", b_sem_init},
    {"sem_destroy", b_sem_destroy},
    {"sem_post", b_sem_post},
    {"sem_wait", b_sem_wait},
    {"sem_trywait", b_sem_trywait},
    {"sem_timedwait", b_sem_timedwait},
    {"sem_getvalue", b_sem_getvalue},
    {"pthread_attr_init", b_attr_init},
    {"pthread_attr_destroy", b_attr_destroy},
    {"pthread_attr_setdetachstate", b_attr_setdetachstate},
    {"pthread_attr_getdetachstate", b_attr_getdetachstate},
    {"pthread_attr_setstacksize", b_attr_setstacksize},
    {"pthread_attr_getstacksize", b_attr_getstacksize},
    {"pthread_attr_setstack", b_attr_setstack},
    {"pthread_attr_getstack", b_attr_getstack},
    {"pthread_attr_setguardsize", b_attr_setguardsize},
    {"pthread_attr_setschedparam", b_attr_setschedparam},
    {"pthread_attr_getschedparam", b_attr_getschedparam},
    {"pthread_attr_setschedpolicy", b_attr_setschedpolicy},
    {"pthread_create", b_pthread_create},
    {"pthread_getattr_np", b_pthread_getattr_np},
    {"pthread_condattr_init", b_condattr_init},
    {"pthread_condattr_destroy", b_condattr_destroy},
    {"pthread_condattr_setclock", b_condattr_setclock},
    {"pthread_condattr_getclock", b_condattr_getclock},
    {"getaddrinfo", b_getaddrinfo},
    {"freeaddrinfo", b_freeaddrinfo},
    {"android_set_abort_message", b_set_abort_message},
    {"__android_log_buf_write", b_log_buf_write},
    /* TODO: rwlock, stat 구조체, dirent, sigaction 등 */
};

static int shim_cmp(const void *a, const void *b) {
    return strcmp(((const shim *)a)->name, ((const shim *)b)->name);
}
static int g_sorted;

void *bionic_shim_lookup(const char *name) {
    size_t n = sizeof k_shims / sizeof *k_shims;
    if (unlikely(!g_sorted)) { qsort(k_shims, n, sizeof *k_shims, shim_cmp); g_sorted = 1; }
    shim key = {name, NULL};
    shim *s = bsearch(&key, k_shims, n, sizeof *k_shims, shim_cmp);
    return s ? s->fn : NULL;
}
