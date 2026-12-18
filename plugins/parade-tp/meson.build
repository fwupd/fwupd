host_machine.system() in ['linux', 'android'] or subdir_done()

cargs = ['-DG_LOG_DOMAIN="FuPluginParadeTp"']

plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}

plugin_quirks += files('parade-tp.quirk')
plugin_builtin_parade_tp = static_library(
  'fu_plugin_parade_tp',
  rustgen.process(
    'fu-parade-tp.rs' # fuzzing
  ),
  sources: [
    'fu-parade-tp-common.c', # fuzzing
    'fu-parade-tp-device.c',
    'fu-parade-tp-firmware.c', # fuzzing
    'fu-parade-tp-image.c', # fuzzing
    'fu-parade-tp-plugin.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)
plugin_builtins += plugin_builtin_parade_tp

enumeration_data += files('tests/parade-tp-setup.json')
device_tests += files('tests/parade-tp.json')

if get_option('tests')
  install_data(
    ['tests/parade-tp.builder.json'],
    install_dir: join_paths(installed_test_datadir, 'tests'),
  )
  e = executable(
    'parade-tp-self-test',
    sources: [
      'fu-self-test.c',
    ],
    include_directories: plugin_incdirs,
    dependencies: plugin_deps,
    link_with: [
      plugin_libs,
      plugin_builtin_parade_tp,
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
    'parade-tp-self-test',
    e,
    env: {
      'G_TEST_BUILDDIR': meson.current_build_dir(),
      'G_TEST_SRCDIR': meson.current_source_dir(),
    },
  )
endif
