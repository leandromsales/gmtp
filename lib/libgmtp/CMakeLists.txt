# SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
# libgmtp: portable user-space GMTP-over-UDP Profile 1 library (#64).
#
# Standalone:
#   cmake -S lib/libgmtp -B out/libgmtp && cmake --build out/libgmtp
#   cmake --install out/libgmtp
#
# Or included from tests/CMakeLists.txt (builds the static library + tests).
cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(libgmtp C)
  set(GMTP_LIBGMTP_STANDALONE ON)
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
  set(GMTP_LIBGMTP_STANDALONE OFF)
endif()

option(GMTP_LIBGMTP_SHARED "Also build a shared libgmtp" ${GMTP_LIBGMTP_STANDALONE})
option(GMTP_LIBGMTP_EXAMPLES "Build gmtp-send / gmtp-recv samples" ${GMTP_LIBGMTP_STANDALONE})

if(NOT DEFINED GMTP_LIBGMTP_ROOT)
  set(GMTP_LIBGMTP_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
endif()
if(NOT DEFINED GMTP_REPO_ROOT)
  set(GMTP_REPO_ROOT ${GMTP_LIBGMTP_ROOT}/../..)
endif()

set(GMTP_LIBGMTP_CORE_SOURCES
  ${GMTP_REPO_ROOT}/core/wire/wire.c
  ${GMTP_REPO_ROOT}/core/util/hash.c
  ${GMTP_REPO_ROOT}/core/util/addr.c
  ${GMTP_REPO_ROOT}/transport/udp/gmtp_udp.c
  ${GMTP_REPO_ROOT}/core/core.c
  ${GMTP_REPO_ROOT}/core/fsm/fsm.c
  ${GMTP_REPO_ROOT}/core/relay/relay.c
  ${GMTP_REPO_ROOT}/core/cc/mcc/mcc_equation.c
  ${GMTP_REPO_ROOT}/core/cc/mcc/mcc.c
  ${GMTP_REPO_ROOT}/core/cc/ucc/ucc.c
  ${GMTP_REPO_ROOT}/core/cc/cc.c
  ${GMTP_REPO_ROOT}/core/cc/cc_math.c
  ${GMTP_REPO_ROOT}/core/cc/cc_wire.c
  ${GMTP_REPO_ROOT}/core/cc/ccid0/ccid0.c
  ${GMTP_REPO_ROOT}/core/cc/ccid1/ccid1.c
  ${GMTP_REPO_ROOT}/core/cc/ccid2/ccid2.c
  ${GMTP_REPO_ROOT}/core/cc/ccid3/ccid3.c
  ${GMTP_REPO_ROOT}/core/cc/ccid4/ccid4.c
  ${GMTP_REPO_ROOT}/hal/userspace/gmtp_hal_libc.c
)
set(GMTP_LIBGMTP_LIB_SOURCES
  ${GMTP_LIBGMTP_ROOT}/src/libgmtp.c
  ${GMTP_LIBGMTP_ROOT}/src/loop.c
)
if(WIN32)
  list(APPEND GMTP_LIBGMTP_LIB_SOURCES
       ${GMTP_LIBGMTP_ROOT}/backends/winsock/udp.c)
else()
  list(APPEND GMTP_LIBGMTP_LIB_SOURCES
       ${GMTP_LIBGMTP_ROOT}/backends/posix/udp.c)
endif()

set(GMTP_LIBGMTP_PUBLIC_INCLUDES
  ${GMTP_LIBGMTP_ROOT}/include
)
set(GMTP_LIBGMTP_PRIVATE_INCLUDES
  ${GMTP_LIBGMTP_ROOT}/src
  ${GMTP_REPO_ROOT}/core/include
  ${GMTP_REPO_ROOT}/hal/include
  ${GMTP_REPO_ROOT}/hal/userspace
  ${GMTP_REPO_ROOT}/transport/udp
)

function(gmtp_libgmtp_configure tgt)
  target_sources(${tgt} PRIVATE
    ${GMTP_LIBGMTP_CORE_SOURCES} ${GMTP_LIBGMTP_LIB_SOURCES})
  target_include_directories(${tgt}
    PUBLIC
      $<BUILD_INTERFACE:${GMTP_LIBGMTP_ROOT}/include>
      $<INSTALL_INTERFACE:include>
    PRIVATE
      ${GMTP_LIBGMTP_PRIVATE_INCLUDES})
  if(WIN32)
    target_link_libraries(${tgt} PUBLIC ws2_32)
    target_compile_definitions(${tgt} PRIVATE _WIN32_WINNT=0x0600)
  endif()
  set_target_properties(${tgt} PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS OFF
    OUTPUT_NAME gmtp
    VERSION 0.1.0
    SOVERSION 0)
endfunction()

add_library(gmtp STATIC)
gmtp_libgmtp_configure(gmtp)
add_library(gmtp::gmtp ALIAS gmtp)

if(GMTP_LIBGMTP_SHARED)
  add_library(gmtp_shared SHARED)
  gmtp_libgmtp_configure(gmtp_shared)
  set_target_properties(gmtp_shared PROPERTIES
    WINDOWS_EXPORT_ALL_SYMBOLS ON
    ARCHIVE_OUTPUT_NAME gmtp_import)
  add_library(gmtp::gmtp_shared ALIAS gmtp_shared)
endif()

if(GMTP_LIBGMTP_EXAMPLES)
  add_executable(gmtp-send ${GMTP_LIBGMTP_ROOT}/examples/gmtp-send.c)
  add_executable(gmtp-recv ${GMTP_LIBGMTP_ROOT}/examples/gmtp-recv.c)
  target_link_libraries(gmtp-send PRIVATE gmtp)
  target_link_libraries(gmtp-recv PRIVATE gmtp)
  target_include_directories(gmtp-send PRIVATE ${GMTP_LIBGMTP_PUBLIC_INCLUDES})
  target_include_directories(gmtp-recv PRIVATE ${GMTP_LIBGMTP_PUBLIC_INCLUDES})
endif()

include(GNUInstallDirs)
install(TARGETS gmtp
  EXPORT gmtpTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET gmtp_shared)
  install(TARGETS gmtp_shared
    EXPORT gmtpTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES ${GMTP_LIBGMTP_ROOT}/include/gmtp/libgmtp.h
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/gmtp)
if(GMTP_LIBGMTP_EXAMPLES)
  install(TARGETS gmtp-send gmtp-recv
          RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

set(GMTP_PKGCONFIG_PREFIX ${CMAKE_INSTALL_PREFIX})
set(GMTP_PKGCONFIG_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
set(GMTP_PKGCONFIG_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
if(WIN32)
  set(GMTP_PKGCONFIG_LIBS_PRIVATE "-lws2_32")
else()
  set(GMTP_PKGCONFIG_LIBS_PRIVATE "")
endif()
configure_file(${GMTP_LIBGMTP_ROOT}/libgmtp.pc.in
               ${CMAKE_CURRENT_BINARY_DIR}/libgmtp.pc @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/libgmtp.pc
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)
install(EXPORT gmtpTargets
        NAMESPACE gmtp::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/gmtp)
