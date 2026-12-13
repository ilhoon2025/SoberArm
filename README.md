# SoberArm + Armstrap

## 한 방 설치 (RP5에서)
```sh
git clone https://github.com/ilhoon2025/SoberArm && cd SoberArm
./armstrap install   # 처음에 Google Play 로그인 1회 → 최신 로블록스 자동 다운로드
armstrap launch                     # 실행 전 24시간마다 자동 업데이트 확인 (앱 메뉴 "Roblox (Armstrap)")
armstrap menu          # 설정 (FastFlags 프리셋, 튜닝 on/off, 롤백, 진단)
```

Retroid Pocket 5(Armbian, arm64)에서 안드로이드 로블록스 네이티브 라이브러리를 직접 돌리는 로더입니다.

## 빌드 (RP5에서)
```sh
sudo apt install build-essential cmake unzip
cmake -B build && cmake --build build -j8
```

## 자동 업데이트
- 출처: **Google Play 공식만** (arm64 로블록스는 APKPure에 없음, APKPure는 변조 이력도 있음)
- 다운로더: EFF apkeep. `armstrap gplay-login`에서 1회용 oauth_token → 장기 AAS 토큰 (권한 600 저장)
- 검증: v2/v3 서명 블록에서 인증서 추출(`scripts/apk_cert.py`) → 첫 설치 때 고정, 이후 불일치면 설치 거부
- 실패해도 기존 버전으로 실행, `armstrap rollback`으로 이전 버전 복구

## 최대 성능 실행
```sh
sudo apt install libmimalloc-dev   # 있으면 자동 링크
sudo ./scripts/run-fast.sh roblox/lib
```
- 락: bionic 구조체 안에서 직접 futex (비경합 = CAS 1회, 대기자 없으면 syscall 0)
- 로더: 2MB 정렬 + THP → 거대한 libroblox 코드의 iTLB 미스 감소
- 빌드: -O3 -mcpu=cortex-a77 + LTO, -z now (런타임 PLT 해석 없음)
- 할당기: mimalloc 전역 오버라이드
- 실행: CPU/GPU/DDR performance 거버너, big+prime 코어(4-7) 고정, 셰이더 캐시 2GB
- 로그: WARN 미만 기본 차단 (`SOBERARM_LOG=1`로 켜기)

락 테스트: `gcc -O3 tests/lock_test.c src/bionic_shim.c -lpthread && ./a.out`

## 1단계 실행
```sh
./scripts/extract_apk.sh ~/roblox.apk roblox
./build/soberarm roblox/lib 2>&1 | tee run.log
```
결과물은 `run.log`(FindClass/GetMethodID/미해결 심볼)와 `natives.txt`(Java에서 호출할 native 목록)입니다.

## 로드맵
1. [x] Bionic ELF 로더 (RELA/RELR/APS2), pthread ABI shim, 가짜 JNI → JNI_OnLoad
2. [ ] run.log를 보고 shim과 JNI 채우기 (Activity, Context, 파일 경로, 네트워크)
3. [ ] ANativeWindow → Wayland/X11, EGL(Freedreno)/Vulkan(Turnip)
4. [ ] 입력: evdev 게임패드/터치 → MotionEvent/KeyEvent
5. [ ] 오디오: AAudio/OpenSL → PipeWire
6. [ ] 로그인 WebView 처리, APK 자동 업데이트
