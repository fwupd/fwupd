host_machine.system() in ['linux', 'android'] or subdir_done()

cargs = ['-DG_LOG_DOMAIN="FuPluginLxstouch"']
plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}

plugin_quirks += files('lxs-touch.quirk')
plugin_builtin_lxs_touch = static_library(
  'fu_plugin_lxs_touch',
  rustgen.process('fu-lxs-touch.rs'),
  sources: [
    'fu-lxs-touch-plugin.c',
    'fu-lxs-touch-hid-device.c',
    'fu-lxs-touch-device.c',
    'fu-lxs-touch-firmware.c',
    'fu-lxs-touch-lxsip-device.c',
    'fu-lxs-touch-lxsip-firmware.c',
    'fu-lxs-touch-sw47702-device.c',
    'fu-lxs-touch-sw47702-firmware.c',
  ],
  include_directories: plugin_incdirs,
  c_args: cargs,
  link_with: plugin_libs,
  dependencies: plugin_deps,
)

plugin_builtins += plugin_builtin_lxs_touch

device_tests += files('tests/lxs-touch.json')

if get_option('tests')
  env = environment()
  env.set('G_TEST_SRCDIR', meson.current_source_dir())
  env.set('G_TEST_BUILDDIR', meson.current_build_dir())
  e = executable(
    'lxs-touch-self-test',
    sources: [
      'fu-self-test.c',
    ],
    include_directories: plugin_incdirs,
    dependencies: plugin_deps,
    link_with: [
      plugin_libs,
      plugin_builtin_lxs_touch,
    ],
    install: true,
    install_rpath: libdir_pkg,
    install_tag: 'tests',
    install_dir: installed_test_bindir,
  )
  test(
    'lxs-touch-self-test',
    e,
    env: env,
  )
endif
