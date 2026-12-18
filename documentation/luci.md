# Manage prplMesh from LuCI

Install **luci-app-prplmesh** on each OpenWrt device that you want to inspect.
Use [prplMesh 6.2.0-r15](openwrt-apk.md) on every node with LuCI
**1.0.0-r7** for key-only pairing. The app appears under **Network → prplMesh** when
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
architectures. The screenshots below use simulated data in an OpenWrt VM
with the French translation.

## Choose a role

Set **Settings → Role** on each device. Apply the change before editing
the new role's settings. Installing a controller package alone leaves the
configured role unchanged.

| Device | Role | Available controls |
| --- | --- | --- |
| [NanoPi](images/luci/overview.png) | Controller and agent | Remote agents, mesh topology, scoring, recent decisions and local APs |
| [WSM20](images/luci/agent.png) | Agent | One controller, local APs, clients, measurements and participation in steering |

Use one controller on the wired LAN. The local agent registers the bridge
with the transport. If a standalone controller is configured, select
**Controller and agent** or **Agent** in **Settings**. Install
`prplmesh-controller` first if the combined role is missing.

## Pair two devices

1. Check the wired bridge and [radio bindings](#change-settings) on both
   devices. Apply pending role or bridge changes before copying any codes.
2. Open **Network → prplMesh → Pairing** on both devices as an administrator.
   Select **Create public code** if necessary. The transport keeps the
   private key on the device. Verify the public code over a trusted connection.
   Copy the entire code from `DPP:` through the final `;;`.
3. On the controller, select **Copy public code**.
   On the remote agent, choose
   **Add controller**, paste the code and confirm. Copy the agent's code
   back to **Add agent** on the controller. Skip the co-located agent.
4. Choose **Settings → Enable prplMesh** and **Save & Apply** on each
   device after registering both codes. In **System → Startup**, check
   the service and start it if necessary. Manage automatic startup there.
5. Select **Refresh** in **Pairing**. **Authenticated** means the running
   transport completed a handshake or received authenticated pairwise
   traffic from that device within the last three minutes. **Waiting**
   means only the registration is known. Check both codes, the bridge
   and service status on each device if this persists.

### Allow a device to change its MAC address

Each device sets its own policy for each peer. By default prplMesh saves the
first authenticated address and requires it on future connections. Existing
pairings keep their fixed addresses after an upgrade.

If the NanoPi may change its LAN address, open **Pairing** on the WSM20,
select **Edit** beside the controller, enable **Allow MAC address changes**
and select **Save**. To allow changes on the WSM20, edit its entry on the
NanoPi. The option is also available when adding a peer.

The transport accepts a new address only after the peer authenticates with
its registered DPP key. Refresh **Pairing** to see the authenticated address.
Clearing the checkbox locks the next authenticated address. Use **Replace
code** when the peer has a new key. To unpair, remove the device at both ends.
Saving a change updates the local list immediately and restarts prplMesh
if enabled. Other agents can briefly reconnect.
If LuCI reports a restart failure, restart prplMesh and verify the link
before relying on the new list. The [command-line procedure](openwrt-apk.md#pair-the-wired-nodes-with-dpp)
uses the same inventory.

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
Applying prplMesh changes can restart its processes. Service activation is opt-in.
The app leaves the boot policy unchanged.

### Upgrading from r8

After upgrading the native packages on every node, check that **Network →
Wireless** has the intended networks and credentials. APK can preserve the
previous `/etc/config/prplmesh` file. In that file only, remove any old
`config bss_profile` sections and the `key_passphrase`, `ssid`, `mode_enabled`,
`mem_only_psk` and `use_explicit_bss_profiles` options in the `config`
section. Keep the `wifi-device` bindings and steering preferences. The new
app does not automatically erase old credentials.

[Pair the wired nodes using DPP](openwrt-apk.md#pair-the-wired-nodes-with-dpp)
before starting the service, using [LuCI](#pair-two-devices) or the command line.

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
status, peer addresses, recent link activity, topology and filtered decisions. The app grants no direct command
execution or general log access. Reserve write access for trusted
administrators. They can create and exchange public codes, change trust
relationships and restart a running service by editing the peer list.
Write access includes UCI read and write access to the entire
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
`ubus call luci.prplmesh status` and the five tabs. Check both an
administrator and a read-only account before granting access on a live network.
