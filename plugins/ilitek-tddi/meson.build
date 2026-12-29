host_machine.system() in ['linux', 'android'] or subdir_done()

cargs = ['-DG_LOG_DOMAIN="FuPluginIlitekTddi"']

plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}
plugin_quirks += files('ilitek-tddi.quirk')
plugin_builtin_ilitek_tddi = static_library(
  'fu_plugin_ilitek_tddi',
  rustgen.process(
    'fu-ilitek-tddi.rs' # fuzzing
  ),
  sources: [
    'fu-ilitek-tddi-device.c',
    'fu-ilitek-tddi-firmware.c', # fuzzing
    'fu-ilitek-tddi-plugin.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)
plugin_builtins += plugin_builtin_ilitek_tddi

enumeration_data += files('tests/ilitek-ili79900a-setup.json')
device_tests += files('tests/ilitek-ili79900a.json')

if get_option('tests')
  install_data(
    ['tests/ilitek-tddi.builder.json'],
    install_dir: join_paths(installed_test_datadir, 'tests'),
    install_tag: 'tests',
  )
  e = executable(
    'ilitek-tddi-self-test',
    sources: [
      'fu-self-test.c',
    ],
    include_directories: plugin_incdirs,
    dependencies: plugin_deps,
    link_with: [
      plugin_libs,
      plugin_builtin_ilitek_tddi,
    ],
    install: true,
    install_rpath: libdir_pkg,
    install_tag: 'tests',
    install_dir: installed_test_bindir,
    c_args: [
      '-DSRCDIR="' + meson.current_source_dir() + '"',
    ],
  )
  test(
    'ilitek-tddi-self-test',
    e,
    env: {
      'G_TEST_BUILDDIR': meson.current_build_dir(),
      'G_TEST_SRCDIR': meson.current_source_dir(),
    },
  )
endif
