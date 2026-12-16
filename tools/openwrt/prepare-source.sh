#!/bin/bash
# Prepare a pinned fork snapshot and the stock OpenWrt platform adaptations.
set -euo pipefail
here=$(dirname "$(realpath "$0")")
source_commit=$(<"$here/source.commit")
[[ $source_commit =~ ^[0-9a-f]{40}$ ]]
package=$1
archive=$2

git -C "$here/../.." archive --format=tar --prefix=prplMesh-6.2.0/ "$source_commit" |
    gzip -n >"$archive"
hash=$(sha256sum "$archive" | cut -d' ' -f1)
sed -i -e "s/^PKG_HASH:=.*/PKG_HASH:=$hash/" \
       -e "s|^PKG_SOURCE_URL:=.*|PKG_SOURCE_URL:=file://$(dirname "$archive")|" \
       -e "s/^PKG_SOURCE:=.*/PKG_SOURCE:=$(basename "$archive")/" "$package/Makefile"

# Keep only prplMesh's install tree for the cross-compiled QEMU consumer.
sed -i '/^include .*\/rules.mk$/a override CONFIG_AUTOREMOVE:=' "$package/Makefile"
cp "$here/prplmesh.config" "$package/files/prplmesh.config"
patch --batch --fuzz=0 -p1 -d "$package" <"$here/steering-uci.patch"

# The fork includes the NBAPI and header fixes, reads live AP capabilities
# and no longer builds the UCI credential/profile importer. Keep the helper
# used to resolve hostapd interfaces by filtering the patch by file.
cd "$package/patches"
# Enrollment already binds every radio before topology is processed.
mv 140-register-foreign-radios-from-topology.patch ../140-register-foreign-radios-from-topology.disabled
for patch in 100-stock-platform.patch 110-stock-wifi-hardening.patch; do
    awk '
        /^--- / {
            drop = ($2 == "a/framework/platform/bpl/cfg/uci/bpl_cfg_wifi.cpp" ||
                    $2 == "a/agent/src/beerocks/slave/CMakeLists.txt" ||
                    $2 == "a/common/beerocks/bcl/include/bcl/beerocks_ucc_server_factory.h" ||
                    $2 == "a/framework/platform/bpl/cfg/linux/bpl_cfg_ifaces.cpp.in" ||
                    $2 == "a/framework/tlvf/src/include/tlvf/AssociationRequestFrame/assoc_frame_bitfields.h")
        }
        !drop
    ' "$patch" >"$patch.tmp"
    mv "$patch.tmp" "$patch"
done
# Only the first hunk for the AP backend (the sstream include) is upstream.
sed -i '/^@@ -22,6 +22,7 @@$/,/^@@ -1291,/{ /^@@ -1291,/!d; }' 150-nl80211-connected-clients-import.patch
