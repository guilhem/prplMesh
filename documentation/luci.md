# Manage prplMesh from LuCI

Install **luci-app-prplmesh** on each OpenWrt device that you want to inspect.
Use [prplMesh 6.2.0-r9](openwrt-apk.md) on every node with LuCI
**1.0.0-r3**. The app appears under **Network → prplMesh** when
`/etc/config/prplmesh` exists. Use **Network → Wireless** for Wi-Fi
configuration and **Network → prplMesh** for measurements and voluntary
band steering. Upgrading LuCI alone leaves older agents able to change Wi-Fi.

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
architectures. The [Overview](images/luci/overview.png) and
[Clients](images/luci/clients.png) screenshots show simulated data in an
OpenWrt VM using the French translation.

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

Under **Settings**, choose the role and wired backhaul bridge (for
example, `br-lan`). Each **Radio bindings** row points to an existing AP
on this device. Choose its primary interface, such as `phy0-ap0`, from
the live list or type its Linux interface name if it is offline. Changing
a binding updates matching entries in the local prplMesh mandatory,
monitoring and steering lists. It does not rename the AP.

For each radio, leave **Steering interfaces** empty to use only the
primary AP. To include a secondary AP on that radio, list every eligible
local interface, for example `phy0-ap0` and `phy0-ap1` on separate rows.
Keep guest networks out of the list. When upgrading, remove any remote
interface names from this field. Select those interfaces on their own agent.

**Save** stages local changes in LuCI. Review any other pending changes
before **Save & Apply**, which can also apply edits from other LuCI pages.
Applying prplMesh changes can restart its processes. The app leaves
service activation and autostart unchanged.

### Upgrading from r8

After upgrading the native packages on every node, check that **Network →
Wireless** has the intended networks and credentials. APK can preserve the
previous `/etc/config/prplmesh` file. In that file only, remove any old
`config bss_profile` sections and the `key_passphrase`, `ssid`, `mode_enabled`,
`mem_only_psk` and `use_explicit_bss_profiles` options in the `config`
section. Keep the `wifi-device` bindings and steering preferences. The new
app does not automatically erase old credentials.

[Pair the wired nodes using DPP](openwrt-apk.md#pair-the-wired-nodes-with-dpp)
before starting the service. Pairing uses each device’s local command line.
LuCI does not read or store the private key.

## Band steering

Configure each access point independently in **Network → Wireless**.
Use the same network, SSID and passphrase with SAE and CCMP on every
participating AP. prplMesh checks advertised security but cannot verify
that passphrases match. Check the [network requirements](openwrt-apk.md#band-steering)
before enabling steering. Each page saves changes to the local node only.
Steering starts disabled and clients can decline a move.

1. On the controller, open **Settings**. Enable **Include client link
   metrics** and **Include client traffic statistics**. Save and apply.
2. On each access point that can suggest a move, open **Band steering**
   and select **Enable band steering**. Include all agents to allow
   moves in both directions. Save and apply on each node.
3. On the controller, open **Band steering → Steering**. Set **Minimum
   gain** and the three band preferences. Select **Enable band steering**
   and apply. A combined controller and agent uses one switch.

### Choose a policy

Preferences range from 0 to 100. By default, 2.4 GHz gets 20, 5 GHz gets 60
and 6 GHz gets 100. With identical other inputs and the default weights,
a move from 5 to 6 GHz gains six points. The default **Minimum gain** of
five allows this move after three qualifying rounds. Raise it to seven to
keep that client on 5 GHz. Each client has a five-minute cooldown after an
offer.

Use **Score weights** on the controller to adjust the relative importance
of each [criterion](openwrt-apk.md#tune-the-controller). Use whole numbers
from 0 to 100 and keep at least one weight positive. A zero weight removes
that criterion from the score. Safety checks and measurement requirements
still apply. A zero band preference keeps the band eligible.

### Check the outcome

In **Recent controller decisions**, compare the current score with the
target score and expand the target score to see each component. The gain
is the target score minus the current one. **Incomplete measurements**
means the controller lacked enough information to compare the two links.
A client must join the target and exchange traffic for **Traffic resumed**
to appear.

The controller displays up to 25 matching events from the latest 250 local
log entries and refreshes the list every 15 seconds. An empty history can
mean the messages have rotated out. Clear **Enable band steering** on the
controller and apply to stop this policy.

## Permissions

Give observers read access to the `luci-app-prplmesh` ACL alongside the
standard LuCI session and base permissions. They can see local clients,
status, topology and filtered decisions. The app grants no direct command
execution or general log access. Reserve write access for trusted
administrators. It includes UCI read and write access to the entire
`prplmesh` configuration, including any old credentials retained during
an upgrade. This ACL grants no access to the `wireless` UCI configuration.
Other ACLs granted to the same account can provide broader permissions.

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
