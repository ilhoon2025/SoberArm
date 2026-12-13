/*
 * 최소 Bionic ELF 로더 (aarch64 전용)
 * - PT_LOAD 매핑, DT_NEEDED 재귀 로드
 * - RELA / JMPREL / RELR / Android APS2 packed relocation
 * - 심볼 해석 순서: 로드된 안드로이드 lib -> bionic shim -> 호스트 glibc
 */
#define _GNU_SOURCE
#include "elf_loader.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef DT_RELR
#define DT_RELR 36
#define DT_RELRSZ 35
#endif
#define DT_ANDROID_RELA   0x60000011
#define DT_ANDROID_RELASZ 0x60000012
#define DT_ANDROID_RELR   0x6fffe000
#define DT_ANDROID_RELRSZ 0x6fffe001

extern void *bionic_shim_lookup(const char *name);

static char g_dir[1024] = ".";
static so_lib *g_libs;

/* 이 이름들은 안드로이드 시스템 lib → 직접 로드하지 않고 shim/glibc로 해석 */
static const char *k_system_libs[] = {
    "libc.so", "libm.so", "libdl.so", "liblog.so", "libandroid.so",
    "libEGL.so", "libGLESv2.so", "libGLESv3.so", "libvulkan.so",
    "libOpenSLES.so", "libaaudio.so", "libz.so", "libjnigraphics.so",
    "libmediandk.so", "libnativewindow.so", "libstdc++.so", NULL};

void so_set_search_dir(const char *dir) { snprintf(g_dir, sizeof g_dir, "%s", dir); }

static int is_system_lib(const char *n) {
    for (int i = 0; k_system_libs[i]; i++)
        if (!strcmp(n, k_system_libs[i])) return 1;
    return 0;
}

static uint32_t gnu_hash_fn(const char *s) {
    uint32_t h = 5381;
    for (; *s; s++) h = h * 33 + (uint8_t)*s;
    return h;
}
static uint32_t sysv_hash_fn(const char *s) {
    uint32_t h = 0, g;
    for (; *s; s++) {
        h = (h << 4) + (uint8_t)*s;
        if ((g = h & 0xf0000000)) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static Elf64_Sym *lookup_in(so_lib *l, const char *name) {
    if (l->gnu_hash) {
        uint32_t *h = l->gnu_hash;
        uint32_t nbuckets = h[0], symoff = h[1], bloom_size = h[2];
        uint64_t *bloom = (uint64_t *)&h[4];
        uint32_t *buckets = (uint32_t *)&bloom[bloom_size];
        uint32_t *chain = &buckets[nbuckets];
        uint32_t hv = gnu_hash_fn(name);
        uint32_t idx = buckets[hv % nbuckets];
        if (idx < symoff) return NULL;
        for (;; idx++) {
            uint32_t ch = chain[idx - symoff];
            if ((ch | 1) == (hv | 1)) {
                Elf64_Sym *s = &l->symtab[idx];
                if (s->st_shndx != SHN_UNDEF && !strcmp(l->strtab + s->st_name, name)) return s;
            }
            if (ch & 1) break;
        }
        return NULL;
    }
    if (l->sysv_hash) {
        uint32_t nb = l->sysv_hash[0];
        uint32_t *bucket = &l->sysv_hash[2], *chain = &bucket[nb];
        for (uint32_t i = bucket[sysv_hash_fn(name) % nb]; i; i = chain[i]) {
            Elf64_Sym *s = &l->symtab[i];
            if (s->st_shndx != SHN_UNDEF && !strcmp(l->strtab + s->st_name, name)) return s;
        }
    }
    return NULL;
}

void *so_sym(so_lib *l, const char *name) {
    Elf64_Sym *s = lookup_in(l, name);
    return s ? l->base + s->st_value : NULL;
}

void *so_sym_global(const char *name) {
    for (so_lib *l = g_libs; l; l = l->next) {
        void *p = so_sym(l, name);
        if (p) return p;
    }
    return NULL;
}

so_lib *so_first(void) { return g_libs; }

/* 호스트 라이브러리: --as-needed로 빠지지 않게 명시적으로 열어서 검색 */
#define MAX_HOST 8
static void *g_host[MAX_HOST];
static void open_host_libs(void) {
    static int done;
    if (done) return;
    done = 1;
    const char *names[] = {"libm.so.6", "libEGL.so.1", "libGLESv2.so.2", "libz.so.1", NULL};
    for (int i = 0, n = 0; names[i] && n < MAX_HOST; i++)
        if ((g_host[n] = dlopen(names[i], RTLD_NOW | RTLD_GLOBAL))) n++;
}

static void *resolve(so_lib *self, const char *name, int weak) {
    void *p;
    open_host_libs();
    if ((p = bionic_shim_lookup(name))) return p;   /* shim 우선: bionic ABI 차이 흡수 */
    if ((p = so_sym_global(name))) return p;
    if ((p = so_sym(self, name))) return p;
    if ((p = dlsym(RTLD_DEFAULT, name))) return p;
    for (int i = 0; i < MAX_HOST && g_host[i]; i++)
        if ((p = dlsym(g_host[i], name))) return p;
    if (!weak) fprintf(stderr, "[loader] %s: 미해결 심볼 %s\n", self->name, name);
    return NULL;
}

static void *unresolved_trap(void) {
    uint8_t *ra = __builtin_return_address(0);
    so_lib *l = g_libs;
    while (l && !(ra >= l->base && ra < l->base + l->span)) l = l->next;
    fprintf(stderr, "[loader] 미해결 함수 호출됨 (호출 위치 %s+%#lx)\n", l ? l->name : "?",
            l ? (unsigned long)(ra - l->base) : 0UL);
    abort();
}

static void apply_rela(so_lib *l, const Elf64_Rela *r) {
    uint32_t type = ELF64_R_TYPE(r->r_info), si = ELF64_R_SYM(r->r_info);
    uint64_t *where = (uint64_t *)(l->base + r->r_offset);
    void *sv = NULL;
    if (si) {
        Elf64_Sym *s = &l->symtab[si];
        const char *n = l->strtab + s->st_name;
        sv = resolve(l, n, ELF64_ST_BIND(s->st_info) == STB_WEAK);
        if (!sv && ELF64_ST_BIND(s->st_info) != STB_WEAK) sv = (void *)unresolved_trap;
    }
    switch (type) {
    case R_AARCH64_NONE: break;
    case R_AARCH64_RELATIVE: *where = (uint64_t)l->base + r->r_addend; break;
    case R_AARCH64_GLOB_DAT:
    case R_AARCH64_JUMP_SLOT:
    case R_AARCH64_ABS64: *where = (uint64_t)sv + r->r_addend; break;
    default:
        fprintf(stderr, "[loader] %s: 미지원 재배치 %u @%#lx\n", l->name, type, (unsigned long)r->r_offset);
    }
}

static void apply_relr(so_lib *l, const uint64_t *relr, size_t sz) {
    uint64_t *where = NULL;
    for (size_t i = 0; i < sz / 8; i++) {
        uint64_t e = relr[i];
        if (!(e & 1)) {
            where = (uint64_t *)(l->base + e);
            *where++ += (uint64_t)l->base;
        } else {
            uint64_t *p = where;
            for (e >>= 1; e; e >>= 1, p++)
                if (e & 1) *p += (uint64_t)l->base;
            where += 63;
        }
    }
}

static int64_t sleb(const uint8_t **pp) {
    const uint8_t *p = *pp;
    int64_t v = 0; int sh = 0; uint8_t b;
    do { b = *p++; v |= (int64_t)(b & 0x7f) << sh; sh += 7; } while (b & 0x80);
    if (sh < 64 && (b & 0x40)) v |= -((int64_t)1 << sh);
    *pp = p;
    return v;
}

/* Android APS2 packed relocations */
static void apply_aps2(so_lib *l, const uint8_t *p, size_t sz) {
    if (sz < 4 || memcmp(p, "APS2", 4)) { fprintf(stderr, "[loader] APS2 헤더 없음\n"); return; }
    p += 4;
    int64_t count = sleb(&p);
    Elf64_Rela r = {0};
    r.r_offset = sleb(&p);
    while (count > 0) {
        int64_t gsize = sleb(&p), gflags = sleb(&p);
        int64_t goff = 0;
        if (gflags & 2) goff = sleb(&p);           /* GROUPED_BY_OFFSET_DELTA */
        if (gflags & 1) r.r_info = sleb(&p);       /* GROUPED_BY_INFO */
        if ((gflags & 8) && (gflags & 4)) r.r_addend += sleb(&p); /* HAS_ADDEND+GROUPED_BY_ADDEND */
        else if (!(gflags & 8)) r.r_addend = 0;
        for (int64_t i = 0; i < gsize; i++) {
            r.r_offset += (gflags & 2) ? goff : sleb(&p);
            if (!(gflags & 1)) r.r_info = sleb(&p);
            if ((gflags & 8) && !(gflags & 4)) r.r_addend += sleb(&p);
            apply_rela(l, &r);
        }
        count -= gsize;
    }
}

static char *find_file(const char *name, char *buf, size_t n) {
    if (strchr(name, '/')) { snprintf(buf, n, "%s", name); return buf; }
    snprintf(buf, n, "%s/%s", g_dir, name);
    return access(buf, R_OK) == 0 ? buf : NULL;
}

so_lib *so_load(const char *name) {
    const char *base_name = strrchr(name, '/') ? strrchr(name, '/') + 1 : name;
    for (so_lib *l = g_libs; l; l = l->next)
        if (!strcmp(l->name, base_name)) return l;

    char path[2048];
    if (!find_file(name, path, sizeof path)) return NULL;
    int fd = open(path, O_RDONLY);
    if (fd < 0) { perror(path); return NULL; }

    Elf64_Ehdr eh;
    if (pread(fd, &eh, sizeof eh, 0) != sizeof eh || memcmp(eh.e_ident, ELFMAG, 4) ||
        eh.e_machine != EM_AARCH64) {
        fprintf(stderr, "[loader] %s: aarch64 ELF 아님\n", path); close(fd); return NULL;
    }
    Elf64_Phdr *ph = calloc(eh.e_phnum, sizeof *ph);
    if (pread(fd, ph, eh.e_phnum * sizeof *ph, eh.e_phoff) != (ssize_t)(eh.e_phnum * sizeof *ph)) {
        fprintf(stderr, "[loader] %s: 프로그램 헤더 읽기 실패\n", path); free(ph); close(fd); return NULL;
    }

    uint64_t lo = UINT64_MAX, hi = 0;
    long pg = sysconf(_SC_PAGESIZE);
    for (int i = 0; i < eh.e_phnum; i++) if (ph[i].p_type == PT_LOAD) {
        if (ph[i].p_vaddr < lo) lo = ph[i].p_vaddr;
        if (ph[i].p_vaddr + ph[i].p_memsz > hi) hi = ph[i].p_vaddr + ph[i].p_memsz;
    }
    lo &= ~(uint64_t)(pg - 1);
    hi = (hi + pg - 1) & ~(uint64_t)(pg - 1);

    /* 2MB 정렬 예약 + THP: libroblox 코드(수십~백MB)의 iTLB 미스를 크게 줄임 */
    const size_t HUGE = 2u << 20;
    size_t need = hi - lo;
    uint8_t *raw = mmap(NULL, need + HUGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw == MAP_FAILED) { perror("mmap"); close(fd); return NULL; }
    uint8_t *mem = (uint8_t *)(((uintptr_t)raw + HUGE - 1) & ~(uintptr_t)(HUGE - 1));
    if (mem > raw) munmap(raw, mem - raw);
    size_t tail = (raw + need + HUGE) - (mem + need);
    if (tail) munmap(mem + need, tail);
#ifdef MADV_HUGEPAGE
    madvise(mem, need, MADV_HUGEPAGE);
#endif

    so_lib *l = calloc(1, sizeof *l);
    snprintf(l->name, sizeof l->name, "%s", base_name);
    l->base = mem - lo;
    l->span = hi - lo;

    for (int i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD) {
            if (pread(fd, l->base + ph[i].p_vaddr, ph[i].p_filesz, ph[i].p_offset) != (ssize_t)ph[i].p_filesz)
                fprintf(stderr, "[loader] %s: 세그먼트 %d 읽기 불완전\n", l->name, i);
        } else if (ph[i].p_type == PT_DYNAMIC)
            l->dyn = (Elf64_Dyn *)(l->base + ph[i].p_vaddr);
    }
    close(fd);

    /* 의존성 먼저 로드되도록 연결 리스트 등록은 재배치 전에 (순환 의존 대비) */
    l->next = g_libs; g_libs = l;

    const Elf64_Rela *rela = NULL, *jmprel = NULL;
    size_t relasz = 0, jmprelsz = 0, relrsz = 0, aps2sz = 0;
    const uint64_t *relr = NULL; const uint8_t *aps2 = NULL;
    for (Elf64_Dyn *d = l->dyn; d && d->d_tag != DT_NULL; d++) {
        uint8_t *v = l->base + d->d_un.d_ptr;
        switch (d->d_tag) {
        case DT_SYMTAB: l->symtab = (Elf64_Sym *)v; break;
        case DT_STRTAB: l->strtab = (const char *)v; break;
        case DT_GNU_HASH: l->gnu_hash = (uint32_t *)v; break;
        case DT_HASH: l->sysv_hash = (uint32_t *)v; break;
        case DT_RELA: rela = (Elf64_Rela *)v; break;
        case DT_RELASZ: relasz = d->d_un.d_val; break;
        case DT_JMPREL: jmprel = (Elf64_Rela *)v; break;
        case DT_PLTRELSZ: jmprelsz = d->d_un.d_val; break;
        case DT_RELR: case DT_ANDROID_RELR: relr = (uint64_t *)v; break;
        case DT_RELRSZ: case DT_ANDROID_RELRSZ: relrsz = d->d_un.d_val; break;
        case DT_ANDROID_RELA: aps2 = v; break;
        case DT_ANDROID_RELASZ: aps2sz = d->d_un.d_val; break;
        case DT_INIT: l->init = (void (*)(void))v; break;
        case DT_INIT_ARRAY: l->init_array = (void (**)(void))v; break;
        case DT_INIT_ARRAYSZ: l->init_array_count = d->d_un.d_val / 8; break;
        }
    }

    for (Elf64_Dyn *d = l->dyn; d && d->d_tag != DT_NULL; d++) if (d->d_tag == DT_NEEDED) {
        const char *dep = l->strtab + d->d_un.d_val;
        if (is_system_lib(dep)) continue;
        if (!so_load(dep)) fprintf(stderr, "[loader] %s: 의존성 %s 못 찾음 (shim으로 진행)\n", l->name, dep);
    }

    if (relr) apply_relr(l, relr, relrsz);
    if (aps2) apply_aps2(l, aps2, aps2sz);
    for (size_t i = 0; rela && i < relasz / sizeof *rela; i++) apply_rela(l, &rela[i]);
    for (size_t i = 0; jmprel && i < jmprelsz / sizeof *jmprel; i++) apply_rela(l, &jmprel[i]);

    /* 세그먼트 권한 적용 */
    for (int i = 0; i < eh.e_phnum; i++) if (ph[i].p_type == PT_LOAD) {
        int prot = ((ph[i].p_flags & PF_R) ? PROT_READ : 0) | ((ph[i].p_flags & PF_W) ? PROT_WRITE : 0) |
                   ((ph[i].p_flags & PF_X) ? PROT_EXEC : 0);
        uint64_t s = (uint64_t)(l->base + ph[i].p_vaddr) & ~(uint64_t)(pg - 1);
        uint64_t e = (uint64_t)(l->base + ph[i].p_vaddr + ph[i].p_memsz + pg - 1) & ~(uint64_t)(pg - 1);
        mprotect((void *)s, e - s, prot);
    }
    __builtin___clear_cache((char *)mem, (char *)mem + l->span);
    l->phdr = ph; l->phnum = eh.e_phnum;   /* 예외 처리(unwind)가 dl_iterate_phdr로 찾음 → 해제 안 함 */

    fprintf(stderr, "[loader] 로드됨 %s @%p (%zu KB)\n", l->name, (void *)l->base, l->span / 1024);
    if (l->init) l->init();
    for (size_t i = 0; i < l->init_array_count; i++) {
        void (*f)(void) = l->init_array[i];
        if (f && f != (void *)-1) f();
    }
    return l;
}
