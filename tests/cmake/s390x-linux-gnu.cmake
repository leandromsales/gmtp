# SPDX-License-Identifier: GPL-2.0-only
# Cross toolchain for the GMTP tests: s390x Linux (Debian/Ubuntu s390x-linux-gnu-gcc),
# run under qemu-user (s390x). Used by scripts/run-cross.sh and CI (#68).
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR s390x)
set(CMAKE_C_COMPILER s390x-linux-gnu-gcc)
set(CMAKE_FIND_ROOT_PATH /usr/s390x-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
find_program(GMTP_QEMU NAMES qemu-s390x-static qemu-s390x)
set(CMAKE_CROSSCOMPILING_EMULATOR ${GMTP_QEMU} -L /usr/s390x-linux-gnu)
