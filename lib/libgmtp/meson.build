# SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
# Meson wrapper for libgmtp (#64). Prefer the CMake project for the
# full install/pkg-config/export surface; this file builds the same
# sources so Meson-based consumers can wrap the library.
project('libgmtp', 'c',
  version: '0.1.0',
  default_options: ['c_std=c11', 'warning_level=3', 'werror=true'])

inc = include_directories(
  'include',
  'src',
  '../../core/include',
  '../../hal/include',
  '../../hal/userspace',
  '../../transport/udp',
)

core_src = files(
  '../../core/wire/wire.c',
  '../../core/util/hash.c',
  '../../core/util/addr.c',
  '../../transport/udp/gmtp_udp.c',
  '../../core/core.c',
  '../../core/fsm/fsm.c',
  '../../core/relay/relay.c',
  '../../core/cc/mcc/mcc_equation.c',
  '../../core/cc/mcc/mcc.c',
  '../../core/cc/ucc/ucc.c',
  '../../core/cc/cc.c',
  '../../core/cc/cc_math.c',
  '../../core/cc/cc_wire.c',
  '../../core/cc/ccid0/ccid0.c',
  '../../core/cc/ccid1/ccid1.c',
  '../../core/cc/ccid2/ccid2.c',
  '../../core/cc/ccid3/ccid3.c',
  '../../core/cc/ccid4/ccid4.c',
  '../../hal/userspace/gmtp_hal_libc.c',
  'src/libgmtp.c',
  'src/loop.c',
)

cc = meson.get_compiler('c')
if host_machine.system() == 'windows'
  core_src += files('backends/winsock/udp.c')
  deps = [cc.find_library('ws2_32')]
  cargs = ['-D_WIN32_WINNT=0x0600']
else
  core_src += files('backends/posix/udp.c')
  deps = []
  cargs = []
endif

lib = both_libraries('gmtp', core_src,
  include_directories: inc,
  dependencies: deps,
  c_args: cargs,
  install: true,
  version: '0.1.0',
  soversion: '0')

install_headers('include/gmtp/libgmtp.h', subdir: 'gmtp')

pkg = import('pkgconfig')
pkg.generate(lib,
  name: 'libgmtp',
  description: 'Portable GMTP-over-UDP Profile 1 library',
  url: 'https://github.com/leandromsales/gmtp')

executable('gmtp-send', 'examples/gmtp-send.c',
  link_with: lib.get_static_lib(),
  include_directories: include_directories('include'),
  install: true)
executable('gmtp-recv', 'examples/gmtp-recv.c',
  link_with: lib.get_static_lib(),
  include_directories: include_directories('include'),
  install: true)
