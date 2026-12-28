fwupdplugin_structs = [
  'fu-backend.rs', # fuzzing
  'fu-cbor.rs', # fuzzing
  'fu-crc.rs', # fuzzing
  'fu-progress.rs', # fuzzing
  'fu-common.rs', # fuzzing
  'fu-acpi-table.rs', # fuzzing
  'fu-cab.rs', # fuzzing
  'fu-cfi.rs', # fuzzing
  'fu-cfu.rs', # fuzzing
  'fu-cfu-firmware.rs', # fuzzing
  'fu-config.rs', # fuzzing
  'fu-coswid.rs', # fuzzing
  'fu-context.rs', # fuzzing
  'fu-device.rs', # fuzzing
  'fu-dfu-firmware.rs', # fuzzing
  'fu-dpaux.rs', # fuzzing
  'fu-drm-device.rs', # fuzzing
  'fu-dump.rs', # fuzzing
  'fu-edid.rs', # fuzzing
  'fu-efi.rs', # fuzzing
  'fu-elf.rs', # fuzzing
  'fu-fdt.rs', # fuzzing
  'fu-fw-upload.rs', # fuzzing
  'fu-firmware.rs', # fuzzing
  'fu-fmap.rs', # fuzzing
  'fu-hid.rs', # fuzzing
  'fu-ifd.rs', # fuzzing
  'fu-ifwi.rs', # fuzzing
  'fu-ihex.rs', # fuzzing
  'fu-intel-me.rs', # fuzzing
  'fu-intel-thunderbolt.rs', # fuzzing
  'fu-io-channel.rs', # fuzzing
  'fu-ioctl.rs', # fuzzing
  'fu-heci.rs', # fuzzing
  'fu-msgpack.rs', # fuzzing
  'fu-oprom.rs', # fuzzing
  'fu-path.rs', # fuzzing
  'fu-pefile.rs', # fuzzing
  'fu-pci.rs', # fuzzing
  'fu-pldm.rs', # fuzzing
  'fu-processor.rs', # fuzzing
  'fu-protobuf.rs', # fuzzing
  'fu-quirks.rs', # fuzzing
  'fu-sbatlevel-section.rs', # fuzzing
  'fu-security-attrs.rs', # fuzzing
  'fu-smbios.rs', # fuzzing
  'fu-srec.rs', # fuzzing
  'fu-tpm.rs', # fuzzing
  'fu-usb-device-ds20.rs', # fuzzing
  'fu-usb.rs', # fuzzing
  'fu-uswid.rs', # fuzzing
  'fu-v4l.rs', # fuzzing
  'fu-zip.rs', # fuzzing
]

# do not use structgen as these are referenced in headers too...
fwupdplugin_rs_targets = []
foreach fwupdplugin_struct : fwupdplugin_structs
  fwupdplugin_rs_targets += custom_target(
    'lib' + fwupdplugin_struct,
    input: fwupdplugin_struct,
    output: [
      fwupdplugin_struct.replace('.rs', '-struct.c'),
      fwupdplugin_struct.replace('.rs', '-struct.h'),
    ],
    command: [
      python3,
      join_paths(meson.project_source_root(), 'libfwupdplugin', 'rustgen.py'),
      '@INPUT@',
      '--outc',
      '@OUTPUT0@',
      '--outh',
      '@OUTPUT1@',
      '--include',
      'fwupd.h',
      '--prefix',
      'Fu',
    ],
  )
endforeach

fwupdplugin_src = [
  'fu-acpi-table.c', # fuzzing
  'fu-backend.c', # fuzzing
  'fu-bios-setting.c', # fuzzing
  'fu-block-device.c',
  'fu-block-partition.c',
  'fu-bluetooth-device.c',
  'fu-bluetooth-proxy.c',
  'fu-byte-array.c', # fuzzing
  'fu-bytes.c', # fuzzing
  'fu-cab-firmware.c', # fuzzing
  'fu-cab-image.c', # fuzzing
  'fu-cbor-item.c', # fuzzing
  'fu-cbor-common.c', # fuzzing
  'fu-cfi-device.c',
  'fu-cfu-offer.c', # fuzzing
  'fu-cfu-payload.c', # fuzzing
  'fu-chunk.c', # fuzzing
  'fu-chunk-array.c', # fuzzing
  'fu-common.c', # fuzzing
  'fu-common-guid.c',
  'fu-composite-input-stream.c', # fuzzing
  'fu-compressor-stream.c', # fuzzing
  'fu-config.c', # fuzzing
  'fu-context.c', # fuzzing
  'fu-context-helper.c',
  'fu-coswid-common.c', # fuzzing
  'fu-coswid-firmware.c', # fuzzing
  'fu-coswid-collection.c', # fuzzing
  'fu-crc.c', # fuzzing
  'fu-csv-entry.c', # fuzzing
  'fu-csv-firmware.c', # fuzzing
  'fu-device.c', # fuzzing
  'fu-device-event.c', # fuzzing
  'fu-device-locker.c', # fuzzing
  'fu-device-progress.c',
  'fu-dfu-firmware.c', # fuzzing
  'fu-dfuse-firmware.c', # fuzzing
  'fu-dpaux-device.c',
  'fu-drm-device.c',
  'fu-dummy-efivars.c', # fuzzing
  'fu-dump.c', # fuzzing
  'fu-edid.c', # fuzzing
  'fu-efi-common.c', # fuzzing
  'fu-efi-device-path.c', # fuzzing
  'fu-efi-device-path-list.c', # fuzzing
  'fu-efi-file-path-device-path.c', # fuzzing
  'fu-efi-file.c', # fuzzing
  'fu-efi-filesystem.c', # fuzzing
  'fu-efi-section.c', # fuzzing
  'fu-efi-volume.c', # fuzzing
  'fu-efi-lz77-decompressor.c', # fuzzing
  'fu-efi-hard-drive-device-path.c', # fuzzing
  'fu-efi-load-option.c', # fuzzing
  'fu-efi-signature.c', # fuzzing
  'fu-efi-signature-list.c', # fuzzing
  'fu-efi-variable-authentication2.c', # fuzzing
  'fu-efi-vss2-variable-store.c', # fuzzing
  'fu-efi-vss-auth-variable.c', # fuzzing
  'fu-efi-ftw-store.c', # fuzzing
  'fu-efivars.c', # fuzzing
  'fu-efi-x509-device.c',
  'fu-efi-x509-signature.c', # fuzzing
  'fu-elf-firmware.c', # fuzzing
  'fu-fdt-firmware.c', # fuzzing
  'fu-fdt-image.c', # fuzzing
  'fu-firmware.c', # fuzzing
  'fu-firmware-common.c', # fuzzing
  'fu-fit-firmware.c', # fuzzing
  'fu-fmap-firmware.c', # fuzzing
  'fu-fuzzer.c', # fuzzing
  'fu-ginput-stream-adapter.c', # fuzzing
  'fu-hid-descriptor.c', # fuzzing
  'fu-hid-device.c',
  'fu-hid-report-item.c', # fuzzing
  'fu-hid-report.c', # fuzzing
  'fu-hidraw-device.c',
  'fu-hwids.c', # fuzzing
  'fu-hwids-config.c', # fuzzing
  'fu-hwids-dmi.c', # fuzzing
  'fu-hwids-fdt.c', # fuzzing
  'fu-hwids-kenv.c', # fuzzing
  'fu-hwids-darwin.c', # fuzzing
  'fu-hwids-smbios.c', # fuzzing
  'fu-i2c-device.c',
  'fu-ifd-bios.c', # fuzzing
  'fu-ifd-firmware.c', # fuzzing
  'fu-ifd-image.c', # fuzzing
  'fu-ifwi-cpd-firmware.c', # fuzzing
  'fu-ifwi-cpd-image.c', # fuzzing
  'fu-ifwi-fpt-firmware.c', # fuzzing
  'fu-ihex-firmware.c', # fuzzing
  'fu-input-stream.c', # fuzzing
  'fu-intel-me-device.c', # fuzzing
  'fu-intel-thunderbolt-firmware.c', # fuzzing
  'fu-intel-thunderbolt-nvm.c', # fuzzing
  'fu-io-channel.c', # fuzzing
  'fu-ioctl.c', # fuzzing
  'fu-ipmi-device.c',
  'fu-json-firmware.c', # fuzzing
  'fu-json-parser.c', # fuzzing
  'fu-kenv.c', # fuzzing
  'fu-kernel.c', # fuzzing
  'fu-kernel-search-path.c', # fuzzing
  'fu-linear-firmware.c', # fuzzing
  'fu-linux-fw-upload-device.c',
  'fu-lzma-common.c', # fuzzing
  'fu-mei-device.c',
  'fu-mem.c', # fuzzing
  'fu-heci-device.c',
  'fu-msgpack.c',
  'fu-msgpack-item.c',
  'fu-oprom-firmware.c', # fuzzing
  'fu-partial-input-stream.c', # fuzzing
  'fu-path.c', # fuzzing
  'fu-path-store.c', # fuzzing
  'fu-pefile-firmware.c', # fuzzing
  'fu-pci-device.c',
  'fu-pkcs7.c', # fuzzing
  'fu-pldm-firmware.c', # fuzzing
  'fu-pldm-image.c', # fuzzing
  'fu-processor-device.c',
  'fu-protobuf.c', # fuzzing
  'fu-oprom-device.c',
  'fu-output-stream.c', # fuzzing
  'fu-plugin.c',
  'fu-progress.c', # fuzzing
  'fu-quirks.c', # fuzzing
  'fu-sbatlevel-section.c', # fuzzing
  'fu-secure-bytes.c', # fuzzing
  'fu-security-attr.c', # fuzzing
  'fu-security-attrs.c', # fuzzing
  'fu-serio-device.c',
  'fu-smbios.c', # fuzzing
  'fu-srec-firmware.c', # fuzzing
  'fu-string.c', # fuzzing
  'fu-sum.c', # fuzzing
  'fu-temporary-directory.c', # fuzzing
  'fu-tpm-eventlog-item.c', # fuzzing
  'fu-tpm-eventlog.c', # fuzzing
  'fu-tpm-eventlog-v1.c', # fuzzing
  'fu-tpm-eventlog-v2.c', # fuzzing
  'fu-udev-device.c', # fuzzing
  'fu-uefi-device.c',
  'fu-usb-bos-descriptor.c', # fuzzing
  'fu-usb-config-descriptor.c', # fuzzing
  'fu-usb-descriptor.c', # fuzzing
  'fu-usb-device.c', # fuzzing
  'fu-usb-device-ds20.c', # fuzzing
  'fu-usb-device-fw-ds20.c', # fuzzing
  'fu-usb-device-ms-ds20.c', # fuzzing
  'fu-usb-endpoint.c', # fuzzing
  'fu-usb-hid-descriptor.c', # fuzzing
  'fu-usb-interface.c', # fuzzing
  'fu-uswid-firmware.c', # fuzzing
  'fu-version-common.c', # fuzzing
  'fu-v4l-device.c',
  'fu-volume.c', # fuzzing
  'fu-volume-locker.c', # fuzzing
  'fu-x509-certificate.c', # fuzzing
  'fu-xor.c', # fuzzing
  'fu-zip-firmware.c', # fuzzing
  'fu-zip-file.c', # fuzzing
]

if host_machine.system() in ['linux', 'android']
  fwupdplugin_src += 'fu-common-linux.c' # fuzzing
  fwupdplugin_src += 'fu-linux-efivars.c'
elif host_machine.system() == 'freebsd'
  fwupdplugin_src += 'fu-common-freebsd.c'
  fwupdplugin_src += 'fu-freebsd-efivars.c'
elif host_machine.system() == 'windows'
  fwupdplugin_src += 'fu-common-windows.c'
  fwupdplugin_src += 'fu-windows-efivars.c'
elif host_machine.system() == 'darwin'
  fwupdplugin_src += 'fu-common-darwin.c'
  fwupdplugin_src += 'fu-darwin-efivars.c'  # fuzzing
endif

fwupdplugin_headers = [
  'fu-acpi-table.h',
  'fu-backend.h',
  'fu-bios-setting.h',
  'fu-block-device.h',
  'fu-block-partition.h',
  'fu-bluetooth-device.h',
  'fu-byte-array.h',
  'fu-bytes.h',
  'fu-cab-firmware.h',
  'fu-cab-image.h',
  'fu-cbor-item.h',
  'fu-cfi-device.h',
  'fu-cfu-offer.h',
  'fu-cfu-payload.h',
  'fu-chunk.h',
  'fu-chunk-array.h',
  'fu-common-guid.h',
  'fu-common.h',
  'fu-compressor-stream.h',
  'fu-composite-input-stream.h',
  'fu-config.h',
  'fu-config-private.h',
  'fu-context.h',
  'fu-context-private.h',
  'fu-coswid-common.h',
  'fu-coswid-firmware.h',
  'fu-crc.h',
  'fu-csv-entry.h',
  'fu-csv-firmware.h',
  'fu-device.h',
  'fu-device-event.h',
  'fu-device-locker.h',
  'fu-device-metadata.h',
  'fu-device-poll-locker.h',
  'fu-device-private.h',
  'fu-device-progress.h',
  'fu-dfu-firmware.h',
  'fu-dfuse-firmware.h',
  'fu-dpaux-device.h',
  'fu-drm-device.h',
  'fu-dump.h',
  'fu-edid.h',
  'fu-efi-common.h',
  'fu-efi-device-path.h',
  'fu-efi-device-path-list.h',
  'fu-efi-file.h',
  'fu-efi-filesystem.h',
  'fu-efi-hard-drive-device-path.h',
  'fu-efi-section.h',
  'fu-efi-volume.h',
  'fu-efi-load-option.h',
  'fu-efi-signature.h',
  'fu-efi-signature-list.h',
  'fu-efi-variable-authentication2.h',
  'fu-efi-vss2-variable-store.h',
  'fu-efi-vss-auth-variable.h',
  'fu-efi-ftw-store.h',
  'fu-efivars.h',
  'fu-efi-x509-device.h',
  'fu-efi-x509-signature.h',
  'fu-elf-firmware.h',
  'fu-endian.h',
  'fu-fdt-firmware.h',
  'fu-fdt-image.h',
  'fu-firmware-common.h',
  'fu-firmware.h',
  'fu-fit-firmware.h',
  'fu-fmap-firmware.h',
  'fu-heci-device.h',
  'fu-hid-descriptor.h',
  'fu-hid-device.h',
  'fu-hid-report.h',
  'fu-hidraw-device.h',
  'fu-hwids.h',
  'fu-i2c-device.h',
  'fu-ifd-bios.h',
  'fu-ifd-firmware.h',
  'fu-ifd-image.h',
  'fu-ifwi-cpd-firmware.h',
  'fu-ifwi-cpd-image.h',
  'fu-ifwi-fpt-firmware.h',
  'fu-ihex-firmware.h',
  'fu-input-stream.h',
  'fu-intel-me-device.h',
  'fu-intel-thunderbolt-firmware.h',
  'fu-intel-thunderbolt-nvm.h',
  'fu-io-channel.h',
  'fu-ioctl.h',
  'fu-ipmi-device.h',
  'fu-json-firmware.h',
  'fu-json-parser.h',
  'fu-kenv.h',
  'fu-kernel.h',
  'fu-kernel-search-path.h',
  'fu-linear-firmware.h',
  'fu-linux-fw-upload-device.h',
  'fu-mei-device.h',
  'fu-mem.h',
  'fu-msgpack-item.h',
  'fu-oprom-device.h',
  'fu-oprom-firmware.h',
  'fu-output-stream.h',
  'fu-partial-input-stream.h',
  'fu-partial-input-stream-private.h',
  'fu-path.h',
  'fu-path-store.h',
  'fu-pefile-firmware.h',
  'fu-pci-device.h',
  'fu-pkcs7.h',
  'fu-pkcs7-private.h',
  'fu-pldm-firmware.h',
  'fu-pldm-image.h',
  'fu-plugin.h',
  'fu-plugin-private.h',
  'fu-processor-device.h',
  'fu-progress.h',
  'fu-quirks.h',
  'fu-sbatlevel-section.h',
  'fu-secure-bytes.h',
  'fu-security-attr.h',
  'fu-security-attrs.h',
  'fu-security-attrs-private.h',
  'fu-serio-device.h',
  'fu-smbios.h',
  'fu-smbios-private.h',
  'fu-srec-firmware.h',
  'fu-string.h',
  'fu-sum.h',
  'fu-temporary-directory.h',
  'fu-tpm-eventlog-common.h',
  'fu-tpm-eventlog.h',
  'fu-tpm-eventlog-item.h',
  'fu-tpm-eventlog-v1.h',
  'fu-tpm-eventlog-v2.h',
  'fu-udev-device.h',
  'fu-udev-device-private.h',
  'fu-uefi-device.h',
  'fu-uefi-device-private.h',
  'fu-usb-device-ds20.h',
  'fu-usb-device-fw-ds20.h',
  'fu-usb-bos-descriptor.h',
  'fu-usb-bos-descriptor-private.h',
  'fu-usb-config-descriptor.h',
  'fu-usb-config-descriptor-private.h',
  'fu-usb-descriptor.h',
  'fu-usb-device.h',
  'fu-usb-endpoint.h',
  'fu-usb-endpoint-private.h',
  'fu-usb-interface.h',
  'fu-usb-interface-private.h',
  'fu-usb-device-ms-ds20.h',
  'fu-usb-device-private.h',
  'fu-usb-hid-descriptor.h',
  'fu-usb-hid-descriptor-private.h',
  'fu-uswid-firmware.h',
  'fu-v4l-device.h',
  'fu-version-common.h',
  'fu-volume.h',
  'fu-volume-locker.h',
  'fu-x509-certificate.h',
  'fu-xor.h',
  'fu-zip-file.h',
  'fu-zip-firmware.h',
]

introspection_deps = [libxmlb, giounix, glib, libusb]

library_deps = [
  introspection_deps,
  intl,
  gmodule,
  zlib,
  valgrind,
  lzma,
  libusb,
  sqlite,
  libblkid,
  libdrm,
  gnutls,
  libcrypto,
  platform_deps,
  fwupd_rust_ffi_dep,
]

fwupdplugin = library(
  'fwupdplugin',
  fwupdplugin_rs_targets,
  sources: [fwupdplugin_src, fwupdplugin_headers],
  include_directories: [root_incdir, fwupd_incdir],
  dependencies: [library_deps],
  link_with: [fwupd, fwupd_ffi_lib],
  install_dir: libdir_pkg,
  install: true,
)

# see https://mesonbuild.com/FAQ.html#how-do-i-tell-meson-that-my-sources-use-generated-headers
fwupdplugin_rs_headers = []
foreach fwupdplugin_rs_target : fwupdplugin_rs_targets
  fwupdplugin_rs_headers += fwupdplugin_rs_target[1]
endforeach
fwupdplugin_rs_dep = declare_dependency(
  link_with: fwupdplugin,
  sources: fwupdplugin_rs_headers,
)

fwupdplugin_gir_includes = []
if introspection.allowed()
  gir_dep = declare_dependency(
    sources: fwupd_gir
  )
  girtargets = []
  extra_args = []
  if libxmlb.type_name() == 'internal'
    libxmlb_gir = subproject('libxmlb').get_variable('gir')[0]
    fwupdplugin_gir_includes += [
      fs.parent(libxmlb_gir.full_path()),
    ]
    girtargets += libxmlb_gir
  else
    girtargets += 'Xmlb-2.0'
  endif
  fwupdplugin_gir = gnome.generate_gir(
    fwupd,
    sources: [fwupdplugin_src, fwupdplugin_headers, fwupdplugin_rs_targets],
    nsversion: '1.0',
    namespace: 'FwupdPlugin',
    symbol_prefix: 'fu',
    identifier_prefix: 'Fu',
    export_packages: 'fwupdplugin',
    extra_args: extra_args,
    include_directories: [fwupd_incdir],
    header: 'fwupdplugin.h',
    dependencies: [gir_dep, introspection_deps],
    link_with: [fwupdplugin],
    includes: ['Gio-2.0', 'GObject-2.0', girtargets, fwupd_gir[0]],
    install: false,
  )
endif

if get_option('tests')
  gcab = executable(
    'gcab',
    sources: ['fu-gcab.c'],
    include_directories: [root_incdir, fwupd_incdir],
    dependencies: [library_deps, fwupdplugin_rs_dep],
    link_with: [fwupd, fwupdplugin],
  )

  subdir('tests')

  test(
    'fwupdplugin-rustgen-test',
    python3,
    args: ['-B', files('rustgen_test.py')],
    timeout: 180,
  )

  libfutest = static_library(
    'fu-test',
    sources: [
      'fu-test.c',
      'fu-self-test-device.c',
      'fu-test-bluetooth-proxy.c',
    ],
    include_directories: [root_incdir, fwupd_incdir],
    dependencies: [library_deps, fwupdplugin_rs_dep],
    link_with: [fwupd, libfwupdtest],
  )

  foreach test_name : [
    'acpi-table',
    'backend',
    'bios-setting',
    'bluetooth-device',
    'byte-array',
    'bytes',
    'cab-firmware',
    'cbor',
    'cfu-offer',
    'chunk-array',
    'common',
    'compressor-stream',
    'composite-input-stream',
    'config',
    'context',
    'device',
    'device-event',
    'device-locker',
    'dpaux-device',
    'dump',
    'efi',
    'efivars',
    'fdt-firmware',
    'firmware',
    'hid-descriptor',
    'hidraw-device',
    'hwids',
    'i2c-device',
    'ihex-firmware',
    'input-stream',
    'intel-me',
    'io-channel',
    'kernel',
    'kernel-search-path',
    'linux-fw-upload-device',
    'lzma',
    'mei-device',
    'mem',
    'msgpack',
    'output-stream',
    'partial-input-stream',
    'path',
    'path-store',
    'pci-device',
    'pkcs7',
    'pldm-firmware',
    'plugin',
    'progress',
    'protobuf',
    'quirks',
    'sbatlevel-section',
    'secure-bytes',
    'serio-device',
    'security-attrs',
    'smbios',
    'srec-firmware',
    'string',
    'struct',
    'sum',
    'temporary-directory',
    'tpm-eventlog',
    'uefi-device',
    'udev-device',
    'usb-config-descriptor',
    'usb-hid-descriptor',
    'version',
    'volume',
    'x509-certificate',
    'xor',
  ]
    e = executable(
      'fwupdplugin-' + test_name + '-test',
      installed_firmware_zip,
      colorhug_test_firmware,
      rustgen.process('fu-self-test.rs'),
      sources: [
        'fu-' + test_name + '-test.c',
      ],
      include_directories: [root_incdir, fwupd_incdir],
      dependencies: [library_deps, fwupdplugin_rs_dep],
      link_with: [fwupd, fwupdplugin, libfutest],
      c_args: ['-DSRCDIR="' + meson.current_source_dir() + '"', '-DG_LOG_DOMAIN="FuTest"'],
      install: true,
      install_rpath: libdir_pkg,
      install_tag: 'tests',
      install_dir: installed_test_bindir,
    )
    test(
      'fwupdplugin-' + test_name + '-test',
      e,
      timeout: 180,
      env: {
        'G_TEST_BUILDDIR': meson.current_build_dir(),
        'G_TEST_SRCDIR': meson.current_source_dir(),
      },
    )
  endforeach
endif

fwupdplugin_incdir = include_directories('.')
