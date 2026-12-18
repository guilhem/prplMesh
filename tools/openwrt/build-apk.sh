#!/bin/bash
# Build the stock OpenWrt prplMesh feed on an x86-64 Linux host.
set -euo pipefail
umask 022
export PATH=/usr/bin:/bin:/usr/sbin:/sbin
here=$(dirname "$(realpath "$0")")
usage() {
    echo "Usage: build-apk.sh OUTPUT [SOURCE_FEED TRUSTED_PUBLIC_KEY]
       build-apk.sh --compile {mipsel_24kc|aarch64_generic} OUTPUT
       build-apk.sh --from-build INPUT OUTPUT
       build-apk.sh --test-upgrade INPUT BASELINE OUTPUT" >&2
    exit 1
}

compile_only=
source_feed=
trusted_key=
baseline=
case ${1-} in
    --compile)
        [[ $# == 3 && ($2 == mipsel_24kc || $2 == aarch64_generic) ]] || usage
        compile_only=$2
        unset APK_SIGNING_KEY
        shift 2
        ;;
    --test-upgrade)
        [[ $# == 4 ]] || usage
        unset APK_SIGNING_KEY
        source_feed=$(realpath -e -- "$2")
        baseline=$(realpath -e -- "$3")
        shift 3
        ;;
    --from-build)
        # Unsigned compiler outputs are trusted only within the same CI run.
        [[ $# == 3 ]] || usage
        source_feed=$(realpath -e -- "$2")
        shift 2
        ;;
    -*) usage ;;
    *)
        [[ $# == 1 || $# == 3 ]] || usage
        if [[ $# == 3 ]]; then
            source_feed=$(realpath -e -- "$2")
            trusted_key=$(realpath -e -- "$3")
        fi
        ;;
esac
[[ ! -e $1 && ! -L $1 ]] || { echo "Output already exists: $1" >&2; exit 1; }
out=$(realpath -m -- "$1")
python3 -c 'import yaml'
tmp=$(realpath -e -- "${TMPDIR:?Set TMPDIR to a disk-backed directory}")
work=$(mktemp -d "$tmp/prpl.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
export TMPDIR="$work"
release=25.12.6
revision=12
version=6.2.0-r$revision
key=${APK_SIGNING_KEY-}
unset APK_SIGNING_KEY
if [[ -n $key ]]; then
    key=$(realpath -e -- "$key")
    [[ -f $key && -O $key && $(stat -c %a "$key") == 600 ]] ||
        { echo 'Expected a private signing key owned by you with mode 0600' >&2; exit 1; }
    openssl pkey -in "$key" -check -noout
fi

unpack() {
    local url=$1 sha=$2 dest=$3
    shift 3
    curl -fsSL --retry 3 "$url" -o "$work/archive"
    echo "$sha  $work/archive" | sha256sum -c -
    mkdir "$work/$dest"
    tar --no-same-owner --strip-components=1 -xf "$work/archive" -C "$work/$dest" "$@"
    rm -- "$work/archive"
}

build() (
    export PRPLMESH_HOSTAP_ARCHIVE="$work/wpa_supplicant-2.11.tar.gz"
    if [[ ! -f $PRPLMESH_HOSTAP_ARCHIVE ]]; then
        curl -fsSL --retry 3 https://w1.fi/releases/wpa_supplicant-2.11.tar.gz -o "$PRPLMESH_HOSTAP_ARCHIVE"
    fi
    cd "$work/$1"
    cp -a ../next/net/prplmesh package/
    cp "$work/prplMesh-fork.tar.gz" dl/
    # Use host PyYAML for the TLVF generator to avoid building a second Python.
    sed -i -e "s/^PKG_RELEASE:=1$/PKG_RELEASE:=$revision/" \
        -e '/^PKG_NAME:=prplmesh$/a PKG_BUILD_FLAGS:=gc-sections' \
        -e '/^PKG_BUILD_DEPENDS:=python3\/host python-yaml\/host$/d' \
        -e '/^include ..\/..\/lang\/python\/python3-host.mk$/d' \
        -e 's/-DBUILD_AGENT=ON/-DPRPLMESH_RELEASE_OPTIMIZATION:STRING= -DCMAKE_VISIBILITY_INLINES_HIDDEN=ON -DPRPLMESH_COMPACT_LOGS=ON -DBUILD_AGENT=ON/' \
        -e 's|-DPython3_EXECUTABLE=.*|-DPython3_EXECUTABLE=/usr/bin/python3|' package/prplmesh/Makefile
    # CMake checks the pinned digest before extracting this archive.
    sed -i "/^include .*cmake.mk/a CMAKE_OPTIONS += -DPRPLMESH_HOSTAP_ARCHIVE=$PRPLMESH_HOSTAP_ARCHIVE" package/prplmesh/Makefile
    echo "src-link base $work/base/package" >feeds.conf
    ./scripts/feeds update base
    ./scripts/feeds install -p base libubox libubus libuci libopenssl libnl-core libnl-genl libnl-route libjson-c getopt
    printf '%s\n' '# CONFIG_ALL is not set' '# CONFIG_ALL_KMODS is not set' \
        '# CONFIG_ALL_NONSHARED is not set' '# CONFIG_SIGNED_PACKAGES is not set' \
        'CONFIG_PACKAGE_prplmesh=m' >.config
    make defconfig
    grep -qx 'CONFIG_PACKAGE_prplmesh=m' .config
    make -j"${JOBS:-3}" package/prplmesh/compile V=s
)

sign_and_test() (
    arch=$1 target=$2
    host=$work/mipsel_24kc/staging_dir/host
    apk=$host/bin/apk
    local_opts=(--no-network --logfile=no --keys-dir "$work/public")
    mkdir -p "$work/feed/$release/$arch"
    cd "$work/feed/$release/$arch"
    full=prplmesh-$version.apk
    cp "$source_feed/$release/$arch/$full" .
    if [[ -n $trusted_key ]]; then
        "$apk" --keys-dir "$work/source-keys" --no-network --logfile=no verify "$full"
    fi
    # adbsign requires --allow-untrusted for locally generated unsigned files.
    "$apk" "${local_opts[@]}" adbsign --allow-untrusted --reset-signatures --sign-key "$key" "$full"
    python3 "$here/split-apk.py" "$host" "$work/public" "$full"
    for file in ./prplmesh-{agent,controller,cli}-"$version".apk; do
        "$apk" "${local_opts[@]}" adbsign --allow-untrusted --sign-key "$key" "$file"
        "$apk" "${local_opts[@]}" verify "$file"
    done
    "$apk" "${local_opts[@]}" mkndx --sign-key "$key" --output packages.adb ./*.apk
    "$apk" "${local_opts[@]}" verify packages.adb

    mirror=https://downloads.openwrt.org/releases/$release
    printf '%s\n' "$PWD/packages.adb" "$mirror/targets/$target/packages/packages.adb" \
        "$mirror/packages/$arch/base/packages.adb" >"$work/repos"
    for choice in prplmesh prplmesh-agent; do
        root=$work/root-$arch-$choice
        mkdir "$root"
        install=("$apk" --root "$root" --arch "$arch" --logfile=no --no-cache
                 --keys-dir "$work/keys" --repositories-file "$work/repos" add --usermode --no-scripts)
        "${install[@]}" --initdb "$choice=$version"
        bin=$root/usr/libexec/prplmesh/bin
        test -x "$bin/beerocks_agent"
        test "$(readlink "$bin/prplmesh-dpp")" = ieee1905_transport
        "$here/../../tests/openwrt/test_init.sh" "$root/etc/init.d/prplmesh"
        config=$root/etc/config/prplmesh
        grep -Eq "^[[:space:]]*option enabled '0'$" "$config"
        grep -Eq "^[[:space:]]*option steering_enabled '0'$" "$config"
        if grep -Eq '^[[:space:]]*(config bss_profile|option (ssid|key_passphrase|mode_enabled|use_explicit_bss_profiles))([[:space:]]|$)' "$config"; then
            echo "Wi-Fi profiles must stay in OpenWrt" >&2
            exit 1
        fi
        if compgen -G "$root/usr/lib/libprplmesh_hostapd.so*" >/dev/null; then
            echo "Unexpected hostapd configuration library" >&2
            exit 1
        fi
        if [[ $choice == prplmesh-agent ]]; then
            grep -q "option management_mode 'Multi-AP-Agent'" "$root/etc/config/prplmesh"
            test ! -e "$bin/beerocks_controller"
            test ! -e "$bin/beerocks_cli"
            test ! -e "$root/usr/lib/libbml.so.6"
            "${install[@]}" prplmesh-controller prplmesh-cli
        fi
        test -x "$bin/beerocks_controller"
        test -x "$bin/beerocks_cli"
    done
    if [[ -n $baseline ]]; then
        "$here/test-upgrade.sh" "$apk" "$baseline" "$source_feed" "$release" "$arch" "$version"
    fi
)

sdk_files=()
if [[ -n $trusted_key ]]; then
    mkdir "$work/source-keys"
    cp -- "$trusted_key" "$work/source-keys/prplmesh.pem"
fi
if [[ -n $source_feed ]]; then
    for arch in mipsel_24kc aarch64_generic; do
        file=$source_feed/$release/$arch/prplmesh-$version.apk
        [[ -f $file && ! -L $file ]] || { echo "Expected package: $file" >&2; exit 1; }
    done
    # Repacking only needs apk, fakeroot, their wrappers and host libraries.
    sdk_files=(--wildcards --exclude='libclang*' --exclude='libLLVM*'
               '*/staging_dir/host/bin/*apk*' '*/staging_dir/host/bin/*fake*'
               '*/staging_dir/host/lib/*.so*')
fi

targets=https://downloads.openwrt.org/releases/$release/targets
if [[ $compile_only != aarch64_generic ]]; then
    unpack "$targets/ramips/mt7621/openwrt-sdk-$release-ramips-mt7621_gcc-14.3.0_musl.Linux-x86_64.tar.zst" \
        e4e3f25962ddf3ed55207fed456ecd1d6e55f3482c976b3183a640df6ef0adf0 mipsel_24kc "${sdk_files[@]}"
fi
if [[ -z $source_feed && $compile_only != mipsel_24kc ]]; then
    unpack "$targets/rockchip/armv8/openwrt-sdk-$release-rockchip-armv8_gcc-14.3.0_musl.Linux-x86_64.tar.zst" \
        2a45cbfa7e6cce588d006039205afba03bd242e90d2df4dc442920716a642ce0 aarch64_generic
fi
if [[ -z $source_feed ]]; then
    unpack https://codeload.github.com/openwrt/openwrt/tar.gz/64900e756efa667774214f9c6b17c113222e01f7 \
        c80b17d67a75b3a647d82187329bfdbf83b237f895d45b2beae3aad8a73f813a base
    unpack https://codeload.github.com/openwrt/packages/tar.gz/38964b237e86f50b710b6784c883f0235d6435dd \
        013e93f67315023276bea3ae505577f81748bf51a2ab08def8d3ea3f42bf6cba next
    "$here/prepare-source.sh" "$work/next/net/prplmesh" "$work/prplMesh-fork.tar.gz"
    source_feed=$work/built
    for arch in mipsel_24kc aarch64_generic; do
        [[ -z $compile_only || $arch == "$compile_only" ]] || continue
        build "$arch"
        mkdir -p "$source_feed/$release/$arch"
        mv "$work/$arch/bin/packages/$arch/base/prplmesh-$version.apk" "$source_feed/$release/$arch/"
    done
    if [[ -n $compile_only ]]; then
        mkdir "$out"
        # Link against the SDK install tree before OpenWrt strips section headers.
        # The probes travel alongside the unsigned build and never enter a feed.
        sdk=$work/$compile_only
        stage=("$sdk"/staging_dir/target-*)
        prefix=("$sdk"/build_dir/target-*/prplMesh-*/ipkg-install/usr/libexec/prplmesh)
        cxx=("$sdk"/staging_dir/toolchain-*/bin/*-openwrt-linux-musl-g++)
        cc=("$sdk"/staging_dir/toolchain-*/bin/*-openwrt-linux-musl-gcc)
        flags=(-Os -I"${prefix[0]}/include" -L"${prefix[0]}/lib"
               "-Wl,-rpath-link,${prefix[0]}/lib:${stage[0]}/usr/lib")
        STAGING_DIR="${stage[0]}" "${cxx[0]}" -std=c++17 "${flags[@]}" \
            "$here/channel-probe.cpp" -lbcl -o "$out/channel-probe-$compile_only"
        STAGING_DIR="${stage[0]}" "${cc[0]}" -std=gnu11 "${flags[@]}" \
            "$here/bml-probe.c" -lbml -o "$out/bml-probe-$compile_only"
        # Exercise the actual installed transport, including its target OpenSSL provider.
        STAGING_DIR="${stage[0]}" "${cxx[0]}" -std=c++17 "${flags[@]}" \
            "$here/../../framework/transport/ieee1905_transport/dpp/test_link.cpp" \
            -lieee1905_transport_lib -o "$out/dpp-probe-$compile_only"
        cp -r "$source_feed/." "$out/"
        exit 0
    fi
fi

unpack https://sources.openwrt.org/openwrt-keyring-2025.12.10~f0670054.tar.zst \
    a8e0c09678109c576a54ed5101ac83131015533da899c10d9e276c200cf97b1b keyring
mkdir "$work/public"
if [[ -z $key ]]; then
    echo 'Using an ephemeral signing key for this test build.' >&2
    key=$work/test.pem
    openssl ecparam -name prime256v1 -genkey -noout -out "$key"
fi
openssl pkey -in "$key" -pubout -out "$work/public/prplmesh.pem"
mkdir "$work/keys"
cp "$work/public/prplmesh.pem" "$work/keyring/apk/openwrt-25.12.pem" "$work/keys/"
sign_and_test mipsel_24kc ramips/mt7621
sign_and_test aarch64_generic rockchip/armv8
cp "$work/public/prplmesh.pem" "$work/feed/"
(cd "$work/feed" && sha256sum prplmesh.pem "$release"/*/* >SHA256SUMS)
mkdir "$out"
cp -r "$work/feed/." "$out/"
