#!/bin/bash
# Keep LuCI releases independent of the installed controller and agent.
set -euo pipefail

current=$(realpath -e "$1")
notices=$current/NOTICES.txt
dir=$current/25.12.6/mipsel_24kc
app=applications/luci-app-prplmesh
revision=$(sed -n 's/^revision=//p' tools/openwrt/build-apk.sh)
[[ $revision =~ ^[1-9][0-9]*$ ]]

published_source() {
    local commit
    commit=$(sed -nE "s|^https://github.com/guilhem/prplMesh/tree/([0-9a-f]{40})/$1$|\1|p" "$notices")
    [[ $commit =~ ^[0-9a-f]{40}$ ]] || return 1
    git rev-parse --verify "$commit^{commit}"
}

version=$(sed -n 's/^PKG_VERSION:=//p' "$app/Makefile")-r$(sed -n 's/^PKG_RELEASE:=//p' "$app/Makefile")
if [[ -f $dir/luci-app-prplmesh-$version.apk ]]; then
    ui=$(published_source "$app")
    if ! git diff --quiet "$ui" HEAD -- "$app"; then
        echo 'Bump PKG_RELEASE or PKG_VERSION to publish changed LuCI files.' >&2
        exit 1
    fi
fi

if grep -Fqx "prplMesh 6.2.0-r$revision for OpenWrt 25.12.6" "$notices"; then
    echo native=false
    # Keep compilation and QEMU checks for changes to native build inputs or probes.
    native=$(published_source tools/openwrt)
    if git diff --quiet "$native" HEAD -- tools/openwrt \
        ':!tools/openwrt/*luci*' ':!tools/openwrt/release-plan.sh' ':!tools/openwrt/stage-feed.py'; then
        echo check_native=false
        exit 0
    fi
else
    echo native=true
fi
echo check_native=true
