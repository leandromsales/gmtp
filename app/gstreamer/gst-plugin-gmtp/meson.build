# SPDX-License-Identifier: AGPL-3.0-only
# Meson build for gst-plugin-gmtp (#66, #19).
# Autotools remains available for the Linux kernel QEMU demo
# (app/gstreamer/demo/run-qemu-demo.sh), which loads src/.libs/libgstgmtp.so.
project('gst-plugin-gmtp', 'c',
  version: '0.5.0',
  meson_version: '>=1.0.0',
  default_options: ['c_std=c11', 'warning_level=2', 'werror=true'])

cc = meson.get_compiler('c')
host_os = host_machine.system()

gst_dep = dependency('gstreamer-1.0', version: '>=1.20')
gst_base_dep = dependency('gstreamer-base-1.0', version: '>=1.20')
gst_app_dep = dependency('gstreamer-app-1.0', version: '>=1.20',
  required: get_option('libgmtp').enabled())

cdata = configuration_data()
cdata.set_quoted('VERSION', meson.project_version())
cdata.set_quoted('PACKAGE', 'gst-plugin-gmtp')
cdata.set_quoted('GST_LICENSE', 'AGPL')
cdata.set_quoted('GST_PACKAGE_NAME', 'gst-plugin-gmtp')
cdata.set_quoted('GST_PACKAGE_ORIGIN', 'https://github.com/leandromsales/gmtp')
configure_file(output: 'config.h', configuration: cdata)

c_args = ['-DHAVE_CONFIG_H']
if host_os != 'windows'
  c_args += ['-D_GNU_SOURCE']
endif
# GCC/Clang accept -Wno-*; MSVC rejects them as invalid numeric arguments.
c_args += cc.get_supported_arguments(['-Wno-unused-parameter'])
inc = include_directories('.', 'src', '../../include')
deps = [gst_dep, gst_base_dep]
plugin_src = files(
  'src/gstgmtpplugin.c',
  'src/gstgmtp.c',
  'src/gstgmtpserversink.c',
  'src/gstgmtpserversrc.c',
  'src/gstgmtpclientsink.c',
  'src/gstgmtpclientsrc.c',
)

# Portable libgmtp (GMTP-over-UDP) backend. Built into the plugin so the
# .so does not need a separate libgmtp install (QEMU chroot, Windows, etc.).
want_libgmtp = get_option('libgmtp')
have_libgmtp = not want_libgmtp.disabled()
if have_libgmtp
  libgmtp_src = files(
    '../../../lib/libgmtp/src/libgmtp.c',
    '../../../lib/libgmtp/src/loop.c',
    '../../../core/wire/wire.c',
    '../../../core/util/hash.c',
    '../../../core/util/addr.c',
    '../../../transport/udp/gmtp_udp.c',
    '../../../core/core.c',
    '../../../core/fsm/fsm.c',
    '../../../core/relay/relay.c',
    '../../../core/cc/mcc/mcc_equation.c',
    '../../../core/cc/mcc/mcc.c',
    '../../../core/cc/ucc/ucc.c',
    '../../../core/cc/cc.c',
    '../../../core/cc/cc_math.c',
    '../../../core/cc/cc_wire.c',
    '../../../core/cc/ccid0/ccid0.c',
    '../../../core/cc/ccid1/ccid1.c',
    '../../../core/cc/ccid2/ccid2.c',
    '../../../core/cc/ccid3/ccid3.c',
    '../../../core/cc/ccid4/ccid4.c',
    '../../../hal/userspace/gmtp_hal_libc.c',
  )
  libgmtp_inc = include_directories(
    '../../../lib/libgmtp/include',
    '../../../lib/libgmtp/src',
    '../../../core/include',
    '../../../hal/include',
    '../../../hal/userspace',
    '../../../transport/udp',
  )
  libgmtp_args = []
  libgmtp_deps = []
  if host_os == 'windows'
    libgmtp_src += files('../../../lib/libgmtp/backends/winsock/udp.c')
    libgmtp_deps += cc.find_library('ws2_32')
    libgmtp_args += ['-D_WIN32_WINNT=0x0600']
  else
    libgmtp_src += files('../../../lib/libgmtp/backends/posix/udp.c')
  endif
  libgmtp_static = static_library('gmtp_plugin',
    libgmtp_src,
    include_directories: libgmtp_inc,
    dependencies: libgmtp_deps,
    c_args: libgmtp_args,
    pic: true)
  deps += declare_dependency(
    link_with: libgmtp_static,
    include_directories: libgmtp_inc,
    dependencies: libgmtp_deps)
  plugin_src += files('src/gstgmtp_udp.c')
  c_args += ['-DHAVE_LIBGMTP']
endif

# Linux kernel SOCK_GMTP backend. The uapi header (app/include/gmtp.h) is
# userspace-only and has no kernel-header dependency; the backend is still
# limited to Linux because other kernels do not implement SOCK_GMTP.
want_kernel = get_option('kernel')
have_kernel = host_os == 'linux' and not want_kernel.disabled()
if want_kernel.enabled() and host_os != 'linux'
  error('The kernel backend is only available on Linux')
endif
if have_kernel
  plugin_src += files('src/gstgmtp_kernel.c')
  c_args += ['-DHAVE_GMTP_KERNEL']
endif

if not have_libgmtp and not have_kernel
  error('At least one backend (libgmtp or kernel) must be enabled')
endif

plugin = shared_module('gstgmtp',
  plugin_src,
  include_directories: inc,
  dependencies: deps,
  c_args: c_args,
  name_prefix: host_os == 'windows' ? '' : 'lib',
  install: true)

gst_inspect = find_program('gst-inspect-1.0', required: false)
plugin_dir = meson.current_build_dir()
test_env = environment()
test_env.set('GST_PLUGIN_PATH', plugin_dir)
test_env.set('GST_REGISTRY', meson.current_build_dir() / 'test-registry.bin')

if gst_inspect.found()
  test('gst-inspect-gmtp', gst_inspect,
    args: ['gmtp'],
    env: test_env)
endif

if have_libgmtp and gst_app_dep.found()
  test_deps = [gst_dep, gst_base_dep, gst_app_dep]
  if host_os == 'windows'
    test_deps += cc.find_library('ws2_32')
  endif
  test_udp = executable('test-gmtp-udp-loopback',
    'tests/test-gmtp-udp-loopback.c',
    include_directories: inc,
    dependencies: test_deps,
    c_args: c_args)
  test('gmtp-udp-loopback', test_udp,
    env: test_env,
    timeout: 30)
endif
