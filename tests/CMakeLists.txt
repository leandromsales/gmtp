# SPDX-License-Identifier: GPL-2.0-only
# GMTP shared-core test suite (issue #67).
#
#   cmake -S tests -B out/tests [-DGMTP_SANITIZE=address,undefined]
#   cmake --build out/tests && ctest --test-dir out/tests --output-on-failure
#
# Options:
#   GMTP_SANITIZE   comma list passed to -fsanitize= (GCC/Clang), e.g.
#                   address,undefined or thread; "address" with MSVC.
#   GMTP_COVERAGE   build with --coverage (GCC/Clang) for scripts/coverage.sh
#   GMTP_LIBFUZZER  build the libFuzzer target (Clang only)
#   GMTP_FUZZ_RUNS  mutated runs for the standalone fuzz test (default 200000)
cmake_minimum_required(VERSION 3.16)
project(gmtp_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(GMTP_COVERAGE "Build with coverage instrumentation" OFF)
option(GMTP_LIBFUZZER "Build the libFuzzer target (Clang)" OFF)
set(GMTP_SANITIZE "" CACHE STRING "Sanitizers, e.g. address,undefined")
set(GMTP_FUZZ_RUNS 200000 CACHE STRING "Standalone fuzz mutated runs")

set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(KERNEL_UAPI ${REPO_ROOT}/linux/patches/host-linux-net-next-latest/include)

if(MSVC)
  add_compile_options(/W4 /WX /wd4996 /wd4200)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  if(GMTP_SANITIZE MATCHES "address")
    add_compile_options(/fsanitize=address)
  endif()
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wshadow
                      -Wstrict-prototypes -Wmissing-prototypes)
  if(GMTP_SANITIZE)
    add_compile_options(-fsanitize=${GMTP_SANITIZE} -fno-sanitize-recover=all
                        -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=${GMTP_SANITIZE})
  endif()
  if(GMTP_COVERAGE)
    add_compile_options(--coverage -O0 -g)
    add_link_options(--coverage)
  endif()
endif()

# Portable core (#61) plus GMTP-over-UDP framing. Historical name gmtp_wire
# is kept as an alias so existing tests link unchanged.
set(GMTP_CORE_SOURCES
  ${REPO_ROOT}/core/wire/wire.c
  ${REPO_ROOT}/core/util/hash.c
  ${REPO_ROOT}/core/util/addr.c
  ${REPO_ROOT}/core/fsm/fsm.c
  ${REPO_ROOT}/core/cc/mcc/mcc_equation.c
  ${REPO_ROOT}/core/cc/mcc/mcc.c
  ${REPO_ROOT}/core/cc/ucc/ucc.c
  ${REPO_ROOT}/core/cc/cc.c
  ${REPO_ROOT}/core/cc/cc_math.c
  ${REPO_ROOT}/core/cc/cc_wire.c
  ${REPO_ROOT}/core/cc/ccid0/ccid0.c
  ${REPO_ROOT}/core/cc/ccid1/ccid1.c
  ${REPO_ROOT}/core/cc/ccid2/ccid2.c
  ${REPO_ROOT}/core/cc/ccid3/ccid3.c
  ${REPO_ROOT}/core/cc/ccid4/ccid4.c
  ${REPO_ROOT}/core/relay/relay.c
  ${REPO_ROOT}/core/core.c
  ${REPO_ROOT}/transport/udp/gmtp_udp.c
)
add_library(gmtp_core STATIC ${GMTP_CORE_SOURCES})
target_include_directories(gmtp_core PUBLIC
  ${REPO_ROOT}/core/include
  ${REPO_ROOT}/hal/include
  ${REPO_ROOT}/transport/udp
  ${CMAKE_CURRENT_SOURCE_DIR}/support)
add_library(gmtp_wire ALIAS gmtp_core)

add_library(gmtp_hal_mock STATIC ${REPO_ROOT}/hal/mock/gmtp_hal_mock.c)
target_include_directories(gmtp_hal_mock PUBLIC
  ${REPO_ROOT}/hal/include ${REPO_ROOT}/hal/mock)

include(CTest)
file(GLOB GMTP_VECTORS ${CMAKE_CURRENT_SOURCE_DIR}/vectors/*.hex)

add_executable(test_wire unit/test_wire.c)
target_include_directories(test_wire PRIVATE harness)
target_link_libraries(test_wire PRIVATE gmtp_wire)
add_test(NAME wire.unit COMMAND test_wire)

add_executable(test_vectors unit/test_vectors.c)
target_include_directories(test_vectors PRIVATE harness)
target_link_libraries(test_vectors PRIVATE gmtp_wire)
add_test(NAME wire.golden_vectors COMMAND test_vectors ${GMTP_VECTORS})

# GMTP-over-UDP Profile 1 vectors (docs/spec/gmtp-over-udp.md, PR #125 / #62):
# every inner packet must parse and rebuild byte for byte with this codec.
# Skipped (77) until tests/vectors/gmtp-over-udp/vectors.json is on the branch.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME wire.udp_profile1_vectors
           COMMAND ${Python3_EXECUTABLE}
                   ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-udp-vectors.py
                   ${CMAKE_CURRENT_SOURCE_DIR}/vectors/gmtp-over-udp/vectors.json
                   ${CMAKE_CURRENT_BINARY_DIR}/udp-profile1-vectors
                   ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:test_vectors>)
  set_tests_properties(wire.udp_profile1_vectors PROPERTIES SKIP_RETURN_CODE 77)
endif()

# The kernel uapi header needs GNU C (bit fields on __be16, inline).
add_executable(test_kernel_layout unit/test_kernel_layout.c)
set_target_properties(test_kernel_layout PROPERTIES C_EXTENSIONS ON)
target_include_directories(test_kernel_layout PRIVATE harness ${KERNEL_UAPI})
target_link_libraries(test_kernel_layout PRIVATE gmtp_wire)
if(NOT MSVC)
  # The 2015 uapi header is not -Wpedantic/-Wextra clean.
  target_compile_options(test_kernel_layout PRIVATE -Wno-pedantic -Wno-error)
endif()
add_test(NAME kernel.layout_sizes COMMAND test_kernel_layout sizes)
add_test(NAME kernel.layout_bytes COMMAND test_kernel_layout bytes)
set_tests_properties(kernel.layout_sizes kernel.layout_bytes
                     PROPERTIES SKIP_RETURN_CODE 77)

add_executable(fuzz_wire_standalone fuzz/fuzz_wire.c fuzz/standalone_main.c)
target_link_libraries(fuzz_wire_standalone PRIVATE gmtp_wire)
add_test(NAME fuzz.wire_standalone
         COMMAND fuzz_wire_standalone -runs=${GMTP_FUZZ_RUNS} -seed=1
                 ${GMTP_VECTORS})

if(GMTP_LIBFUZZER)
  if(NOT CMAKE_C_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "GMTP_LIBFUZZER needs Clang")
  endif()
  add_executable(fuzz_wire fuzz/fuzz_wire.c)
  target_link_libraries(fuzz_wire PRIVATE gmtp_core)
  target_compile_options(fuzz_wire PRIVATE -fsanitize=fuzzer)
  target_link_options(fuzz_wire PRIVATE -fsanitize=fuzzer)
  add_executable(fuzz_udp fuzz/fuzz_udp.c)
  target_link_libraries(fuzz_udp PRIVATE gmtp_core)
  target_compile_options(fuzz_udp PRIVATE -fsanitize=fuzzer)
  target_link_options(fuzz_udp PRIVATE -fsanitize=fuzzer)
endif()

add_executable(test_fsm unit/test_fsm.c)
target_include_directories(test_fsm PRIVATE harness)
target_link_libraries(test_fsm PRIVATE gmtp_core)
add_test(NAME core.fsm COMMAND test_fsm)

add_executable(test_cc unit/test_cc.c)
target_include_directories(test_cc PRIVATE harness)
target_link_libraries(test_cc PRIVATE gmtp_core gmtp_hal_mock)
add_test(NAME core.cc COMMAND test_cc)

add_executable(test_cc_framework core/cc/test_cc_framework.c)
target_include_directories(test_cc_framework PRIVATE harness)
target_link_libraries(test_cc_framework PRIVATE gmtp_core gmtp_hal_mock)
add_test(NAME core.cc.framework COMMAND test_cc_framework)

add_executable(test_ccid1 core/cc/test_ccid1.c)
target_include_directories(test_ccid1 PRIVATE harness)
target_link_libraries(test_ccid1 PRIVATE gmtp_core gmtp_hal_mock)
if(NOT MSVC)
  target_link_libraries(test_ccid1 PRIVATE m)
endif()
add_test(NAME core.cc.ccid1 COMMAND test_ccid1)

add_executable(test_ccid2 core/cc/test_ccid2.c)
target_include_directories(test_ccid2 PRIVATE harness)
target_link_libraries(test_ccid2 PRIVATE gmtp_core gmtp_hal_mock)
if(NOT MSVC)
  target_link_libraries(test_ccid2 PRIVATE m)
endif()
add_test(NAME core.cc.ccid2 COMMAND test_ccid2)

add_executable(test_ccid3 core/cc/test_ccid3.c)
target_include_directories(test_ccid3 PRIVATE harness)
target_link_libraries(test_ccid3 PRIVATE gmtp_core gmtp_hal_mock)
if(NOT MSVC)
  target_link_libraries(test_ccid3 PRIVATE m)
endif()
add_test(NAME core.cc.ccid3 COMMAND test_ccid3)

add_executable(test_ccid4 core/cc/test_ccid4.c)
target_include_directories(test_ccid4 PRIVATE harness)
target_link_libraries(test_ccid4 PRIVATE gmtp_core gmtp_hal_mock)
if(NOT MSVC)
  target_link_libraries(test_ccid4 PRIVATE m)
endif()
add_test(NAME core.cc.ccid4 COMMAND test_ccid4)

add_executable(test_relay unit/test_relay.c)
target_include_directories(test_relay PRIVATE harness)
target_link_libraries(test_relay PRIVATE gmtp_core gmtp_hal_mock)
add_test(NAME core.relay COMMAND test_relay)

add_executable(test_addr unit/test_addr.c)
target_include_directories(test_addr PRIVATE harness)
target_link_libraries(test_addr PRIVATE gmtp_core gmtp_hal_mock)
add_test(NAME core.addr COMMAND test_addr)

add_executable(test_core unit/test_core.c)
target_include_directories(test_core PRIVATE harness)
target_link_libraries(test_core PRIVATE gmtp_core gmtp_hal_mock)
add_test(NAME core.instance COMMAND test_core)

add_executable(test_udp unit/test_udp.c)
target_include_directories(test_udp PRIVATE harness)
target_link_libraries(test_udp PRIVATE gmtp_core)
add_test(NAME core.udp_unit COMMAND test_udp)

if(Python3_Interpreter_FOUND)
  add_test(NAME core.udp_profile1_receive
           COMMAND ${Python3_EXECUTABLE}
                   ${CMAKE_CURRENT_SOURCE_DIR}/tools/check-udp-core.py
                   ${CMAKE_CURRENT_SOURCE_DIR}/vectors/gmtp-over-udp/vectors.json
                   ${CMAKE_CURRENT_BINARY_DIR}/udp-core-vectors
                   ${CMAKE_CROSSCOMPILING_EMULATOR} $<TARGET_FILE:test_udp>)
  set_tests_properties(core.udp_profile1_receive PROPERTIES SKIP_RETURN_CODE 77)
endif()

add_executable(fuzz_udp_standalone fuzz/fuzz_udp.c fuzz/standalone_main.c)
target_link_libraries(fuzz_udp_standalone PRIVATE gmtp_core)
add_test(NAME fuzz.udp_standalone
         COMMAND fuzz_udp_standalone -runs=${GMTP_FUZZ_RUNS} -seed=1
                 ${GMTP_VECTORS})

# libgmtp (#64): portable userspace library over UDP Profile 1.
# Built for every hosted runner (Linux, Windows, macOS, FreeBSD, Android
# NDK compile-only). Loopback tests skip (77) when IPv6 or multicast is
# unavailable. Kernel interop via the UDP gateway is issue #65.
set(GMTP_LIBGMTP_ROOT ${REPO_ROOT}/lib/libgmtp)
set(GMTP_REPO_ROOT ${REPO_ROOT})
set(GMTP_LIBGMTP_SHARED OFF)
set(GMTP_LIBGMTP_EXAMPLES ON)
add_subdirectory(${GMTP_LIBGMTP_ROOT} ${CMAKE_CURRENT_BINARY_DIR}/libgmtp)

find_package(Threads REQUIRED)
add_executable(test_libgmtp unit/test_libgmtp.c)
target_include_directories(test_libgmtp PRIVATE harness ${GMTP_LIBGMTP_ROOT}/include
  ${REPO_ROOT}/core/include ${REPO_ROOT}/hal/include)
target_link_libraries(test_libgmtp PRIVATE gmtp Threads::Threads)
add_test(NAME libgmtp.api COMMAND test_libgmtp api)
add_test(NAME libgmtp.loopback_v4 COMMAND test_libgmtp loopback-v4)
add_test(NAME libgmtp.ccid1_negotiate COMMAND test_libgmtp ccid1-negotiate)
add_test(NAME libgmtp.ccid2_negotiate COMMAND test_libgmtp ccid2-negotiate)
add_test(NAME libgmtp.ccid3_negotiate COMMAND test_libgmtp ccid3-negotiate)
add_test(NAME libgmtp.ccid4_negotiate COMMAND test_libgmtp ccid4-negotiate)
add_test(NAME libgmtp.ccid1_active COMMAND test_libgmtp ccid1-active)
add_test(NAME libgmtp.ccid2_active COMMAND test_libgmtp ccid2-active)
add_test(NAME libgmtp.ccid3_active COMMAND test_libgmtp ccid3-active)
add_test(NAME libgmtp.ccid4_active COMMAND test_libgmtp ccid4-active)
add_test(NAME libgmtp.ccid2_pacing COMMAND test_libgmtp ccid2-pacing)
add_test(NAME libgmtp.loopback_v6 COMMAND test_libgmtp loopback-v6)
add_test(NAME libgmtp.mcast_v4 COMMAND test_libgmtp mcast-v4)
add_test(NAME libgmtp.ipv6_only_netns COMMAND test_libgmtp ipv6-only-netns)
set_tests_properties(
  libgmtp.api libgmtp.loopback_v4 libgmtp.loopback_v6
  libgmtp.mcast_v4 libgmtp.ipv6_only_netns libgmtp.ccid1_negotiate
  libgmtp.ccid2_negotiate libgmtp.ccid3_negotiate libgmtp.ccid4_negotiate
  libgmtp.ccid1_active libgmtp.ccid2_active libgmtp.ccid3_active
  libgmtp.ccid4_active libgmtp.ccid2_pacing
  PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)

# relayd (#65): portable user-space relay and IP-100/UDP gateway.
set(GMTP_RELAYD_ROOT ${REPO_ROOT}/relayd)
set(GMTP_RELAYD_DAEMON ON)
add_subdirectory(${GMTP_RELAYD_ROOT} ${CMAKE_CURRENT_BINARY_DIR}/relayd)
add_executable(test_relayd unit/test_relayd.c)
target_include_directories(test_relayd PRIVATE
  harness
  ${GMTP_LIBGMTP_ROOT}/include
  ${GMTP_RELAYD_ROOT}/include
  ${REPO_ROOT}/core/include
  ${REPO_ROOT}/hal/include
  ${REPO_ROOT}/transport/udp)
target_link_libraries(test_relayd PRIVATE gmtp_relayd gmtp Threads::Threads)
add_test(NAME relayd.format COMMAND test_relayd format)
add_test(NAME relayd.config COMMAND test_relayd config)
add_test(NAME relayd.gateway COMMAND test_relayd gateway)
add_test(NAME relayd.topology COMMAND test_relayd topology)
add_test(NAME relayd.control COMMAND test_relayd control)
add_test(NAME relayd.inject COMMAND test_relayd inject)
set_tests_properties(
  relayd.format relayd.config relayd.gateway
  relayd.topology relayd.control relayd.inject
  PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)


# CCID comparative benchmark harness (issue #143). Linux-only flow
# generators and the userspace impairer; the analyser is portable.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(gmtp-bench ${REPO_ROOT}/bench/ccid/tools/gmtp-bench.c)
  target_include_directories(gmtp-bench PRIVATE
    ${GMTP_LIBGMTP_ROOT}/include
    ${REPO_ROOT}/core/include
    ${REPO_ROOT}/hal/include)
  target_link_libraries(gmtp-bench PRIVATE gmtp m)

  add_executable(tcp-bench ${REPO_ROOT}/bench/ccid/tools/tcp-bench.c)
  target_link_libraries(tcp-bench PRIVATE m)

  add_executable(gmtp-impair ${REPO_ROOT}/bench/ccid/tools/impair.c)
endif()

if(NOT WIN32)
  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME ccid_bench.analyze
             COMMAND ${Python3_EXECUTABLE} ${REPO_ROOT}/bench/ccid/analyze.py --self-test)
    add_test(NAME ccid_bench.matrix
             COMMAND ${Python3_EXECUTABLE} ${REPO_ROOT}/bench/ccid/run.py --self-check)
    set_tests_properties(ccid_bench.analyze ccid_bench.matrix
                         PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
  endif()
endif()
