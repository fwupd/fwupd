allow_uefi or subdir_done()

cargs = ['-DG_LOG_DOMAIN="FuPluginUefiBoot"']

plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}
plugin_quirks += files(
  'uefi-boot-db.quirk',
  'uefi-boot-dbx.quirk',
  'uefi-boot-kek.quirk',
  'uefi-boot-pk.quirk',
)
plugin_builtin_uefi_boot = static_library(
  'fu_plugin_uefi_boot',
  sources: [
    'fu-uefi-boot-db-device.c',
    'fu-uefi-boot-dbx-common.c',
    'fu-uefi-boot-dbx-crt.c',
    'fu-uefi-boot-dbx-device.c',
    'fu-uefi-boot-dbx-svn.c',
    'fu-uefi-boot-kek-device.c',
    'fu-uefi-boot-pk-device.c',
    'fu-uefi-boot-plugin.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)
plugin_builtins += plugin_builtin_uefi_boot

if get_option('tests')
  install_data(
    ['uefi-boot-dbx.quirk'],
    install_dir: installed_test_datadir,
  )
  install_data(
    ['tests/quirks.d/uefi-db.quirk'],
    install_dir: join_paths(installed_test_datadir, 'tests', 'quirks.d'),
  )
  e = executable(
    'uefi-boot-self-test',
    sources: ['fu-self-test.c'],
    include_directories: plugin_incdirs,
    dependencies: plugin_deps,
    link_with: [
      plugin_libs,
      plugin_builtin_uefi_boot,
    ],
    install: true,
    install_rpath: libdir_pkg,
    install_tag: 'tests',
    install_dir: installed_test_bindir,
    c_args: [
      cargs,
      '-DSRCDIR="' + meson.current_source_dir() + '"',
    ],
  )
  test(
    'uefi-boot-self-test',
    e,
    env: {
      'G_TEST_BUILDDIR': meson.current_build_dir(),
      'G_TEST_SRCDIR': meson.current_source_dir(),
    },
  )
endif

dbxtool = executable(
  'dbxtool',
  sources: ['fu-dbxtool.c'],
  include_directories: plugin_incdirs,
  dependencies: plugin_deps,
  link_with: [
    plugin_libs,
    plugin_builtin_uefi_boot,
  ],
  install: true,
  install_dir: bindir,
  install_rpath: libdir_pkg,
  c_args: cargs,
)

dbxtool_man_cmd = [
  generate_man,
  '@INPUT@',
  '-o',
  '@OUTPUT@',
  '--replace',
  'PACKAGE_VERSION',
  fwupd_version,
]
if get_option('man')
  custom_target(
    'dbxtool.1',
    input: 'dbxtool.md',
    output: 'dbxtool.1',
    command: dbxtool_man_cmd,
    install: true,
    install_tag: 'man',
    install_dir: join_paths(mandir, 'man1'),
  )
endif
if build_docs
  md_targets += custom_target(
    'dbxtool.md',
    input: 'dbxtool.md',
    output: 'dbxtool.md',
    command: [dbxtool_man_cmd, '--md'],
  )
  man_md += ['"dbxtool.md"']
endif
