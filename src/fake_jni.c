/*
 * 가짜 JavaVM / JNIEnv.
 * 1단계 목표: JNI_OnLoad 실행 + 로블록스가 요구하는 Java 클래스/메서드/RegisterNatives 전부 로그로 수집
 * → 이 로그가 2단계(Java 측 흉내) 작업 목록이 됨.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JNI_FUNCS 233
#define JVM_FUNCS 8

/* 객체 핸들: 이름 붙은 가짜 객체 */
typedef struct fobj { uint32_t kind; char name[200]; } fobj;
enum { K_CLASS = 1, K_METHOD, K_FIELD, K_STRING, K_OBJECT };

static fobj *mk(uint32_t kind, const char *a, const char *b) {
    fobj *o = calloc(1, sizeof *o);
    o->kind = kind;
    snprintf(o->name, sizeof o->name, "%s%s%s", a ? a : "", b ? " " : "", b ? b : "");
    return o;
}

static void *jni_table[JNI_FUNCS];
static void *jvm_table[JVM_FUNCS];
static void **g_env = jni_table;  /* JNIEnv* == &g_env */
static void **g_vm = jvm_table;   /* JavaVM* == &g_vm  */

/* 인덱스별 미구현 스텁 (매크로로 233개 생성) */
#define STUB(i) static long stub_##i(void) { fprintf(stderr, "[jni] 미구현 #%d 호출\n", i); return 0; }
#define S10(b) STUB(b##0) STUB(b##1) STUB(b##2) STUB(b##3) STUB(b##4) STUB(b##5) STUB(b##6) STUB(b##7) STUB(b##8) STUB(b##9)
STUB(0) STUB(1) STUB(2) STUB(3) STUB(4) STUB(5) STUB(6) STUB(7) STUB(8) STUB(9)
S10(1) S10(2) S10(3) S10(4) S10(5) S10(6) S10(7) S10(8) S10(9)
S10(10) S10(11) S10(12) S10(13) S10(14) S10(15) S10(16) S10(17) S10(18) S10(19)
S10(20) S10(21) S10(22)
STUB(230) STUB(231) STUB(232)
#define R(i) stub_##i,
#define R10(b) R(b##0) R(b##1) R(b##2) R(b##3) R(b##4) R(b##5) R(b##6) R(b##7) R(b##8) R(b##9)
static void *k_stubs[JNI_FUNCS] = {
    R(0) R(1) R(2) R(3) R(4) R(5) R(6) R(7) R(8) R(9)
    R10(1) R10(2) R10(3) R10(4) R10(5) R10(6) R10(7) R10(8) R10(9)
    R10(10) R10(11) R10(12) R10(13) R10(14) R10(15) R10(16) R10(17) R10(18) R10(19)
    R10(20) R10(21) R10(22) R(230) R(231) R(232)};

/* ---- 구현된 JNI 함수 ---- */
static int GetVersion(void *e) { (void)e; return 0x00010006; }
static void *FindClass(void *e, const char *n) { (void)e; fprintf(stderr, "[jni] FindClass %s\n", n); return mk(K_CLASS, n, NULL); }
static void *GetObjectClass(void *e, fobj *o) { (void)e; return mk(K_CLASS, o ? o->name : "?", NULL); }
static void *GetMethodID(void *e, fobj *c, const char *n, const char *sig) {
    (void)e; fprintf(stderr, "[jni] GetMethodID %s.%s%s\n", c ? c->name : "?", n, sig); return mk(K_METHOD, n, sig);
}
static void *GetStaticMethodID(void *e, fobj *c, const char *n, const char *sig) {
    (void)e; fprintf(stderr, "[jni] GetStaticMethodID %s.%s%s\n", c ? c->name : "?", n, sig); return mk(K_METHOD, n, sig);
}
static void *GetFieldID(void *e, fobj *c, const char *n, const char *sig) {
    (void)e; fprintf(stderr, "[jni] GetFieldID %s.%s %s\n", c ? c->name : "?", n, sig); return mk(K_FIELD, n, sig);
}
static void *GetStaticFieldID(void *e, fobj *c, const char *n, const char *sig) {
    (void)e; fprintf(stderr, "[jni] GetStaticFieldID %s.%s %s\n", c ? c->name : "?", n, sig); return mk(K_FIELD, n, sig);
}
static void *NewRef(void *e, void *o) { (void)e; return o; }
static void DelRef(void *e, void *o) { (void)e; (void)o; }
static int ExceptionCheck(void *e) { (void)e; return 0; }
static void *ExceptionOccurred(void *e) { (void)e; return NULL; }
static void ExceptionClear(void *e) { (void)e; }
static int IsSameObject(void *e, void *a, void *b) { (void)e; return a == b; }
static int PushLocalFrame(void *e, int c) { (void)e; (void)c; return 0; }
static void *PopLocalFrame(void *e, void *r) { (void)e; return r; }
static int EnsureLocalCapacity(void *e, int c) { (void)e; (void)c; return 0; }
static void *NewStringUTF(void *e, const char *s) { (void)e; return mk(K_STRING, s, NULL); }
static int GetStringUTFLength(void *e, fobj *s) { (void)e; return s ? (int)strlen(s->name) : 0; }
static const char *GetStringUTFChars(void *e, fobj *s, uint8_t *copy) { (void)e; if (copy) *copy = 0; return s ? s->name : ""; }
static void ReleaseStringUTFChars(void *e, void *s, const char *c) { (void)e; (void)s; (void)c; }
static int GetJavaVM(void *e, void **vm) { (void)e; *vm = &g_vm; return 0; }
static int MonitorOp(void *e, void *o) { (void)e; (void)o; return 0; }

typedef struct { const char *name, *sig; void *fn; } JNINativeMethod;
#define MAX_NATIVES 4096
typedef struct { char cls[200], name[128], sig[256]; void *fn; } native_rec;
native_rec g_natives[MAX_NATIVES];
int g_native_count;

static int RegisterNatives(void *e, fobj *c, const JNINativeMethod *m, int n) {
    (void)e;
    for (int i = 0; i < n; i++) {
        fprintf(stderr, "[jni] RegisterNatives %s.%s%s -> %p\n", c ? c->name : "?", m[i].name, m[i].sig, m[i].fn);
        if (g_native_count < MAX_NATIVES) {
            native_rec *r = &g_natives[g_native_count++];
            snprintf(r->cls, sizeof r->cls, "%s", c ? c->name : "?");
            snprintf(r->name, sizeof r->name, "%s", m[i].name);
            snprintf(r->sig, sizeof r->sig, "%s", m[i].sig);
            r->fn = m[i].fn;
        }
    }
    return 0;
}

/* ---- JavaVM ---- */
static int vm_stub(void) { return 0; }
static int AttachCurrentThread(void *vm, void **env, void *args) { (void)vm; (void)args; *env = &g_env; return 0; }
static int GetEnv(void *vm, void **env, int ver) { (void)vm; (void)ver; *env = &g_env; return 0; }

void *fake_jni_vm(void) { return &g_vm; }
void *fake_jni_env(void) { return &g_env; }

void fake_jni_init(void) {
    memcpy(jni_table, k_stubs, sizeof jni_table);
    jni_table[0] = jni_table[1] = jni_table[2] = jni_table[3] = NULL;
    jni_table[4] = GetVersion;
    jni_table[6] = FindClass;
    jni_table[15] = ExceptionOccurred;
    jni_table[16] = ExceptionClear; /* ExceptionDescribe: 무시 */
    jni_table[17] = ExceptionClear;
    jni_table[19] = PushLocalFrame;
    jni_table[20] = PopLocalFrame;
    jni_table[21] = NewRef;  /* NewGlobalRef */
    jni_table[22] = DelRef;  /* DeleteGlobalRef */
    jni_table[23] = DelRef;  /* DeleteLocalRef */
    jni_table[24] = IsSameObject;
    jni_table[25] = NewRef;  /* NewLocalRef */
    jni_table[26] = EnsureLocalCapacity;
    jni_table[31] = GetObjectClass;
    jni_table[33] = GetMethodID;
    jni_table[94] = GetFieldID;
    jni_table[113] = GetStaticMethodID;
    jni_table[144] = GetStaticFieldID;
    jni_table[167] = NewStringUTF;
    jni_table[168] = GetStringUTFLength;
    jni_table[169] = GetStringUTFChars;
    jni_table[170] = ReleaseStringUTFChars;
    jni_table[215] = RegisterNatives;
    jni_table[217] = MonitorOp;
    jni_table[218] = MonitorOp;
    jni_table[219] = GetJavaVM;
    jni_table[226] = NewRef;  /* NewWeakGlobalRef */
    jni_table[227] = DelRef;  /* DeleteWeakGlobalRef */
    jni_table[228] = ExceptionCheck;

    jvm_table[3] = vm_stub;               /* DestroyJavaVM */
    jvm_table[4] = AttachCurrentThread;
    jvm_table[5] = vm_stub;               /* DetachCurrentThread */
    jvm_table[6] = GetEnv;
    jvm_table[7] = AttachCurrentThread;   /* AsDaemon */
}
