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
