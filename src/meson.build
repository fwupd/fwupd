if get_option('tests')
  subdir('tests')
endif

client_src = []
systemd_src = []
engine_dep = [
  library_deps,
  libxmlb,
  giounix,
  glib,
  polkit,
  fwupdplugin_rs_dep,
]

if get_option('passim').allowed()
  engine_dep += passim
endif

client_dep = [glib, intl, libcurl, libxmlb, sqlite, readline, fwupdplugin_rs_dep]
if libsystemd.found()
  systemd_src += 'fu-systemd.c'
endif
if polkit.found()
  client_src += 'fu-polkit-agent.c'
endif

fwupd_engine_src = [
  'fu-cabinet.c',
  'fu-debug.c',
  'fu-device-list.c',
  'fu-engine.c',
  'fu-engine-emulator.c',
  'fu-engine-helper.c',
  'fu-engine-request.c',
  'fu-history.c',
  'fu-idle.c',
  'fu-logind.c',
  'fu-polkit-authority.c',
  'fu-release.c',
  'fu-engine-requirements.c',
  'fu-release-common.c',
  'fu-plugin-list.c',
  'fu-remote.c',
  'fu-remote-list.c',
  'fu-security-attr-common.c',
  'fu-usb-backend.c',
  'fu-client.c',
  'fu-client-list.c',
  'fu-jcat-context.c',
  'fu-jcat-engine.c',
  'fu-jcat-sha256-engine.c',
  'fu-jcat-sha512-engine.c',
  'fu-jcat-result.c',
] + systemd_src

if gnutls.found()
  fwupd_engine_src += 'fu-jcat-gnutls-common.c'
  fwupd_engine_src += 'fu-jcat-gnutls-pkcs7-engine.c'
endif
if libcrypto.found()
  fwupd_engine_src += 'fu-jcat-libcrypto-common.c'
  fwupd_engine_src += 'fu-jcat-libcrypto-pkcs7-engine.c'
endif

if giounix.found()
  fwupd_engine_src += 'fu-engine-installer.c'
endif
if host_machine.system() in ['linux', 'android']
  fwupd_engine_src += 'fu-udev-backend.c'
endif
if bluez.allowed()
  fwupd_engine_src += 'fu-bluez-backend.c'
  fwupd_engine_src += 'fu-bluez-device.c'
endif
fwupd_android_bluetooth_rs = []
if android_bluetooth
  fwupd_android_bluetooth_rs = custom_target(
    'fu-android-bluetooth-rs',
    input: 'fu-android-bluetooth.rs',
    output: ['fu-android-bluetooth-struct.c', 'fu-android-bluetooth-struct.h'],
    command: [
      python3,
      join_paths(meson.project_source_root(), 'libfwupdplugin', 'rustgen.py'),
      '@INPUT@',
      '--outc',
      '@OUTPUT0@',
      '--outh',
      '@OUTPUT1@',
      '--include',
      'fwupdplugin.h',
      '--prefix',
      'Fu',
    ],
  )
  fwupd_engine_src += 'fu-android-bluetooth-common.c'
  fwupd_engine_src += 'fu-android-bluetooth-backend.c'
  fwupd_engine_src += 'fu-android-bluetooth-device.c'
  engine_dep += binder_ndk
endif

# include event message file
if host_machine.system() == 'windows'
  windmc = find_program('windmc')
  fwupd_rc = custom_target(
    'fwupd-rc',
    input: 'fwupd-windows.mc',
    output: 'fwupd-windows.rc',
    command: [windmc, '@INPUT@', '--rcdir', meson.current_build_dir()],
  )
  windows = import('windows')
  fwupd_engine_src += windows.compile_resources(fwupd_rc)
endif

fwupdcli_rs = custom_target(
  'fu-cli-rs',
  input: 'fu-cli.rs',
  output: ['fu-cli-struct.c', 'fu-cli-struct.h'],
  command: [
    python3,
    join_paths(meson.project_source_root(), 'libfwupdplugin', 'rustgen.py'),
    '@INPUT@',
    '--outc',
    '@OUTPUT0@',
    '--outh',
    '@OUTPUT1@',
    '--include',
    'fwupdplugin.h',
    '--prefix',
    'Fu',
  ],
)
fwupdcli = library(
  'fwupdcli',
  fwupdcli_rs,
  sources: [
    'fu-console.c',
    'fu-cli-common.c',
    'fu-cli.c',
    systemd_src,
  ],
  install: get_option('default_library') != 'static',
  install_rpath: libdir_pkg,
  install_dir: libdir_pkg,
  include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
  dependencies: [client_dep, giounix],
  link_with: [fwupd, fwupdplugin],
)

if build_daemon == 'dbus'
  dbus_interface = custom_target(
    'fwupd-generate-dbus-interface',
    input: 'org.freedesktop.fwupd.xml',
    output: 'org.freedesktop.fwupd.xml',
    command: [generate_dbus_interface, '@INPUT@', '@OUTPUT@'],
    install: true,
    install_tag: 'runtime',
    install_dir: join_paths(datadir, 'dbus-1', 'interfaces'),
  )
endif

if build_daemon == 'dbus'
  executable(
    'fwupdmgr',
    sources: [
      'fu-debug.c',
      'fu-dbus-cli.c',
      client_src,
    ],
    include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
    dependencies: [libfwupd_deps, client_dep],
    link_with: [fwupd, fwupdplugin, fwupdcli],
    install: true,
    install_rpath: libdir_pkg,
    install_dir: bindir,
  )
endif

if tui.allowed()
  fwupdtui_conf = configuration_data()
  fwupdtui_conf.set('FWUPD_VERSION', fwupd_version)
  fwupdtui_conf.set('libdir', libdir)
  fwupdtui_conf.set('localedir', localedir)
  fwupdtui = configure_file(
    input: 'fwupdtui/fwupdtui.py',
    output: 'fwupdtui',
    configuration: fwupdtui_conf,
    install: true,
    install_dir: bindir,
    install_mode: 'rwxr-xr-x',
    install_tag: 'runtime',
  )
  if get_option('tests')
    fwupdtui_test_env = environment()
    fwupdtui_test_env.set('G_DEBUG', 'fatal-criticals')
    fwupdtui_test_env.prepend('PYTHONPATH', meson.current_source_dir() / 'fwupdtui')
    fwupdtui_test_env.prepend(
      'GI_TYPELIB_PATH',
      join_paths(meson.project_build_root(), 'libfwupd'),
    )
    fwupdtui_test_env.prepend(
      'LD_LIBRARY_PATH',
      join_paths(meson.project_build_root(), 'libfwupd'),
    )
    test(
      'fwupdtui-test',
      python3,
      args: ['-m', 'pytest', files('fwupdtui/test_fwupdtui.py')],
      depends: fwupd_gir[1],
      env: fwupdtui_test_env,
    )
  endif
endif

if build_daemon == 'dbus'
  resources_src = gnome.compile_resources(
    'fwupd-resources',
    'fwupd-dbus.gresource.xml',
    c_name: 'fu',
    dependencies: [dbus_interface],
  )
else
  resources_src = gnome.compile_resources(
    'fwupd-resources',
    'fwupd.gresource.xml',
    c_name: 'fu',
  )
endif

# generate a header file that allows us to instantiate the plugins without copy-pasting or
# duplicating the meson build logic in the engine
plugin_names = []
foreach lib : plugin_builtins
  plugin_names += lib.full_path()
endforeach
plugins_hdr = custom_target(
  'fwupd-generate-plugins-header',
  output: 'fu-plugin-builtin.h',
  command: [generate_plugins_header, '@OUTPUT@', '.', ','.join(plugin_names)],
)

# build all the plugins and engine into one installed library
fwupdengine_rs = custom_target(
  'fu-engine-rs',
  input: 'fu-engine.rs',
  output: ['fu-engine-struct.c', 'fu-engine-struct.h'],
  command: [
    python3,
    join_paths(meson.project_source_root(), 'libfwupdplugin', 'rustgen.py'),
    '@INPUT@',
    '--outc',
    '@OUTPUT0@',
    '--outh',
    '@OUTPUT1@',
    '--include',
    'fwupdplugin.h',
    '--prefix',
    'Fu',
  ],
)
fwupdengine = library(
  'fwupdengine',
  fwupdengine_rs,
  fwupd_android_bluetooth_rs,
  resources_src,
  plugins_hdr,
  sources: fwupd_engine_src,
  install: get_option('default_library') != 'static',
  install_rpath: libdir_pkg,
  install_dir: libdir_pkg,
  include_directories: plugin_incdirs,
  dependencies: [engine_dep],
  link_whole: [plugin_builtins],
  link_with: [fwupd, fwupdplugin],
)

executable(
  'fwupdtool',
  fwupdcli_rs,
  fwupdengine_rs,
  plugins_hdr,
  export_dynamic: true,
  sources: ['fu-engine-cli.c'],
  include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
  dependencies: [libfwupd_deps, client_dep, valgrind],
  link_with: [fwupdengine, fwupdcli, plugin_libs],
  install: true,
  install_rpath: libdir_pkg,
  install_dir: bindir,
)

if build_daemon != 'none'
  if get_option('man')
    custom_target(
      'fwupdmgr.1',
      input: 'fwupdmgr.md',
      output: 'fwupdmgr.1',
      command: [
        generate_man,
        '@INPUT@',
        '-o',
        '@OUTPUT@',
        '--replace',
        'PACKAGE_VERSION',
        fwupd_version,
      ],
      install: true,
      install_tag: 'man',
      install_dir: join_paths(mandir, 'man1'),
    )
  endif
  if build_docs
    md_targets += custom_target(
      'fwupdmgr.md',
      input: 'fwupdmgr.md',
      output: 'fwupdmgr.md',
      command: [
        generate_man,
        '@INPUT@',
        '-o',
        '@OUTPUT@',
        '--replace',
        'PACKAGE_VERSION',
        fwupd_version,
        '--md',
      ],
    )
    man_md += ['"fwupdmgr.md"']
  endif
endif
if tui.allowed() and get_option('man')
  custom_target(
    'fwupdtui.1',
    input: 'fwupdtui.md',
    output: 'fwupdtui.1',
    command: [
      generate_man,
      '@INPUT@',
      '-o',
      '@OUTPUT@',
      '--replace',
      'PACKAGE_VERSION',
      fwupd_version,
    ],
    install: true,
    install_tag: 'man',
    install_dir: join_paths(mandir, 'man1'),
  )
endif
if build_docs and build_standalone
  md_targets += custom_target(
    'fwupdtui.md',
    input: 'fwupdtui.md',
    output: 'fwupdtui.md',
    command: [
      generate_man,
      '@INPUT@',
      '-o',
      '@OUTPUT@',
      '--replace',
      'PACKAGE_VERSION',
      fwupd_version,
      '--md',
    ],
  )
  man_md += ['"fwupdtui.md"']
endif
if build_standalone
  if get_option('man')
    custom_target(
      'fwupdtool.1',
      input: 'fwupdtool.md',
      output: 'fwupdtool.1',
      command: [
        generate_man,
        '@INPUT@',
        '-o',
        '@OUTPUT@',
        '--replace',
        'PACKAGE_VERSION',
        fwupd_version,
      ],
      install: true,
      install_tag: 'man',
      install_dir: join_paths(mandir, 'man1'),
    )
  endif
  if build_docs
    md_targets += custom_target(
      'fwupdtool.md',
      input: 'fwupdtool.md',
      output: 'fwupdtool.md',
      command: [
        generate_man,
        '@INPUT@',
        '-o',
        '@OUTPUT@',
        '--replace',
        'PACKAGE_VERSION',
        fwupd_version,
        '--md',
      ],
    )
    man_md += ['"fwupdtool.md"']
  endif
endif

# the StartServiceCtrlDispatcherA design is so different use a different source file
if host_machine.system() == 'windows'
  daemon_loader_src = 'fu-main-windows.c'
else
  daemon_loader_src = 'fu-main.c'
endif

if build_daemon == 'dbus'
  executable(
    'fwupd',
    fwupdengine_rs,
    plugins_hdr,
    sources: [daemon_loader_src, 'fu-daemon.c', 'fu-dbus-daemon.c'],
    include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
    dependencies: [valgrind, libsystemd, engine_dep],
    link_with: [fwupdengine, plugin_libs],
    install: true,
    install_rpath: libdir_pkg,
    install_dir: daemon_dir,
  )

endif

if build_daemon == 'binder'
  add_languages(
    'cpp',
    native: false,
  )

  if get_option('binder_vintf_stability')
    binder_stability_args = ['-DBINDER_STABILITY_SUPPORT']
  else
    binder_stability_args = []
  endif

  aidl_prog = find_program(
    'aidl',
    required: true,
  )
  aidl_dir = join_paths(
    meson.project_source_root(),
    'contrib',
    'android',
    'aidl',
  )

  aidl_files = [
    'IFwupd',
    'IFwupdEventListener',
    'FwupdDevice',
    'FwupdHwid',
    'FwupdInstallRequest',
    'FwupdMetadata',
    'FwupdPlugin',
    'FwupdProperties',
    'FwupdRelease',
    'FwupdRemote',
    'FwupdRequest',
    'FwupdKeyValue',
    'FwupdBiosSetting',
    'FwupdSecurityAttr',
  ]

  # the interface AIDL files generate C++ with global constructors that call
  # into libbinder_ndk at load time (to register the binder interface class),
  # which is only functional when running on a real Android binder stack
  aidl_interface_files = [
    'IFwupd',
    'IFwupdEventListener',
  ]

  aidl_generated_src = []
  # parcelable-only subset, safe to link into host-run unit tests
  aidl_generated_parcelable_src = []
  foreach a : aidl_files
    aidl_target = custom_target(
      'aidl_gen_' + a,
      input: join_paths(aidl_dir, 'org', 'freedesktop', 'fwupd', a + '.aidl'),
      output: [a + '.cpp', a + '.h'],
      command: [
        'sh',
        '-c',
        # Run AIDL with VINTF stability flags, then copy to root
        '"$2" --lang=ndk --structured --stability vintf -I"$3" --out="$1" --header_out="$1" "$4" && ' + 'cp "$1/org/freedesktop/fwupd/$5.cpp" "$1/" && ' + 'cp "$1/aidl/org/freedesktop/fwupd/$5.h" "$1/"',
        'sh',
        '@OUTDIR@',
        aidl_prog.full_path(),
        aidl_dir,
        '@INPUT@',
        a,
      ],
    )
    aidl_generated_src += aidl_target
    if a not in aidl_interface_files
      aidl_generated_parcelable_src += aidl_target
    endif
  endforeach

  # include the src/ build directory, which holds the generated AIDL headers
  aidl_inc = include_directories('.')

  executable(
    'fwupd',
    fwupdengine_rs,
    plugins_hdr,
    sources: [
      daemon_loader_src,
      'fu-daemon.c',
      'fu-binder-common.cpp',
      'fu-binder-daemon.c',
      'fu-binder-daemon-bridge.cpp',
    ] + aidl_generated_src,
    include_directories: [
      root_incdir,
      fwupd_incdir,
      fwupdplugin_incdir,
      binder_ndk_platform_incdir,
      aidl_inc,
    ],
    dependencies: [
      valgrind,
      libsystemd,
      engine_dep,
      binder_ndk,
    ],
    link_with: [
      fwupdengine,
      plugin_libs,
    ],
    link_language: 'cpp',
    install: true,
    install_rpath: libdir_pkg,
    install_dir: daemon_dir,
    c_args: binder_stability_args,
    cpp_args: binder_stability_args,
    # needed for AIBinder_markVintfStability
    link_args: ['-Wl,--unresolved-symbols=ignore-in-object-files'],
  )

  fwupdmgr = executable(
    'fwupdmgr',
    sources: [
      'fu-binder-cli.c',
      'fu-binder-common.cpp',
      'fu-debug.c',
      'fu-binder-cli-bridge.cpp',
    ] + aidl_generated_src,
    include_directories: [
      root_incdir,
      fwupd_incdir,
      fwupdplugin_incdir,
      binder_ndk_platform_incdir,
      aidl_inc,
    ],
    dependencies: [
      libfwupd_deps,
      client_dep,
      binder_ndk,
    ],
    link_with: [
      fwupd,
      fwupdplugin,
      fwupdcli,
    ],
    c_args: binder_stability_args,
    cpp_args: binder_stability_args,
    link_language: 'cpp',
    install: true,
    install_rpath: libdir_pkg,
    # needed for AIBinder_markVintfStability
    link_args: ['-Wl,--unresolved-symbols=ignore-in-object-files'],
  )
  if get_option('tests')
    # binder-specific
    e = executable(
      'fu-binder-test',
      sources: [
        'fu-binder-common.cpp',
        'fu-binder-test.cpp',
      ] + aidl_generated_parcelable_src,
      include_directories: [
        root_incdir,
        fwupd_incdir,
        fwupdplugin_incdir,
        binder_ndk_platform_incdir,
        aidl_inc,
      ],
      dependencies: [
        libfwupd_deps,
        client_dep,
        binder_ndk,
      ],
      link_with: [
        fwupd,
        fwupdplugin,
        libfutest,
      ],
      link_language: 'c',
    )
    test(
      'fu-binder-test',
      e,
      timeout: 30,
    )
  endif
endif

if get_option('tests')
  src_tests_env = {
    'G_TEST_BUILDDIR': meson.current_build_dir(),
    'G_TEST_SRCDIR': meson.current_source_dir(),
  }

  test_names = [
    'cabinet',
    'cli',
    'client-list',
    'console',
    'device-list',
    'engine',
    'engine-gtypes',
    'engine-helper',
    'engine-request',
    'engine-requirements',
    'engine-udev',
    'history',
    'idle',
    'plugin-list',
    'release',
    'remote',
    'remote-list',
    'security-attr-common',
    'usb-backend',
  ]
  if bluez.allowed()
    test_names += 'bluez-device'
  endif
  if android_bluetooth
    test_names += 'android-bluetooth-device'
  endif
  if jcat_crypto in ['gnutls', 'libcrypto']
    test_names += 'jcat'
  endif
  if host_machine.system() in ['linux', 'android']
    test_names += 'udev-backend'
  endif
  foreach test_name : test_names
    test_src = ['fu-' + test_name + '-test.c']
    if test_name == 'udev-backend'
      test_src += ['fu-test-other-device.c', 'fu-test-scaler-device.c']
    endif
    e = executable(
      'fu-' + test_name + '-test',
      fwupdcli_rs,
      fwupdengine_rs,
      fwupd_android_bluetooth_rs,
      colorhug_test_firmware,
      hwid_test_firmware,
      multiple_rels_test_firmware,
      noreqs_test_firmware,
      plugins_hdr,
      firmware_xml_gz_jcat,
      sources: test_src,
      include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
      dependencies: [engine_dep],
      link_with: [fwupdengine, fwupdcli, libfutest, plugin_libs],
      c_args: ['-DSRCDIR="' + meson.current_source_dir() + '"'],
    )
    test(
      'fu-' + test_name + '-test',
      e,
      timeout: 180,
      env: src_tests_env,
    )
  endforeach

  # daemon-specific
  e = executable(
    'fu-daemon-test',
    fwupdengine_rs,
    hwid_test_firmware,
    plugins_hdr,
    sources: ['fu-daemon-test.c', 'fu-daemon.c'],
    include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
    dependencies: [engine_dep],
    link_with: [fwupdengine, libfutest, plugin_libs],
    c_args: ['-DSRCDIR="' + meson.current_source_dir() + '"'],
  )
  test(
    'fu-daemon-test',
    e,
    timeout: 180,
    env: src_tests_env,
  )
  if libsystemd.found()
    e = executable(
      'fu-systemd-test',
      sources: ['fu-systemd-test.c', 'fu-systemd.c'],
      include_directories: [root_incdir, fwupd_incdir],
      dependencies: [libfwupd_deps, fwupdplugin_rs_dep],
      link_with: [fwupd],
    )
    test(
      'fu-systemd-test',
      e,
      timeout: 180,
      env: src_tests_env,
    )
  endif

  if polkit.found()
    e = executable(
      'fu-polkit-test',
      sources: ['fu-polkit-test.c', 'fu-polkit-agent.c'],
      include_directories: [root_incdir, fwupd_incdir, fwupdplugin_incdir],
      dependencies: [libfwupd_deps, fwupd_rs_dep],
      link_with: [fwupdplugin],
    )
    test(
      'fu-polkit-test',
      e,
      env: src_tests_env,
    )
  endif
endif
