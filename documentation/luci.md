# Manage prplMesh from LuCI

Install **luci-app-prplmesh** on each OpenWrt device that you want to inspect.
Use the [prplMesh packages](openwrt-apk.md) for the desired roles first. The
app leaves role selection and service activation to the operator. It appears
under **Network → prplMesh** when `/etc/config/prplmesh` exists.

## Install the interface

Configure the [signed repository](openwrt-apk.md#install-from-github) on
OpenWrt 25.12.6 and retain the standard OpenWrt feeds. With a prplMesh
role already installed, run the following commands on that node.

```sh
apk update
apk add luci-app-prplmesh
apk add luci-i18n-prplmesh-fr  # Optional French translation
```

Open LuCI again to load the new menu. The same packages work on both
architectures. The screenshots below show simulated radio data in an
OpenWrt VM using the French translation.

[Overview](images/luci/overview.png) · [Clients](images/luci/clients.png) ·
[Band steering](images/luci/steering.png) · [Settings](images/luci/settings.png)

## Check a node

1. Open **Overview** to check the configured role, startup settings, processes
   and hostapd sockets. A disabled installation can show stopped processes
   while the access point continues to serve Wi-Fi.
2. Open **Clients** on each access point for local stations, signal and link
   rates. The columns for 802.11k and 802.11v indicate active beacon reports
   and BSS transition management. A missing capability field is unknown.
   These two features alone cannot establish 6 GHz support.
3. On the running controller, select **Query controller** for the BML map.
   This requires the CLI from the full package or the matching `prplmesh-cli`.
   The query runs on demand with a two-second timeout. The local radio and
   client tables refresh every ten seconds.

## Change settings

**Settings** edits the local UCI configuration. Check the wired backhaul,
management role and radio mappings against the existing network configuration.
The OpenWrt packages use a single bridge name such as `br-lan` on both roles.
Changing a primary interface updates matching entries in the
mandatory, monitoring and steering lists. The saved BSS profile summary
omits keys. Changes made under **Network → Wireless** do not synchronize
the saved prplMesh passwords.

**Save** stages changes in LuCI. **Save & Apply** may restart running
processes and reconfigure live Wi-Fi. Starting prplMesh can replace existing
BSS profiles. Review the profiles and keep a wired recovery path before
starting it separately. The app does not set `enabled` or change autostart.

For a 5 to 6 GHz trial, follow the [radio and security prerequisites](openwrt-apk.md#observe-one-possible-5-to-6-ghz-move).
In **Band steering**, select **Observe** and set the same client MAC and
source and target BSSIDs on both agents and the controller. Each page saves
only to its own node. **Suggest** requires explicit opt-in on the source
and controller. The client can decline. Select **Off** to stop the trial
while retaining the addresses. The controller view shows up to 25 matching
events from the latest 250 local log entries, refreshed every 15 seconds.
An empty history can mean the messages have rotated out.

## Permissions

Give observers read access to the `luci-app-prplmesh` ACL alongside the
standard LuCI session and base permissions. They can see local clients,
status, topology and filtered decisions. The app grants no direct command
execution or general log access. Reserve write access for trusted
administrators. It includes UCI read and write access to the entire
`prplmesh` configuration, including Wi-Fi credentials. Other ACLs granted
to the same account can independently provide broader permissions.

## Build and check

On an x86-64 Linux host with the [SDK prerequisites](openwrt-apk.md#build-and-verify-a-test-feed),
Node.js 18 or newer, Perl and gettext, run the following commands from
the repository root. Choose a new output directory.

```sh
export TMPDIR="$HOME/.cache/prplmesh"
mkdir -p "$TMPDIR"
./tools/openwrt/build-luci.sh "$TMPDIR/luci"
```

The script verifies the pinned SDK and feeds, runs the view and translation
checks and builds both unsigned noarch APKs. The app depends on LuCI base,
rpcd iwinfo support and `coreutils-timeout`. The [release workflow](openwrt-apk.md#publish-a-feed-update)
signs and indexes the packages. On a test node, verify
`ubus call luci.prplmesh status` and the four tabs. Check both an
administrator and a read-only account before granting access on a live network.
