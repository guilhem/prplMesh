#!/bin/bash
# Resolve the exact signed release with stock OpenWrt dependencies, without running any scripts.
set -euo pipefail
export LC_ALL=C

current=$(realpath -e "$1")
feed=$(realpath -e "$2")
tools=$(realpath -e "$3")
work=$(mktemp -d "${TMPDIR:?}/check-luci.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/keys"
cp "$tools/openwrt-25.12.pem" "$work/keys/"
cp "$current/prplmesh.pem" "$work/keys/published.pem"
cp "$feed/prplmesh.pem" "$work/keys/candidate.pem"
(cd "$feed" && sha256sum -c SHA256SUMS)

release=25.12.6
mirror=https://downloads.openwrt.org/releases/$release
apk=("$tools/bin/apk" --logfile=no --keys-dir "$work/keys")
for arch in mipsel_24kc aarch64_generic; do
    case "$arch" in
        mipsel_24kc) target=ramips/mt7621 ;;
        aarch64_generic) target=rockchip/armv8 ;;
    esac
    dir=$feed/$release/$arch
    "${apk[@]}" --no-network verify "$dir/packages.adb" "$dir"/*.apk
    # Use only the current release. A historical APK left in the index could hide a broken update.
    "${apk[@]}" --no-network adbdump "$dir/packages.adb" > "$work/index"
    awk '$1 == "-" && $2 == "name:" { name=$3 } $1 == "version:" { print name "-" $2 ".apk" }' \
        "$work/index" | sort > "$work/listed"
    (cd "$dir" && printf '%s\n' *.apk | sort) > "$work/files"
    test "$(wc -l < "$work/files")" -eq 6
    diff -u "$work/files" "$work/listed"

    printf '%s\n' "$dir/packages.adb" "$mirror/targets/$target/packages/packages.adb" \
        "$mirror/packages/$arch/"{base,packages,luci}/packages.adb > "$work/repos"
    for role in prplmesh prplmesh-agent; do
        root=$work/$arch-$role
        mkdir "$root"
        "${apk[@]}" --root "$root" --arch "$arch" --repositories-file /dev/null --no-network \
            add --usermode --no-scripts --initdb
        echo "Checking LuCI with $role on $arch"
        "${apk[@]}" --root "$root" --arch "$arch" --repositories-file "$work/repos" --no-cache \
            add --simulate --usermode --no-scripts "$role" luci-app-prplmesh luci-i18n-prplmesh-fr
    done
done
