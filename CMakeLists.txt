cmake_minimum_required(VERSION 3.16)
project(soberarm C)

if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  message(FATAL_ERROR "SoberArm은 aarch64 리눅스 전용입니다 (현재: ${CMAKE_SYSTEM_PROCESSOR})")
endif()

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(CMAKE_C_STANDARD 11)
add_compile_options(-Wall)

# Retroid Pocket 5 = Snapdragon 865 (Cortex-A77 + A55)
set(SOBERARM_CPU "cortex-a77" CACHE STRING "-mcpu 대상")
if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_compile_options(-O3 -mcpu=${SOBERARM_CPU} -fno-plt -fomit-frame-pointer
                      -fno-semantic-interposition -fvisibility=hidden)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT HAS_LTO OUTPUT _)
  if(HAS_LTO)
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
  endif()
else()
  add_compile_options(-O1 -g -fno-omit-frame-pointer)
endif()

add_executable(soberarm
  src/main.c
  src/elf_loader.c
  src/bionic_shim.c
  src/fake_jni.c
)
target_link_libraries(soberarm PRIVATE dl pthread m)
# 로드된 안드로이드 .so가 dlsym(RTLD_DEFAULT)로 우리 심볼을 찾을 수 있게
target_link_options(soberarm PRIVATE -rdynamic -Wl,-O1 -Wl,--as-needed -Wl,-z,now)

# mimalloc: 안드로이드 scudo/jemalloc에 맞춰 짜인 로블록스의 잦은 할당을 glibc malloc보다 훨씬 빠르게 처리
find_library(MIMALLOC_LIB NAMES mimalloc)
if(MIMALLOC_LIB)
  message(STATUS "mimalloc 사용: ${MIMALLOC_LIB}")
  # 링크 순서 맨 앞 → malloc/free 전역 오버라이드
  target_link_libraries(soberarm PRIVATE -Wl,--no-as-needed ${MIMALLOC_LIB} -Wl,--as-needed)
else()
  message(WARNING "mimalloc 없음: sudo apt install libmimalloc-dev 권장")
endif()
