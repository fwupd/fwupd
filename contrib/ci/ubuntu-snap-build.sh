#!/bin/sh
set -e
set -x

# platform to build, as named in .snapcraft.yaml
SNAP_PLATFORM="${SNAP_PLATFORM:-amd64}"

while [ "$#" -gt 0 ]; do
    case "$1" in
    --snap-platform)
        if [ "$#" -lt 2 ] || [ -z "$2" ]; then
            echo "missing argument for --snap-platform" >&2
            exit 2
        fi
        SNAP_PLATFORM="$2"
        shift 2
        ;;
    --snap-platform=*)
        SNAP_PLATFORM="${1#*=}"
        if [ -z "${SNAP_PLATFORM}" ]; then
            echo "missing argument for --snap-platform" >&2
            exit 2
        fi
        shift
        ;;
    -h | --help)
        echo "Usage: $0 [--snap-platform <platform>]"
        exit 0
        ;;
    *)
        echo "unknown argument: $1" >&2
        echo "Usage: $0 [--snap-platform <platform>]" >&2
        exit 2
        ;;
    esac
done

git config --global --add safe.directory "$(pwd)"

# only rebuild the fwupd part, the other parts are restored from the cache
snapcraft clean --destructive-mode --platform "${SNAP_PLATFORM}" fwupd
snapcraft pack --destructive-mode --platform "${SNAP_PLATFORM}"
