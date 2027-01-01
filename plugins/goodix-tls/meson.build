cargs = ['-DG_LOG_DOMAIN="FuPluginGoodixTls"']
plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}

plugin_quirks += files('goodix-tls.quirk')
plugin_builtin_goodix_tls = static_library(
  'fu_plugin_goodix_tls',
  rustgen.process('fu-goodix-tls.rs'),
  sources: [
    'fu-goodix-tls-device.c',
    'fu-goodix-tls-firmware.c', # fuzzing
    'fu-goodix-tls-plugin.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)
plugin_builtins += plugin_builtin_goodix_tls

enumeration_data += files('tests/goodix-55b4-setup.json')
device_tests += files('tests/goodix-55b4.json')

if get_option('tests')
  install_data(
    ['tests/goodix-tls.builder.json'],
    install_dir: join_paths(installed_test_datadir, 'tests'),
  )
  e = executable(
    'goodix-tls-self-test',
    sources: [
      'fu-self-test.c',
    ],
    include_directories: plugin_incdirs,
    dependencies: plugin_deps,
    link_with: [
      plugin_libs,
      plugin_builtin_goodix_tls,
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
    'goodix-tls-self-test',
    e,
    env: {
      'G_TEST_BUILDDIR': meson.current_build_dir(),
      'G_TEST_SRCDIR': meson.current_source_dir(),
    },
  )
endif
