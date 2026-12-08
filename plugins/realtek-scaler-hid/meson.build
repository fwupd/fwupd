cargs = ['-DG_LOG_DOMAIN="FuPluginRealtekScalerHid"']
plugins += {
  meson.current_source_dir().split('/')[-1]: true,
}

plugin_quirks += files('realtek-scaler-hid.quirk')
plugin_builtins += static_library(
  'fu_plugin_realtek_scaler_hid',
  rustgen.process('fu-realtek-scaler-hid.rs'),
  sources: [
    'fu-realtek-scaler-hid-plugin.c',
    'fu-realtek-scaler-hid-device.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)

device_tests += files('tests/realtek-scaler-hid.json')
