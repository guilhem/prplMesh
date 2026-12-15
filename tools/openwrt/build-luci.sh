#!/bin/bash
# Build the architecture-independent LuCI packages once for both OpenWrt feeds.
set -euo pipefail
umask 022
unset APK_SIGNING_KEY APK_SIGNING_KEY_PEM
tools=false
if [[ ${1-} == --tools ]]; then
    tools=true
    shift
fi
if [[ $# != 1 || -z ${1-} || -e $1 || -L $1 ]]; then
    echo "Usage: build-luci.sh [--tools] NEW_OUTPUT_DIRECTORY" >&2
    exit 1
fi
out=$(realpath -m -- "$1")
cd "$(dirname "$(realpath "$0")")/../.."
if ! $tools; then
    node tests/openwrt/luci.test.mjs
fi

export PATH=/usr/bin:/bin:/usr/sbin:/sbin
tmp=$(realpath -e -- "${TMPDIR:?Set TMPDIR to a disk-backed directory}")
work=$(mktemp -d "$tmp/luci.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
export TMPDIR="$work"

unpack() {
    local url=$1 sha=$2 dest=$3
    shift 3
    curl -fsSL --retry 3 "$url" -o "$work/archive"
    echo "$sha  $work/archive" | sha256sum -c -
    mkdir "$work/$dest"
    tar --no-same-owner --strip-components=1 -xf "$work/archive" -C "$work/$dest" "$@"
    rm -- "$work/archive"
}

# Trusted jobs fetch their own apk executable rather than taking one from a build artifact.
files=()
if $tools; then
    files=(--wildcards '*/staging_dir/host/bin/*apk*'
           '*/staging_dir/host/lib/'{ld-linux-x86-64.so.2,libc.so.6,libpthread.so.0,runas.so})
fi
unpack https://downloads.openwrt.org/releases/25.12.6/targets/ramips/mt7621/openwrt-sdk-25.12.6-ramips-mt7621_gcc-14.3.0_musl.Linux-x86_64.tar.zst \
    e4e3f25962ddf3ed55207fed456ecd1d6e55f3482c976b3183a640df6ef0adf0 sdk "${files[@]}"
host=$work/sdk/staging_dir/host
if $tools; then
    unpack https://sources.openwrt.org/openwrt-keyring-2025.12.10~f0670054.tar.zst \
        a8e0c09678109c576a54ed5101ac83131015533da899c10d9e276c200cf97b1b keyring
    "$host/bin/apk" --version
    mkdir "$out"
    cp -a "$host"/{bin,lib} "$work/keyring/apk/openwrt-25.12.pem" "$out/"
    exit 0
fi

# These are the SDK's base, packages and LuCI feed revisions.
unpack https://codeload.github.com/openwrt/openwrt/tar.gz/64900e756efa667774214f9c6b17c113222e01f7 \
    c80b17d67a75b3a647d82187329bfdbf83b237f895d45b2beae3aad8a73f813a base
unpack https://codeload.github.com/openwrt/packages/tar.gz/093d551675b1119a06ef224d419905e8d6b2af1a \
    ee61318a1120f9b74b2a54ba707ad1036094028249747466c591baa024d485bd packages
unpack https://codeload.github.com/openwrt/luci/tar.gz/75a306df84a020c57a631ef5b4c02ace56d93387 \
    9365b8ce335bdc5b41ac12155bbb85a4161b8835a992c4cda44ad73b4660e2d5 luci

app=applications/luci-app-prplmesh
"$work/luci/build/i18n-scan.pl" "$app" >"$work/prplmesh.pot"
msgcmp --use-untranslated "$app/po/templates/prplmesh.pot" "$work/prplmesh.pot"
msgcmp "$app/po/fr/prplmesh.po" "$work/prplmesh.pot"
msgfmt --check-format --statistics -o /dev/null "$app/po/fr/prplmesh.po"
cp -a "$app" "$work/sdk/package/"
cd "$work/sdk"
printf 'src-link %s %s\n' base "$work/base/package" packages "$work/packages" luci "$work/luci" >feeds.conf
./scripts/feeds update -a
./scripts/feeds install luci-base rpcd-mod-iwinfo coreutils-timeout
printf '%s\n' '# CONFIG_ALL is not set' '# CONFIG_ALL_KMODS is not set' \
    '# CONFIG_ALL_NONSHARED is not set' '# CONFIG_SIGNED_PACKAGES is not set' \
    'CONFIG_PACKAGE_luci-app-prplmesh=m' 'CONFIG_LUCI_LANG_fr=y' \
    'CONFIG_PACKAGE_luci-i18n-prplmesh-fr=m' >.config
make defconfig
make -j"${JOBS:-3}" package/luci-app-prplmesh/compile V=s

artifacts=()
for name in luci-app-prplmesh luci-i18n-prplmesh-fr; do
    packages=(bin/packages/mipsel_24kc/base/"$name"-*.apk)
    [[ ${#packages[@]} == 1 && -f ${packages[0]} ]]
    "$host/bin/apk" --no-network --logfile=no --allow-untrusted adbdump "${packages[0]}" >"$work/metadata"
    grep -Fx "  name: $name" "$work/metadata"
    grep -Fx '  arch: noarch' "$work/metadata"
    artifacts+=("${packages[0]}")
done
mkdir "$out"
cp "${artifacts[@]}" "$out/"
