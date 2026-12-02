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

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(GMTP_COVERAGE "Build with coverage instrumentation" OFF)
option(GMTP_LIBFUZZER "Build the libFuzzer target (Clang)" OFF)
set(GMTP_SANITIZE "" CACHE STRING "Sanitizers, e.g. address,undefined")
set(GMTP_FUZZ_RUNS 200000 CACHE STRING "Standalone fuzz mutated runs")

set(REPO_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
set(KERNEL_UAPI ${REPO_ROOT}/linux/patches/host-linux-net-next-latest/include)

if(MSVC)
  add_compile_options(/W4 /WX /wd4996)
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

add_library(gmtp_wire STATIC support/gmtp_wire.c)
target_include_directories(gmtp_wire PUBLIC support)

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
  add_executable(fuzz_wire fuzz/fuzz_wire.c support/gmtp_wire.c)
  target_include_directories(fuzz_wire PRIVATE support)
  target_compile_options(fuzz_wire PRIVATE -fsanitize=fuzzer)
  target_link_options(fuzz_wire PRIVATE -fsanitize=fuzzer)
endif()
