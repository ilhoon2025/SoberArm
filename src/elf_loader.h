#pragma once
#include <stddef.h>
#include <stdint.h>
#include <elf.h>

typedef struct so_lib {
    char name[256];
    uint8_t *base;          /* 로드 바이어스 */
    size_t span;
    Elf64_Dyn *dyn;
    Elf64_Sym *symtab;
    const char *strtab;
    uint32_t *gnu_hash;
    uint32_t *sysv_hash;
    void (**init_array)(void);
    size_t init_array_count;
    void (*init)(void);
    const Elf64_Phdr *phdr;  /* dl_iterate_phdr 용 (해제 안 함) */
    uint16_t phnum;
    struct so_lib *next;
} so_lib;

/* 검색 디렉터리(APK의 lib/arm64-v8a)를 지정 */
void so_set_search_dir(const char *dir);
/* 이름 또는 경로로 로드 (DT_NEEDED 재귀 처리, 이미 로드됐으면 재사용) */
so_lib *so_load(const char *name);
void *so_sym(so_lib *lib, const char *sym);
/* 로드된 모든 라이브러리에서 심볼 검색 */
void *so_sym_global(const char *sym);
/* 로드된 라이브러리 순회 (dl_iterate_phdr / dladdr shim 용) */
so_lib *so_first(void);
