cargs = ['-DG_LOG_DOMAIN="FuPluginBowHid"']

plugins += {'bow-hid': true}
plugin_quirks += files('bow-hid.quirk')
plugin_builtins += static_library('fu_plugin_bow_hid',
  sources: [
    rustgen.process(
      'fu-bow-hid.rs',
    ),
    'fu-bow-hid-device.c',
    'fu-bow-hid-firmware.c',
    'fu-bow-hid-image.c',
    'fu-bow-hid-plugin.c',
  ],
  include_directories: plugin_incdirs,
  link_with: plugin_libs,
  c_args: cargs,
  dependencies: plugin_deps,
)
