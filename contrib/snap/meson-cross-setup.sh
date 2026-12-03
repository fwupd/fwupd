#!/bin/sh
set -eu

# meson-parameters only takes fixed strings, so the cross file is always
# passed to meson: the real definition when cross compiling, otherwise a
# minimal one (meson needs pkg-config and the multiarch libdir as soon as
# it is cross)
outdir="${1:?usage: $0 <build-dir>}"
build_on="${CRAFT_ARCH_BUILD_ON:?CRAFT_ARCH_BUILD_ON must be set}"
build_for="${CRAFT_ARCH_BUILD_FOR:?CRAFT_ARCH_BUILD_FOR must be set}"
triplet="${CRAFT_ARCH_TRIPLET_BUILD_FOR:?CRAFT_ARCH_TRIPLET_BUILD_FOR must be set}"

if [ "${build_on}" != "${build_for}" ]; then
    case "${build_for}" in
    arm64)
        cpu_family=aarch64
        cpu=aarch64
        ;;
    *)
        echo "unsupported cross target ${build_for}" >&2
        exit 1
        ;;
    esac

    # target binaries needed at build time (e.g. g-ir-scanner dumper) run in qemu
    cat >"${outdir}/qemu-wrapper.sh" <<EOF
#!/bin/sh
QEMU_LD_PREFIX=/ exec qemu-${cpu} "\$@"
EOF

    # a single executable is needed, g-ir-scanner can not run 'env ... pkg-config'
    cat >"${outdir}/pkg-config-target.sh" <<EOF
#!/bin/sh
PKG_CONFIG_LIBDIR=/usr/lib/${triplet}/pkgconfig:/usr/share/pkgconfig exec pkg-config "\$@"
EOF

    # meson's generate_gir does not forward exe_wrapper to g-ir-scanner, so
    # route the introspection dumper through qemu explicitly
    cat >"${outdir}/g-ir-scanner-target.sh" <<EOF
#!/bin/sh
exec g-ir-scanner --use-binary-wrapper="${outdir}/qemu-wrapper.sh" "\$@"
EOF

    chmod +x \
        "${outdir}/qemu-wrapper.sh" \
        "${outdir}/pkg-config-target.sh" \
        "${outdir}/g-ir-scanner-target.sh"

    cat >"${outdir}/cross.txt" <<EOF
[binaries]
c = '${triplet}-gcc'
cpp = '${triplet}-g++'
ar = '${triplet}-ar'
strip = '${triplet}-strip'
pkg-config = '${outdir}/pkg-config-target.sh'
g-ir-scanner = '${outdir}/g-ir-scanner-target.sh'
rust = ['rustc', '--target', '${cpu}-unknown-linux-gnu']
exe_wrapper = '${outdir}/qemu-wrapper.sh'

[properties]
needs_exe_wrapper = true
rust_target = '${cpu}-unknown-linux-gnu'

[built-in options]
libdir = 'lib/${triplet}'

[host_machine]
system = 'linux'
cpu_family = '${cpu_family}'
cpu = '${cpu}'
endian = 'little'
EOF
else
    cat >"${outdir}/cross.txt" <<EOF
[binaries]
pkg-config = 'pkg-config'

[built-in options]
libdir = 'lib/${triplet}'
EOF
fi
