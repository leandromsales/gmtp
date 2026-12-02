# SPDX-License-Identifier: GPL-2.0-only
# Cross toolchain for the GMTP tests: i686 Linux (Debian/Ubuntu i686-linux-gnu-gcc),
# run under qemu-user (i386). Used by scripts/run-cross.sh and CI (#68).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR i686)
set(CMAKE_C_COMPILER i686-linux-gnu-gcc)
set(CMAKE_FIND_ROOT_PATH /usr/i686-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
find_program(GMTP_QEMU NAMES qemu-i386-static qemu-i386)
set(CMAKE_CROSSCOMPILING_EMULATOR ${GMTP_QEMU} -L /usr/i686-linux-gnu)
