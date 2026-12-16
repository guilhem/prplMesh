#!/bin/bash
# Called only by build-apk.sh --test-upgrade, with an ephemeral candidate key.
set -euo pipefail

work=$TMPDIR host_apk=$1 baseline=$2 input=$3 release=$4 arch=$5 version=$6
case "$arch" in
    mipsel_24kc) qemu=(qemu-mipsel -cpu 24Kc) ;;
    aarch64_generic) qemu=(qemu-aarch64 -cpu cortex-a53) ;;
    *) exit 1 ;;
esac

# Keep the release and test keys separate, even though they have the same name.
keys=$work/baseline-keys-$arch
mkdir "$keys"
cp "$work/keys/openwrt-25.12.pem" "$baseline/prplmesh.pem" "$keys/"
echo "8d354637e8d96685d190fb80130c22f4f0c7241856b504e4e5d93f73ba5d6565  $keys/prplmesh.pem" | sha256sum -c -
{
    echo "$baseline/$release/$arch/packages.adb"
    tail -n +2 "$work/repos"
} > "$work/baseline.repos"
echo "$work/feed/$release/$arch/packages.adb" > "$work/candidate.repos"
probe=$input/channel-probe-$arch
bml_probe=$input/bml-probe-$arch
dpp_probe=$input/dpp-probe-$arch
chmod +x "$probe" "$bml_probe" "$dpp_probe" # Artifact downloads reset executable bits.

# Use the installed package lists so external dependencies, symlinks and
# configuration files do not distort the size comparison.
binary_bytes() {
    local root=$1 path
    local files=()
    while IFS= read -r path; do
        case "$path" in
            /usr/lib/*.so*|/usr/libexec/prplmesh/bin/*)
                [[ -L $root$path ]] || files+=("$root$path") ;;
        esac
    done < <(cat "$root"/lib/apk/packages/prplmesh*.list)
    stat -c %s -- "${files[@]}" | awk '{ sum += $1 } END { print sum }'
}

for layout in full agent split; do
    case "$layout" in
        full) packages=(prplmesh) ;;
        agent) packages=(prplmesh-agent) ;;
        split) packages=(prplmesh-agent prplmesh-controller prplmesh-cli) ;;
    esac
    echo "Testing $arch $layout upgrade to $version"
    root=$work/upgrade-$arch-$layout
    mkdir "$root"
    "$host_apk" --root "$root" --arch "$arch" \
        --logfile=no --no-cache --keys-dir "$keys" --repositories-file "$work/baseline.repos" \
        add --usermode --no-scripts --initdb apk-openssl "${packages[@]}"

    config=$root/etc/config/prplmesh
    echo "# Local settings must survive an upgrade" >> "$config"
    cp "$config" "$work/config.before"
    run=("${qemu[@]}" -L "$root")
    apk=("${run[@]}" "$root/usr/bin/apk" --root "$root" --no-network --logfile=no --no-cache
         --keys-dir "$work/keys" --repositories-file "$work/candidate.repos")
    for package in "${packages[@]}"; do
        "${apk[@]}" info --installed "$package<$version"
    done
    "${run[@]}" "$probe" > "$work/channels.before"
    before=$(binary_bytes "$root")
    "${apk[@]}" upgrade --no-scripts "${packages[@]}"
    for package in "${packages[@]}"; do
        "${apk[@]}" info --installed "$package=$version"
    done
    cmp "$config" "$work/config.before"
    TMPDIR="$work" "${run[@]}" "$dpp_probe"
    after=$(binary_bytes "$root")
    printf '%s %s binaries in bytes: %d -> %d (%+d)\n' "$arch" "$layout" "$before" "$after" "$((after - before))"
    "${run[@]}" "$probe" > "$work/channels.after"
    diff -u "$work/channels.before" "$work/channels.after"
    diff -u <(printf '%s\n' '2432 81' '5220 128' '5975 131' '5975 133') "$work/channels.after"

    bin=$root/usr/libexec/prplmesh/bin
    test "$(readlink "$bin/prplmesh-dpp")" = ieee1905_transport
    binaries=(beerocks_agent beerocks_fronthaul beerocks_vendor_message ieee1905_transport)
    versions=(beerocks_agent beerocks_fronthaul)
    if [[ $layout == agent ]]; then
        test ! -e "$bin/beerocks_controller"
        test ! -e "$bin/beerocks_cli"
        test ! -e "$root/usr/lib/libbml.so.6"
    else
        "${run[@]}" "$bml_probe" | grep -Fx "${version%-*}"
        binaries+=(beerocks_controller beerocks_cli)
        versions+=(beerocks_controller)
    fi
    for name in "${binaries[@]}"; do
        test -x "$bin/$name"
        "${run[@]}" "$root"/lib/ld-musl-*.so.1 --list "$bin/$name" > /dev/null
    done
    for name in "${versions[@]}"; do
        "${run[@]}" "$bin/$name" --version | grep -F "$name ${version%-*} (" | \
            grep -F "[openwrt-${version##*-}]"
    done
done
