# 진행 기록

## 2026-12-13: 실제 libroblox.so (2.749.1427, arm64) 로드 테스트 (QEMU user-mode)
- 로드 + 재배치 성공: libroblox.so 123 MB 매핑. libc++ 정적 링크라 의존 .so 없음 (libOpenMAXAL만 누락)
- libc 계열 미해결 심볼 0개 (libm dlopen, _chk, __sF, dl_iterate_phdr/dladdr shim 추가 후)
- 남은 미해결: AAsset*, AConfiguration*, ALooper*, ANativeWindow*, AImage*, AMediaCodec*, egl*, gl* → 2~3단계
- **현재 막힌 곳**: init_array 중 abort
  - 호출 위치: libroblox+0x29fc2d4 = emutls(__emutls_get_address) 에서 malloc NULL
  - malloc = libroblox 내장 **mimalloc** (+0x1b7a9b0, 느린 경로 +0x1b7c944 `_mi_malloc_generic`)
  - strace: mimalloc init(mmap PROT_NONE 2회, overcommit 읽기, prctl THP, getrandom) 직후 mmap 없이 abort
  - 의심: mimalloc 안드로이드 빌드가 tpidr_el0 기반 TLS 슬롯(bionic 레이아웃)을 직접 읽음 → glibc TCB와 다름
    → 다음: gdb로 +0x1b7c944 추적, 필요하면 스레드마다 bionic식 TLS 슬롯 영역 제공 (tpidr_el0 재설정)
  - QEMU 특성일 수도 있으니 실기기(RP5)에서 먼저 재현 확인

## 2026-12-13 (2): RP5 실기기 — 1단계 통과 ✅
- 원인: bionic `sysconf` 상수 번호(_SC_PAGESIZE=0x27)가 glibc와 달라서 내장 mimalloc이 페이지 크기를 잘못 받음
  → `b_sysconf` 매핑 테이블 추가 (QEMU에서 보던 abort와 같은 원인)
- 결과: init_array 전부 실행, `JNI_OnLoad` → 0x10006 반환, exit 0
- JNI 표면: FindClass 23, MethodID 52, RegisterNatives 0 (정적 `Java_*` 595개 내보냄)
  - 많은 순: NativeGLInterface 83, JNILinkingProtocol 39, NativeInputInterface 38, NativeSettingsInterface 32
- 앱 구조: **AGDK GameActivity** (`Java_com_google_androidgamesdk_GameActivity_initializeNativeCode`)
  + MainGameActivity(nativeSetAssetPath, nativeAppBridgeSetInitParams, nativePreloadFlagOverrides ...)
- 미해결 72개 = AAsset/AConfiguration/ALooper/ANativeWindow/AImage/AMediaCodec/EGL/GL 확장

## 2026-12-13 (3): 간헐적 stack smashing 해결 ✅ (45/45 성공)
- 증상: Release에서 ~45% 확률 `*** stack smashing detected ***` (ASLR 끄면 100%)
- 원인: `pthread_getattr_np` — glibc가 64B pthread_attr_t를 bionic 56B 스택 슬롯에 써서 스택 가드 8B를 덮어씀
- 같이 막은 ABI 차이: setjmp(→_setjmp, glibc는 마스크 저장으로 256B 초과), sigset 8B/128B,
  sigaction 필드 순서, sem_t 4B(futex 직접 구현), pthread_attr_* 56B, condattr clock, addrinfo 필드 순서
- 점검 완료(동일 ABI): rwlock 56B, once, key, sched_param, stack_t, stat, dirent

## 다음 (2단계)
1. GameActivity 흉내: GameActivity_initializeNativeCode 인자 구성 (internalDataPath, assetManager, savedState, config)
2. AAssetManager → $GAME/assets 디렉터리, AConfiguration → 고정값(1920x1080, ko_KR)
3. ALooper → epoll 기반 구현
4. ANativeWindow → Wayland/X11 창 + EGL(Freedreno) / Vulkan(Turnip)
