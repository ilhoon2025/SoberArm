/*
 * SoberArm 1단계: libroblox.so 로드 → JNI_OnLoad 호출 → 등록된 native 목록 덤프
 * 사용: ./soberarm <apk에서 뽑은 lib/arm64-v8a 디렉터리> [메인 lib 이름]
 */
#define _GNU_SOURCE
#include "elf_loader.h"
#include <stdio.h>
#include <stdlib.h>

void fake_jni_init(void);
void *fake_jni_vm(void);
typedef struct { char cls[200], name[128], sig[256]; void *fn; } native_rec;
extern native_rec g_natives[];
extern int g_native_count;

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "사용법: %s <lib/arm64-v8a 경로> [libroblox.so]\n", argv[0]);
        return 1;
    }
    const char *main_lib = argc > 2 ? argv[2] : "libroblox.so";
    so_set_search_dir(argv[1]);
    fake_jni_init();

    so_lib *l = so_load(main_lib);
    if (!l) { fprintf(stderr, "%s 로드 실패\n", main_lib); return 1; }

    int (*onload)(void *, void *) = so_sym(l, "JNI_OnLoad");
    if (!onload) { fprintf(stderr, "JNI_OnLoad 없음\n"); return 1; }
    int ver = onload(fake_jni_vm(), NULL);
    fprintf(stderr, "\n=== JNI_OnLoad 반환 %#x, native %d개 등록 ===\n", ver, g_native_count);

    FILE *f = fopen("natives.txt", "w");
    for (int i = 0; f && i < g_native_count; i++)
        fprintf(f, "%s\t%s\t%s\n", g_natives[i].cls, g_natives[i].name, g_natives[i].sig);
    if (f) { fclose(f); fprintf(stderr, "natives.txt 저장됨\n"); }
    return 0;
}
