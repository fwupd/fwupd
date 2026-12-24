#!/usr/bin/env bash
# Build an unsigned Ubuntu source package suitable for uploading to a Launchpad PPA.
#
# Usage: ubuntu-source-package.sh <series-codename> <series-release> [output-dir]
#   e.g. ubuntu-source-package.sh resolute 26.04 source-output
#
# Must be run from the root of a git checkout that includes tags.
set -euxo pipefail

CODENAME=${1:?missing series codename, e.g. resolute}
RELEASE=${2:?missing series release, e.g. 26.04}
OUTDIR=$(realpath -m "${3:-source-output}")

export DEBFULLNAME="${DEBFULLNAME:-fwupd CI}"
export DEBEMAIL="${DEBEMAIL:-fwupd@lists.fwupd.org}"

SRCDIR=$(pwd)
WORKDIR=$(mktemp -d)
trap 'rm -rf "$WORKDIR"' EXIT

# a tagged release uses the tag as the upstream version, anything else is a
# snapshot that sorts above the last release
if TAG=$(git describe --tags --exact-match --match '[0-9]*.[0-9]*.[0-9]*' 2>/dev/null); then
    UPSTREAM=$TAG
else
    # release tags are not always ancestors of main, so use the highest tag
    # and the total commit count to keep snapshots monotonic
    LAST=$(git tag --list '[0-9]*.[0-9]*.[0-9]*' --sort=-v:refname | head -n1)
    COUNT=$(git rev-list --count HEAD)
    HASH=$(git rev-parse --short=8 HEAD)
    UPSTREAM="${LAST}+git${COUNT}.${HASH}"
fi
# the "~" makes each series a distinct version, and sort below a later series
VERSION="${UPSTREAM}-1~${RELEASE}"

# upstream tree
SRC="$WORKDIR/fwupd-${UPSTREAM}"
mkdir -p "$SRC"
git archive --format=tar HEAD | tar -C "$SRC" -xf -

# Launchpad builders have no network access, so vendor the Rust crates into the
# upstream tarball and point cargo at them
make -C "$SRC" -f contrib/debian/rules vendor-crates

# upstream tarball; each series shares the same orig filename in the PPA, so
# it has to be reproducible as Launchpad rejects a different file of that name
ORIG="$WORKDIR/fwupd_${UPSTREAM}.orig.tar.xz"
tar -C "$WORKDIR" -cf - \
    --sort=name \
    --mtime="@$(git log -1 --format=%ct HEAD)" \
    --owner=0 --group=0 --numeric-owner \
    --mode=go-w \
    --format=gnu \
    "fwupd-${UPSTREAM}" | xz -9 -T1 >"$ORIG"

# debian packaging
pushd "$SRC"
cp -a contrib/debian .
./fwupbuild generate-debian-packaging copyright \
    --template ./debian/copyright.in -o ./debian/copyright
./fwupbuild generate-debian-packaging control \
    --template ./debian/control.in -o ./debian/control
# these dh sequences are Debian-only; gir.pm is shipped by gobject-introspection
sed -i -E '/^[[:space:]]*dh-sequence-(cruft|gir),?$/d' ./debian/control
# PPA builds vendor Rust crates into the orig tarball instead of using Debian crate packages
sed -i -E '/^[[:space:]]*(dh-cargo|librust-)[^,]*,?$/d' ./debian/control
# Ubuntu 24.04 (noble) ships python3-textual 0.1.13 (< 0.50), so fwupdtui cannot be built
if [ "$CODENAME" = "noble" ]; then
    sed -i -E '/^[[:space:]]*python3-textual[^,]*,?$/d' ./debian/control
    sed -i -E '/^[[:space:]]*fwupd-tui,?$/d' ./debian/control
    awk 'BEGIN { RS="" } $0 !~ /^Package: fwupd-tui\n/ { if (n++) print ""; print }' ./debian/control >./debian/control.tmp
    mv ./debian/control.tmp ./debian/control
    rm -f ./debian/fwupd-tui.install
fi
EDITOR=/bin/true dch --create --package fwupd -v "$VERSION" -D "$CODENAME" \
    "Automated build of ${UPSTREAM}"

# unsigned, signing is done in a separate job; -sa includes the orig tarball
dpkg-buildpackage -us -uc -S -sa -d
popd

mkdir -p "$OUTDIR"
mv "$WORKDIR"/fwupd_* "$OUTDIR"/
ls -l "$OUTDIR"
cd "$SRCDIR"
