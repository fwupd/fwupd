cargs = ['-DG_LOG_DOMAIN="FuPluginDediprog"']
plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}

plugin_quirks += files('dediprog.quirk', 'dediprog-chips.quirk')
plugin_builtin_dediprog = static_library(
  'fu_plugin_dediprog',
  rustgen.process('fu-dediprog.rs'),
  sources: [
    'fu-dediprog-cfi-device.c',
    'fu-dediprog-device.c',
    'fu-dediprog-plugin.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)
plugin_builtins += plugin_builtin_dediprog

if get_option('tests')
  install_data(
    'dediprog-chips.quirk',
    install_dir: join_paths(installed_test_datadir, 'tests', 'dediprog'),
  )
  e = executable(
    'dediprog-self-test',
    rustgen.process('fu-dediprog.rs'),
    sources: [
      'fu-self-test.c',
    ],
    include_directories: plugin_incdirs,
    dependencies: plugin_deps,
    link_with: [
      plugin_libs,
      plugin_builtin_dediprog,
    ],
    install: true,
    install_rpath: libdir_pkg,
    install_tag: 'tests',
    install_dir: installed_test_bindir,
    c_args: cargs,
  )
  test(
    'dediprog-self-test',
    e,
    env: {
      'G_TEST_BUILDDIR': meson.current_build_dir(),
      'G_TEST_SRCDIR': meson.current_source_dir(),
    },
  )
endif
