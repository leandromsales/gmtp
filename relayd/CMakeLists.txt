# SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
# Portable gmtp-relayd daemon and library (#65).
#
#   cmake -S relayd -B out/relayd && cmake --build out/relayd
# Or included from tests/CMakeLists.txt.
cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(gmtp_relayd C)
  set(GMTP_RELAYD_STANDALONE ON)
  set(CMAKE_C_STANDARD 11)
  set(CMAKE_C_STANDARD_REQUIRED ON)
  set(CMAKE_C_EXTENSIONS OFF)
  if(MSVC)
    add_compile_options(/W4 /WX /wd4996 /wd4200)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  else()
    add_compile_options(-Wall -Wextra -Wpedantic -Werror -Wshadow
                        -Wstrict-prototypes -Wmissing-prototypes)
  endif()
else()
  set(GMTP_RELAYD_STANDALONE OFF)
endif()

option(GMTP_RELAYD_DAEMON "Build the gmtp-relayd executable" ON)

if(NOT DEFINED GMTP_RELAYD_ROOT)
  set(GMTP_RELAYD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
endif()
if(NOT DEFINED GMTP_REPO_ROOT)
  set(GMTP_REPO_ROOT ${GMTP_RELAYD_ROOT}/..)
endif()

set(GMTP_RELAYD_SOURCES
  ${GMTP_RELAYD_ROOT}/src/relayd.c
  ${GMTP_RELAYD_ROOT}/src/config.c
  ${GMTP_RELAYD_ROOT}/src/metrics.c
  ${GMTP_RELAYD_ROOT}/src/gateway_translate.c
  ${GMTP_REPO_ROOT}/core/relay/relay.c
)
if(WIN32)
  list(APPEND GMTP_RELAYD_SOURCES ${GMTP_RELAYD_ROOT}/backends/winsock/net.c)
else()
  list(APPEND GMTP_RELAYD_SOURCES ${GMTP_RELAYD_ROOT}/backends/posix/net.c)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  list(APPEND GMTP_RELAYD_SOURCES
       ${GMTP_REPO_ROOT}/os/linux/userspace/gateway_rawip.c)
else()
  list(APPEND GMTP_RELAYD_SOURCES ${GMTP_RELAYD_ROOT}/src/gateway_stub.c)
endif()

add_library(gmtp_relayd STATIC ${GMTP_RELAYD_SOURCES})
target_include_directories(gmtp_relayd
  PUBLIC
    ${GMTP_RELAYD_ROOT}/include
  PRIVATE
    ${GMTP_RELAYD_ROOT}/src
    ${GMTP_REPO_ROOT}/core/include
    ${GMTP_REPO_ROOT}/hal/include
    ${GMTP_REPO_ROOT}/transport/udp
    ${GMTP_REPO_ROOT}/lib/libgmtp/include)
# The core relay table needs a HAL. When built from tests/, the mock is
# already a target; in a standalone build, compile it here.
if(TARGET gmtp_hal_mock)
  target_link_libraries(gmtp_relayd PUBLIC gmtp_hal_mock)
else()
  add_library(gmtp_hal_mock STATIC ${GMTP_REPO_ROOT}/hal/mock/gmtp_hal_mock.c)
  target_include_directories(gmtp_hal_mock PUBLIC
    ${GMTP_REPO_ROOT}/hal/include ${GMTP_REPO_ROOT}/hal/mock)
  target_link_libraries(gmtp_relayd PUBLIC gmtp_hal_mock)
endif()
if(TARGET gmtp)
  target_link_libraries(gmtp_relayd PUBLIC gmtp)
else()
  set(GMTP_LIBGMTP_ROOT ${GMTP_REPO_ROOT}/lib/libgmtp)
  set(GMTP_LIBGMTP_SHARED OFF)
  set(GMTP_LIBGMTP_EXAMPLES OFF)
  add_subdirectory(${GMTP_LIBGMTP_ROOT} ${CMAKE_CURRENT_BINARY_DIR}/libgmtp)
  target_link_libraries(gmtp_relayd PUBLIC gmtp)
endif()
find_package(Threads REQUIRED)
target_link_libraries(gmtp_relayd PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(gmtp_relayd PUBLIC ws2_32)
endif()
set_target_properties(gmtp_relayd PROPERTIES
  C_STANDARD 11
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS OFF)
add_library(gmtp::relayd ALIAS gmtp_relayd)

if(GMTP_RELAYD_DAEMON)
  add_executable(gmtp-relayd ${GMTP_RELAYD_ROOT}/src/main.c)
  target_link_libraries(gmtp-relayd PRIVATE gmtp_relayd)
  target_include_directories(gmtp-relayd PRIVATE
    ${GMTP_RELAYD_ROOT}/include ${GMTP_REPO_ROOT}/hal/include)
endif()
