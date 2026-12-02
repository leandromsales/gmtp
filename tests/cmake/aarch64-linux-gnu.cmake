# SPDX-License-Identifier: GPL-2.0-only
# Cross toolchain for the GMTP tests: aarch64 Linux (Debian/Ubuntu aarch64-linux-gnu-gcc),
# run under qemu-user (aarch64). Used by scripts/run-cross.sh and CI (#68).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
find_program(GMTP_QEMU NAMES qemu-aarch64-static qemu-aarch64)
set(CMAKE_CROSSCOMPILING_EMULATOR ${GMTP_QEMU} -L /usr/aarch64-linux-gnu)
