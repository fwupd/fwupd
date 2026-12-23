project(
  'fwupd',
  'c',
  'rust',
  version: '2027.0',
  license: 'LGPL-2.1-or-later',
  meson_version: '>=0.63.0', # limited by RHEL-9
  default_options: ['warning_level=2', 'c_std=c17', 'rust_std=2021'],
)

if host_machine.system() == 'android'
  add_project_link_arguments(
    '-lc++abi',
    '-lc++_static',
    language: ['c', 'cpp'],
  )
endif


fwupd_version = meson.project_version()
varr = fwupd_version.split('.')
fwupd_major_version = varr[0]
fwupd_minor_version = varr[1]

conf = configuration_data()
conf.set('MAJOR_VERSION', fwupd_major_version)
conf.set('MINOR_VERSION', fwupd_minor_version)
conf.set_quoted('PACKAGE_VERSION', fwupd_version)

# get source version, falling back to package version
source_version = fwupd_version
git = find_program(
  'git',
  required: false,
)
tag = false
if git.found()
  source_version = run_command(
    [git, 'describe'],
    check: false,
  ).stdout().strip()
  if source_version == ''
    source_version = fwupd_version
  endif
  tag = run_command(
    [git, 'describe', '--exact-match'],
    check: false,
  ).returncode() == 0
endif
conf.set_quoted('SOURCE_VERSION', source_version)

# libtool versioning - this applies to libfwupd
#
# See http://sources.redhat.com/autobook/autobook/autobook_91.html#SEC91 for details
#
# - If interfaces have been changed or added, but binary compatibility
#   has been preserved, change:
#      CURRENT += 1
#      REVISION = 0
#      AGE += 1
# - If binary compatibility has been broken (eg removed or changed
#   interfaces), change:
#      CURRENT += 1
#      REVISION = 0
#      AGE = 0
# - If the interface is the same as the previous version, but bugs are
#   fixed, change:
#      REVISION += 1
libfwupd_lt_current = '3'
libfwupd_lt_revision = '0'
libfwupd_lt_age = '0'
libfwupd_lt_version = '@0@.@1@.@2@'.format(
  libfwupd_lt_current,
  libfwupd_lt_age,
  libfwupd_lt_revision,
)

# get supported warning flags
warning_flags = [
  '-Wfatal-errors',
  '-Waggregate-return',
  '-Wunused',
  '-Warray-bounds',
  '-Wcast-align',
  '-Wclobbered',
  '-Wdeclaration-after-statement',
  '-Wdiscarded-qualifiers',
  '-Wduplicated-branches',
  '-Wduplicated-cond',
  '-Wempty-body',
  '-Wfloat-equal',
  '-Wformat=2',
  '-Wformat-nonliteral',
  '-Wformat-security',
  '-Wformat-signedness',
  '-Wignored-qualifiers',
  '-Wimplicit-function-declaration',
  '-Wimplicit-int',
  '-Wincompatible-pointer-types',
  '-Winit-self',
  '-Wint-conversion',
  '-Wlogical-op',
  '-Wmaybe-uninitialized',
  '-Wmissing-declarations',
  '-Wmissing-format-attribute',
  '-Wmissing-include-dirs',
  '-Wmissing-noreturn',
  '-Wmissing-parameter-type',
  '-Wmissing-prototypes',
  '-Wnested-externs',
  '-Wno-cast-function-type',
  '-Wno-unknown-pragmas',
  '-Wno-missing-field-initializers',
  '-Wno-missing-noreturn',
  '-Wno-unused-parameter',
  '-Wno-nonnull-compare',
  '-Wold-style-definition',
  '-Woverride-init',
  '-Wpointer-arith',
  '-Wredundant-decls',
  '-Wreturn-type',
  '-Wshadow',
  '-Wsign-compare',
  '-Wstrict-aliasing',
  '-Wstrict-prototypes',
  '-Wswitch-default',
  '-Wtype-limits',
  '-Wundef',
  '-Wuninitialized',
  '-Wunused-but-set-variable',
  '-Wunused-variable',
  '-Wvla',
  '-Wwrite-strings',
]
static_analysis = get_option('static_analysis') and host_machine.system() != 'windows'
if static_analysis
  warning_flags += [
    '-fanalyzer',
    '-Wno-analyzer-fd-double-close',
    '-Wno-analyzer-null-dereference',
    '-Wno-analyzer-use-of-uninitialized-value',
  ]
endif
cc = meson.get_compiler('c')
add_project_arguments(
  cc.get_supported_arguments(warning_flags),
  language: 'c',
)

# FIXME: really ugly trick to make glib set `G_ANALYZER_NORETURN` to something that GCC
# can understand. Otherwise, GCC analyzer will complain a lot because it thinks that
# `g_assert_nonnull()` doesn't affect control flow.
if static_analysis
  add_project_arguments(
    ['-D__COVERITY__'],
    language: 'c',
  )
endif

if not meson.is_cross_build()
  add_project_arguments(
    '-fstack-protector-strong',
    language: 'c',
  )

  # unsupported flags are dropped, e.g. -fcf-protection is x86-only and -mbranch-protection is
  # the arm64 equivalent; -fcf-protection also matches the -z ibt,shstk link arguments below
  hardening_flags = [
    '-fstack-clash-protection',
    '-fcf-protection',
    '-mbranch-protection=standard',
    '-ftrivial-auto-var-init=zero',
  ]
  add_project_arguments(
    cc.get_supported_arguments(hardening_flags),
    language: 'c',
  )
endif

if cc.get_id() == 'msvc'
  error('MSVC is not supported as it does not support __attribute__((cleanup))')
endif

# ensure tests do not fail because of locale specific decimal separators (e.g. when comparing
# outputs with `diff`)
add_test_setup(
  'default',
  env: {
    'G_DEBUG': 'fatal-criticals',
    'LANG': 'C.UTF-8',
    'LC_ALL': 'C.UTF-8',
    'LSAN_OPTIONS': 'suppressions=@0@'.format(
      meson.current_source_dir() / 'data' / 'tests' / 'lsan-suppressions.txt'
    ),
    'PYTHONWARNINGS': 'ignore::DeprecationWarning:gi.events',
  },
  is_default: true,
)

# enable full RELRO where possible
# FIXME: until https://github.com/mesonbuild/meson/issues/1140 is fixed
global_link_args = []
test_link_args = ['-Wl,-z,relro', '-Wl,-z,now', '-Wl,-z,ibt,-z,shstk']

# environ is defined in crt1.o on FreeBSD, which the Rust std references
if host_machine.system() != 'freebsd'
  test_link_args += '-Wl,-z,defs'
endif
foreach arg : test_link_args
  if cc.has_link_argument(arg)
    global_link_args += arg
  endif
endforeach
add_project_link_arguments(
  global_link_args,
  language: 'c',
)

add_project_arguments(
  '-DFWUPD_COMPILATION',
  language: 'c',
)

# Needed for realpath(), syscall(), cfmakeraw(), etc.
add_project_arguments(
  '-D_DEFAULT_SOURCE',
  language: 'c',
)

# needed for symlink() and BYTE_ORDER
add_project_arguments(
  '-D_BSD_SOURCE',
  language: 'c',
)
add_project_arguments(
  '-D__BSD_VISIBLE',
  language: 'c',
)

# needed for memfd_create()
add_project_arguments(
  '-D_GNU_SOURCE',
  language: 'c',
)

# needed for memmem()
add_project_arguments(
  '-D_DARWIN_C_SOURCE=900000',
  language: 'c',
)

# sanity check
if get_option('build') == 'dbus'
  if host_machine.system() in ['windows', 'darwin']
    error('the D-Bus daemon requires a system bus, use -Dbuild=standalone instead')
  endif
  build_standalone = true
  build_daemon = 'dbus'
elif get_option('build') == 'binder'
  build_standalone = true
  build_daemon = 'binder'
elif get_option('build') == 'standalone'
  build_standalone = true
  build_daemon = 'none'
elif get_option('build') == 'library'
  build_standalone = false
  build_daemon = 'none'
endif

prefix = get_option('prefix')

bindir = join_paths(prefix, get_option('bindir'))
libdir = join_paths(prefix, get_option('libdir'))
libexecdir = join_paths(prefix, get_option('libexecdir'))
#this ends up in compiled code, ignore prefix
if host_machine.system() == 'windows'
  # require Windows 8+ for GetFirmwareType() and other modern APIs
  add_project_arguments(
    '-D_WIN32_WINNT=0x0602',
    language: 'c',
  )
  sysconfdir = get_option('sysconfdir')
  localstatedir = get_option('localstatedir')
  datadir = get_option('datadir')
  includedir = get_option('includedir')
  installed_test_bindir = get_option('libexecdir')
  installed_test_datadir = get_option('datadir')
  daemon_dir = get_option('libexecdir')
else
  datadir = join_paths(prefix, get_option('datadir'))
  includedir = join_paths(prefix, get_option('includedir'))
  sysconfdir = join_paths(prefix, get_option('sysconfdir'))
  localstatedir = join_paths(prefix, get_option('localstatedir'))
  if host_machine.system() == 'android'
    datadir = join_paths(prefix, 'usr/share')
    localstatedir = '/data/vendor/fwupd'
  endif
  installed_test_bindir = join_paths(libexecdir, 'installed-tests', meson.project_name())
  installed_test_datadir = join_paths(datadir, 'installed-tests', meson.project_name())
  daemon_dir = join_paths(libexecdir, 'fwupd')
endif
mandir = join_paths(prefix, get_option('mandir'))
localedir = join_paths(prefix, get_option('localedir'))

diffcmd = find_program('diff')
glib = dependency(
  'glib-2.0',
  version: '>= 2.80.0',
  include_type: 'system',
)
# gettext() is in a separate libintl with e.g. musl or uClibc-ng
intl = dependency(
  'intl',
  required: false,
)
gio = dependency(
  'gio-2.0',
  version: '>= 2.80.0',
)
giounix = dependency(
  'gio-unix-2.0',
  version: '>= 2.80.0',
  required: build_daemon == 'dbus',
)
if giounix.found()
  conf.set('HAVE_GIO_UNIX', '1')
endif
gmodule = dependency('gmodule-2.0')
if host_machine.system() in ['linux', 'android']
  conf.set('HAVE_UDEV', '1')
endif
if get_option('udev_hotplug')
  conf.set('HAVE_UDEV_HOTPLUG', '1')
endif
if build_standalone
  bluez = get_option('bluez').disable_auto_if(host_machine.system() != 'linux')
  if bluez.allowed()
    conf.set('HAVE_BLUEZ', '1')
  endif
  host_cpu = host_machine.cpu_family()
  conf.set_quoted('HOST_CPU_FAMILY', host_cpu)
  libxmlb = dependency(
    'xmlb',
    version: '>= 0.3.19',
    fallback: ['libxmlb', 'libxmlb_dep'],
  )
  if libxmlb.version().version_compare('< 0.3.30')
    warning('libxmlb >= 0.3.30 is strongly recommended for speed and security')
  endif
  if libxmlb.get_variable('zstd') == 'true'
    lvfs_metadata_format = 'zst'
  elif libxmlb.get_variable('lzma') == 'true'
    lvfs_metadata_format = 'xz'
  else
    lvfs_metadata_format = 'gz'
  endif
  conf.set_quoted('FU_LVFS_METADATA_FORMAT', lvfs_metadata_format)

  # FreeBSD is missing some libusb symbols
  libusb = dependency(
    'libusb-1.0',
    version: '>= 1.0.27',
  )
  conf.set_quoted('LIBUSB_VERSION', libusb.version())
  if libusb.type_name() == 'internal'
    conf.set('HAVE_LIBUSB_SET_OPTION', '1')
    conf.set('HAVE_LIBUSB_INIT_CONTEXT', '1')
    conf.set('HAVE_LIBUSB_GET_PARENT', '1')
    conf.set('HAVE_LIBUSB_WRAP_SYS_DEVICE', '1')
  else
    if cc.has_header_symbol(
      'libusb.h',
      'libusb_set_option',
      dependencies: libusb,
    )
      conf.set('HAVE_LIBUSB_SET_OPTION', '1')
    endif
    if cc.has_header_symbol(
      'libusb.h',
      'libusb_init_context',
      dependencies: libusb,
    )
      conf.set('HAVE_LIBUSB_INIT_CONTEXT', '1')
    elif build_daemon != 'none'
      error('libusb_init_context (libusb >= 1.0.27) is needed when building the daemon')
    endif
    if cc.has_header_symbol(
      'libusb.h',
      'libusb_get_parent',
      dependencies: libusb,
    )
      conf.set('HAVE_LIBUSB_GET_PARENT', '1')
    endif
    # See https://github.com/freebsd/freebsd-src/commit/f84a0da4e0608a970c775f3d605f8de2b0b8d322
    if not cc.has_member(
      'struct libusb_bos_descriptor',
      'bNumDeviceCaps',
      prefix: '#include <libusb.h>',
      dependencies: libusb,
    )
      conf.set('HAVE_LIBUSB_BOS_BNUM_DEVICE_CAPABILITIES', '1')
    endif
    if cc.has_header_symbol(
      'libusb.h',
      'libusb_wrap_sys_device',
      dependencies: libusb,
    )
      conf.set('HAVE_LIBUSB_WRAP_SYS_DEVICE', '1')
    endif
  endif

  readline = dependency(
    'readline',
    required: get_option('readline'),
  )
  if readline.found() and get_option('readline').allowed()
    conf.set('HAVE_READLINE', '1')
  endif
  sqlite = dependency('sqlite3')
  if sqlite.found()
    conf.set('HAVE_SQLITE', '1')
  endif
  passim = dependency(
    'passim',
    version: '>= 0.1.6',
    required: get_option('passim'),
    fallback: ['passim', 'passim_dep'],
  )
  if passim.found()
    conf.set('HAVE_PASSIM', '1')
  endif
endif
libblkid = dependency(
  'blkid',
  required: get_option('blkid'),
)
if libblkid.found()
  conf.set('HAVE_BLKID', '1')
endif
valgrind = dependency(
  'valgrind',
  required: get_option('valgrind'),
)
libcurl = dependency(
  'libcurl',
  version: '>= 7.62.0',
)
libdrm = dependency(
  'libdrm',
  required: get_option('libdrm'),
)
if libdrm.found()
  conf.set('HAVE_LIBDRM', '1')
endif
polkit = dependency(
  'polkit-gobject-1',
  version: '>= 0.103',
  required: get_option('polkit').disable_auto_if(host_machine.system() != 'linux'),
)
if polkit.found()
  conf.set('HAVE_POLKIT', '1')
  if polkit.version().version_compare('>= 0.114')
    conf.set('HAVE_POLKIT_0_114', '1')
  endif
  conf.set_quoted(
    'POLKIT_ACTIONDIR',
    polkit.get_variable(
      pkgconfig: 'actiondir'
    ),
  )
endif
if build_daemon != 'none'
  if not polkit.found()
    warning('Polkit is disabled, the daemon will allow ALL client actions')
  endif
endif
libm = cc.find_library(
  'm',
  required: false,
)
zlib = dependency('zlib')
libmnl = dependency(
  'libmnl',
  required: get_option('libmnl'),
)

fs = import('fs')

# look for usb.ids in both of the Debian and Fedora locations,
# and fall back to the system datadir in case we're building in a venv or prefix
vendor_ids_dir = get_option('vendor_ids_dir')
if vendor_ids_dir == ''
  vendor_ids_dir = join_paths(datadir, 'misc')
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    vendor_ids_dir = join_paths(datadir, 'hwdata')
  endif
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    vendor_ids_dir = '/usr/share/hwdata'
  endif
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    vendor_ids_dir = '/usr/local/share/hwdata'
  endif
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    vendor_ids_dir = '/usr/share/misc'
  endif
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    vendor_ids_dir = '/usr/local/var/homebrew/linked/usb.ids/share/misc'
  endif
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    vendor_ids_dir = '/opt/homebrew/share/misc'
  endif
  if not fs.is_file(join_paths(vendor_ids_dir, 'usb.ids'))
    error('could not auto-detect -Dvendor_ids_dir=')
  endif
endif
conf.set_quoted('FWUPD_DATADIR_VENDOR_IDS', vendor_ids_dir)

bashcomp = dependency(
  'bash-completion',
  required: false,
)
python3path = get_option('python')
if python3path == ''
  python3 = import('python').find_installation('python3')
else
  python3 = find_program(python3path)
endif

gnutls = dependency(
  'gnutls',
  version: '>= 3.6.0',
  required: get_option('gnutls'),
)
if gnutls.found()
  conf.set('HAVE_GNUTLS', '1')
  if cc.has_header_symbol(
    'gnutls/gnutls.h',
    'GNUTLS_SIGN_MLDSA87',
    dependencies: gnutls,
  )
    conf.set('HAVE_GNUTLS_PQC', '1')
  endif
endif

libcrypto = dependency(
  'libcrypto',
  required: get_option('openssl'),
)
if libcrypto.found()
  conf.set('HAVE_LIBCRYPTO', '1')
  # cannot probe a subproject, but the bundled version only has ASN1_STRING_length()
  if libcrypto.type_name() != 'internal' and cc.has_function(
    'ASN1_STRING_get_length',
    prefix: '#include <openssl/asn1.h>',
    dependencies: libcrypto,
  )
    conf.set('HAVE_ASN1_STRING_GET_LENGTH', '1')
  endif
endif

# prefer GnuTLS for jcat, but fall back to OpenSSL
if gnutls.found()
  jcat_crypto = 'gnutls'
  conf.set('USE_JCAT_GNUTLS', '1')
elif libcrypto.found()
  jcat_crypto = 'libcrypto'
  conf.set('USE_JCAT_LIBCRYPTO', '1')
else
  jcat_crypto = 'none'
endif

if build_daemon == 'binder'
  ndk_arch_dir = meson.get_external_property('android_ndk_sysroot_arch')
  ndk_sysroot_lib = '/opt/android/android-ndk-r27d/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/' + ndk_arch_dir + '/35'
  binder_ndk = cc.find_library(
    'binder_ndk',
    dirs: ndk_sysroot_lib,
    required: true,
  )
  binder_ndk_platform_incdir = subproject('android_frameworks').get_variable('binder_dirs')
endif

lzma = dependency('liblzma')

platform_deps = []
if get_option('default_library') != 'static'
  if host_machine.system() == 'windows'
    platform_deps += cc.find_library('shlwapi')
  endif
  if host_machine.system() == 'freebsd'
    platform_deps += dependency('efivar')
    platform_deps += dependency(
      'libinotify',
      required: false,
    )
  endif
endif

if valgrind.found()
  conf.set('HAVE_VALGRIND', '1')
endif

libsystemd = dependency(
  'libsystemd',
  required: get_option('systemd').disable_auto_if(host_machine.system() != 'linux'),
)

if cc.has_header('sys/auxv.h')
  conf.set('HAVE_AUXV_H', '1')
endif
if cc.has_header('sys/utsname.h')
  conf.set('HAVE_UTSNAME_H', '1')
endif
if cc.has_header('sys/inotify.h')
  conf.set('HAVE_INOTIFY_H', '1')
endif
if cc.has_header('sys/ioctl.h')
  conf.set('HAVE_IOCTL_H', '1')
endif
if cc.has_header('termios.h')
  conf.set('HAVE_TERMIOS_H', '1')
endif
if cc.has_header('sys/socket.h')
  conf.set('HAVE_SOCKET_H', '1')
endif
if cc.has_header('scsi/sg.h')
  conf.set('HAVE_SCSI_SG_H', '1')
endif
if cc.has_header('sys/select.h')
  conf.set('HAVE_SELECT_H', '1')
endif
if cc.has_header('sys/io.h') and cc.has_function(
  'outb',
  prefix: '#include <sys/io.h>',
)
  conf.set('HAVE_IO_H', '1')
endif
if cc.has_header('linux/ethtool.h')
  conf.set('HAVE_ETHTOOL_H', '1')
endif
if cc.has_header('linux/i2c-dev.h')
  conf.set('HAVE_I2C_DEV_H', '1')
endif
if cc.has_header('linux/mei.h')
  conf.set('HAVE_MEI_H', '1')
endif
if cc.has_header('linux/videodev2.h')
  conf.set('HAVE_VIDEODEV2_H', '1')
endif
if cc.has_header('mtd/mtd-user.h')
  conf.set('HAVE_MTD_USER_H', '1')
endif
if cc.has_header_symbol('linux/sed-opal.h', 'IOC_OPAL_GET_STATUS')
  conf.set('HAVE_LINUX_SED_OPAL_H', '1')
endif
has_HIDIOCGINPUT = cc.has_header_symbol(
  'linux/hidraw.h',
  'HIDIOCGINPUT',
  required: false,
)
if has_HIDIOCGINPUT
  conf.set('HAVE_HIDRAW_H', '1')
endif
if cc.has_header('sys/mman.h')
  conf.set('HAVE_MMAN_H', '1')
endif
if cc.has_header('sys/vfs.h')
  conf.set('HAVE_SYS_VFS_H', '1')
endif
if cc.has_header('poll.h')
  conf.set('HAVE_POLL_H', '1')
endif
if cc.has_header('kenv.h')
  conf.set('HAVE_KENV_H', '1')
endif
if cc.has_header('malloc.h')
  conf.set('HAVE_MALLOC_H', '1')
  if cc.has_function(
    'malloc_trim',
    prefix: '#include <malloc.h>',
  )
    conf.set('HAVE_MALLOC_TRIM', '1')
  endif
endif
has_cpuid = cc.has_header_symbol(
  'cpuid.h',
  '__get_cpuid_count',
  required: false,
)
if has_cpuid
  conf.set('HAVE_CPUID_H', '1')
endif
if cc.has_function('getuid')
  conf.set('HAVE_GETUID', '1')
endif
if cc.has_function('realpath')
  conf.set('HAVE_REALPATH', '1')
endif
if cc.has_function('memmem')
  conf.set('HAVE_MEMMEM', '1')
endif
if cc.has_function('sigaction')
  conf.set('HAVE_SIGACTION', '1')
endif
if cc.has_function('memfd_create')
  conf.set('HAVE_MEMFD_CREATE', '1')
endif
if cc.has_function('strerrordesc_np')
  conf.set('HAVE_STRERRORDESC_NP', '1')
endif
if cc.has_header_symbol('locale.h', 'LC_MESSAGES')
  conf.set('HAVE_LC_MESSAGES', '1')
endif
if cc.has_header('linux/ipmi.h')
  conf.set('HAVE_LINUX_IPMI_H', '1')
endif
if cc.has_header_symbol('fcntl.h', 'F_WRLCK')
  conf.set('HAVE_WRLCK', '1')
endif
if cc.has_header_symbol('fcntl.h', 'F_OFD_SETLK')
  conf.set('HAVE_OFD', '1')
endif
if cc.has_function(
  'pwrite',
  args: '-D_XOPEN_SOURCE',
)
  conf.set('HAVE_PWRITE', '1')
endif
if cc.has_header_symbol('sys/mount.h', 'BLKSSZGET')
  conf.set('HAVE_BLKSSZGET', '1')
endif
if cc.has_header_symbol('stdlib.h', 'arc4random_buf')
  conf.set('HAVE_ARC4RANDOM', '1')
endif
if cc.has_header_symbol('sys/random.h', 'getrandom')
  conf.set('HAVE_GETRANDOM', '1')
endif

if host_machine.system() == 'freebsd'
  if cc.has_type(
    'struct efi_esrt_entry_v1',
    prefix: '#include <sys/types.h>\n#include <sys/efiio.h>',
  )
    conf.set('HAVE_FREEBSD_ESRT', '1')
  endif
endif

# this is way less hassle than including TargetConditionals.h and looking for TARGET_OS_MAC=1
if host_machine.system() == 'darwin'
  conf.set('HOST_MACHINE_SYSTEM_DARWIN', '1')
endif

# EFI
if build_standalone
  efi_app_location = get_option('efi_app_location')
  if efi_app_location == ''
    efi_app_location = join_paths(libexecdir, 'fwupd', 'efi')
  endif
  conf.set_quoted('EFI_APP_LOCATION', efi_app_location)
endif

logind = dependency(
  'systemd',
  'libelogind',
  required: get_option('logind').disable_auto_if(host_machine.system() != 'linux'),
)

if logind.found()
  conf.set('HAVE_LOGIND', '1')
endif
if libsystemd.found()
  systemd = dependency(
    'systemd',
    version: '>= 249',
    required: get_option('systemd'),
  )
  conf.set('HAVE_SYSTEMD', '1')
  systemd_root_prefix = get_option('systemd_root_prefix')
  if systemd_root_prefix == ''
    systemdunitdir = systemd.get_variable(
      pkgconfig: 'systemdsystemunitdir'
    )
    systemd_shutdown_dir = systemd.get_variable(
      pkgconfig: 'systemdshutdowndir'
    )
    systemd_modules_load_dir = systemd.get_variable(
      pkgconfig: 'modulesloaddir'
    )
    systemd_sysusers_dir = systemd.get_variable(
      pkgconfig: 'sysusersdir'
    )
  else
    systemdunitdir = systemd.get_variable(
      pkgconfig: 'systemdsystemunitdir',
      pkgconfig_define: ['rootprefix', systemd_root_prefix],
    )
    systemd_shutdown_dir = systemd.get_variable(
      pkgconfig: 'systemdshutdowndir',
      pkgconfig_define: ['root_prefix', systemd_root_prefix],
    )
    systemd_modules_load_dir = systemd.get_variable(
      pkgconfig: 'modulesloaddir',
      pkgconfig_define: ['root_prefix', systemd_root_prefix],
    )
    systemd_sysusers_dir = systemd.get_variable(
      pkgconfig: 'sysusersdir',
      pkgconfig_define: ['root_prefix', systemd_root_prefix],
    )
  endif
endif

supported_build = get_option('supported_build').disable_auto_if(not tag).allowed()
if supported_build
  conf.set('SUPPORTED_BUILD', '1')
endif

gnome = import('gnome')
i18n = import('i18n')

conf.set_quoted('FWUPD_PREFIX', prefix)
conf.set_quoted('FWUPD_BINDIR', bindir)
conf.set_quoted('FWUPD_LIBDIR', libdir)
conf.set_quoted('FWUPD_LIBEXECDIR', libexecdir)
conf.set_quoted('FWUPD_DATADIR', datadir)
conf.set_quoted('FWUPD_LOCALSTATEDIR', localstatedir)
conf.set_quoted('FWUPD_SYSCONFDIR', sysconfdir)
conf.set_quoted('FWUPD_LOCALEDIR', localedir)

if build_standalone
  if host_machine.system() == 'windows'
    libdir_pkg = bindir
  else
    libdir_pkg = join_paths(libdir, 'fwupd-@0@'.format(fwupd_version))
  endif
  conf.set_quoted('FWUPD_LIBDIR_PKG', libdir_pkg)
endif

conf.set_quoted('GETTEXT_PACKAGE', meson.project_name())
conf.set_quoted('PACKAGE_NAME', meson.project_name())
conf.set_quoted('VERSION', meson.project_version())

motd_file = '85-fwupd'
motd_dir = 'motd.d'
conf.set_quoted('MOTD_FILE', motd_file)
conf.set_quoted('MOTD_DIR', motd_dir)

conf.set_quoted('FU_DEFAULT_P2P_POLICY', get_option('p2p_policy'))

if get_option('plugin_uefi_capsule_splash')
  conf.set('FWUPD_UEFI_CAPSULE_SPLASH_ENABLED', '1')
endif

configure_file(
  output: 'config.h',
  configuration: conf,
)

if build_daemon == 'binder'
  configure_file(
    input: 'contrib/android/adb_fwupd_env.sh.in',
    output: 'adb_fwupd_env.sh',
    configuration: conf,
  )
endif

libdrm_amdgpu = dependency(
  'libdrm_amdgpu',
  version: '>= 2.4.113',
  required: get_option('libdrm'),
)

root_incdir = include_directories('.')

fwupd_gir = []
gobject_introspection_dep = dependency(
  'gobject-introspection-1.0',
  required: get_option('introspection'),
)
introspection = get_option('introspection').disable_auto_if(host_machine.system() != 'linux').disable_auto_if(
  not gobject_introspection_dep.found()
)

textual_version = run_command(
  [python3, '-c', 'import importlib.metadata; print(importlib.metadata.version("textual"))'],
  check: false,
).stdout().strip()
tui = get_option('tui').require(
  build_daemon == 'dbus',
  error_message: 'TUI support requires the D-Bus daemon',
).require(
  introspection.allowed(),
  error_message: 'TUI support requires GObject Introspection',
).require(
  textual_version != '' and textual_version.version_compare('>=0.50'),
  error_message: 'TUI support requires the Python Textual module >= 0.50',
)

gidocgen_dep = dependency(
  'gi-docgen',
  version: '>= 2021.1',
  native: true,
  fallback: ['gi-docgen', 'dummy_dep'],
  required: get_option('docs'),
)
gidocgen_app = find_program(
  'gi-docgen',
  required: gidocgen_dep.found(),
)
build_docs = gidocgen_dep.found() and gidocgen_app.found() and introspection.allowed()

if build_docs and gidocgen_dep.version().version_compare('< 2022.2')
  markdown_version = run_command(
    [python3, '-c', 'import markdown; print(markdown.__version__)'],
    check: true,
  ).stdout().strip()
  build_docs = get_option('docs').require(
    markdown_version.version_compare('>=3.2'),
    error_message: 'docs=enabled requires at least markdown >= 3.2',
  ).allowed()
endif

jinja2 = run_command(
  [python3, '-c', 'import jinja2; print(jinja2.__version__)'],
  check: true,
)
if jinja2.stderr().strip() != ''
  error('Python module jinja2 not found')
endif

# using "meson configure -Db_sanitize=address,undefined" is super useful in finding corruption,
# but it does not work with our GMainContext-abuse tests...
if get_option('b_sanitize') in ['address,undefined', 'address', 'undefined', 'leak']
  run_sanitize_unsafe_tests = false
else
  run_sanitize_unsafe_tests = true
endif

# take foo.rs and generate foo-struct.c and foo-struct.h files like protobuf_c
rustgen = generator(
  python3,
  output: ['@BASENAME@-struct.c', '@BASENAME@-struct.h'],
  depfile: '@BASENAME@.deps',
  arguments: [
    join_paths(meson.project_source_root(), 'libfwupdplugin', 'rustgen.py'),
    '--use',
    'fwupd:@0@'.format(join_paths(meson.project_source_root(), 'libfwupdplugin')),
    '@INPUT@',
    '--outc',
    '@OUTPUT0@',
    '--outh',
    '@OUTPUT1@',
    '--depfile',
    '@DEPFILE@',
    '--include',
    'fwupdplugin.h',
    '--prefix',
    'Fu',
  ],
)

dbusmock = run_command(
  [python3, '-c', 'import dbusmock; print(dbusmock.__version__)'],
  check: false,
)
umockdev = dependency(
  'umockdev-1.0',
  required: get_option('umockdev_tests').require(dbusmock.returncode() == 0).require(
    get_option('tests')
  ).disable_auto_if(
    not introspection.allowed()
  ).disable_auto_if(
    not run_sanitize_unsafe_tests
  ),
)

allow_uefi = host_machine.system() in ['linux', 'freebsd'] and host_machine.cpu_family() in [
  'x86_64',
  'aarch64',
  'riscv64',
  'loongarch64',
]

cargo = find_program('cargo')
cargo_wrapper = find_program(join_paths('generate-build', 'meson-cargo.py'))

subdir('generate-build')
subdir('rust')
subdir('libfwupd')
if polkit.found()
  subdir('policy')
endif
if build_standalone
  man_md = []
  md_targets = []
  plugin_quirks = []
  subdir('libfwupdplugin')
  subdir('po')
  subdir('contrib')

  # common to all plugins
  plugin_builtins = []
  plugin_incdirs = [root_incdir, fwupd_incdir, fwupdplugin_incdir]
  plugin_libs = [fwupd, fwupdplugin]
  subdir('plugins')
  subdir('src')
  subdir('docs')
  subdir('data')

  # append all the quirks into one big file and gzip it
  custom_target(
    'builtin-quirk-gz',
    input: plugin_quirks,
    output: 'builtin.quirk.gz',
    command: [generate_quirk_builtin, '@OUTPUT@', '@INPUT@'],
    install: true,
    install_tag: 'runtime',
    install_dir: join_paths(datadir, 'fwupd', 'quirks.d'),
  )
endif

if libsystemd.found()
  summary(
    {
      'systemd_unit_user': get_option('systemd_unit_user'),
      'systemd unit dir': systemdunitdir,
      'systemd shutdown dir': systemd_shutdown_dir,
      'systemd modules dir': systemd_modules_load_dir,
      'systemd sysusers dir': systemd_sysusers_dir,
    },
    section: 'systemd options',
    bool_yn: true,
  )
endif

summary(
  {
    'fwupdtool': build_standalone,
    'fwupd': build_daemon,
  },
  section: 'build targets',
  bool_yn: true,
)

summary(
  {
    'vendor_ids_dir': vendor_ids_dir,
    'docs': build_docs,
    'gnutls': gnutls,
    'libcrypto': libcrypto,
    'introspection': introspection.allowed(),
    'libblkid': libblkid,
    'libdrm': libdrm,
    'logind': logind,
    'tui': tui.allowed() ? f'Textual @textual_version@' : false,
    'valgrind': valgrind,
    'polkit': polkit,
    'python3': python3,
    'supported_build': supported_build,
    'static_analysis': static_analysis,
    'tests': get_option('tests'),
    'umockdev_tests': umockdev.found(),
  },
  section: 'project features',
  bool_yn: true,
)

if build_daemon != 'none'
  summary(
    {
      'bluez': bluez.allowed(),
      'libusb': libusb,
      'lvfs_metadata_format': lvfs_metadata_format,
      'passim': passim,
      'crypto': jcat_crypto,
    },
    section: 'daemon features',
    bool_yn: true,
  )
  en = []
  dis = []
  foreach plugin : plugins.keys()
    if plugins[plugin]
      en += plugin
    else
      dis += plugin
    endif
  endforeach
  summary(
    {
      'enabled': ', '.join(en),
      'disabled': ', '.join(dis),
    },
    section: 'plugins',
    bool_yn: true,
  )
endif
