# Install a smaller prplMesh agent on OpenWrt

For an access point managed by a separate controller, install only `prplmesh-agent`.
The [signed APK repository](https://github.com/guilhem/prplMesh/tree/apk)
provides builds of the prplMesh fork for stock OpenWrt 25.12.6 on both targets below.

| Device | Target | Package architecture |
| --- | --- | --- |
| Zyxel WSM20 | `ramips/mt7621` | `mipsel_24kc` |
| NanoPi R5C | `rockchip/armv8` | `aarch64_generic` |

## Install from GitHub

Run as root on a fresh installation with the stock OpenWrt repositories enabled.
Adding a key to `/etc/apk/keys` grants it system-wide trust. Confirm the SHA-256
fingerprint below through an independent trusted channel before running this
block. A checksum downloaded alongside the key cannot establish trust.

```sh
(
    set -e
    . /etc/openwrt_release
    case "$DISTRIB_RELEASE/$DISTRIB_ARCH" in
        25.12.6/mipsel_24kc|25.12.6/aarch64_generic) ;;
        *) echo "Unsupported OpenWrt release or architecture" >&2; exit 1 ;;
    esac
    base=https://raw.githubusercontent.com/guilhem/prplMesh/apk
    pin=8d354637e8d96685d190fb80130c22f4f0c7241856b504e4e5d93f73ba5d6565
    key=$(mktemp)
    trap 'rm -f "$key"' EXIT
    wget -O "$key" "$base/prplmesh.pem"
    echo "$pin  $key" | sha256sum -c -
    mkdir -p /etc/apk/keys /etc/apk/repositories.d
    cp "$key" /etc/apk/keys/prplmesh.pem
    echo "$base/$DISTRIB_RELEASE/$DISTRIB_ARCH/packages.adb" >/etc/apk/repositories.d/prplmesh.list
    apk update
    apk add --simulate prplmesh-agent
)
```

Check the proposed packages and available space. If the preview succeeds, install
the agent and confirm the last command prints `0` for a disabled service.

```sh
apk add prplmesh-agent
uci get prplmesh.config.enabled
```

For updates, run `apk update` and `apk upgrade --simulate prplmesh-agent`.
Include any installed `prplmesh-controller` and `prplmesh-cli` packages in the
same command. Repeat without `--simulate` after reviewing the changes. Existing
UCI settings may survive upgrades. Check the role before starting the service.

For the optional [LuCI interface](luci.md), run `apk add luci-app-prplmesh`.
Install `luci-i18n-prplmesh-fr` for French. Both packages work with either
the split or the complete installation and leave service activation unchanged.

## Band steering

With **6.2.0-r9**, OpenWrt owns every Wi-Fi setting. Configure SSIDs,
security, channels, transmit power, bridges and VLANs in **Network →
Wireless** and the OpenWrt network settings on each access point. prplMesh
observes live APs and can suggest a different band on the local or a remote
agent. Steering starts disabled. Clients can decline every suggestion.

### Pair the wired nodes with DPP

Use one controller with a local agent and wired remote agents on the same
LAN. Set the roles and local AP bindings before starting the service. This
procedure targets the two-node installation. A standalone controller without
an agent does not register its bridge with the transport.

Use [Pairing in LuCI](luci.md#pair-two-devices) or the commands below.
Install r15 on both nodes before changing the pairing. Upgrade all native
components on a node together because the local broker metadata changed.
Existing address and key pairs continue to work in fixed mode.

On each device, as root, print its **public DPP URI**.

```sh
/usr/libexec/prplmesh/bin/ieee1905_transport --dpp-uri
```

The first invocation creates a private P-256 identity on that device in
`/etc/prplmesh/dpp/key` with mode 0600. Repeating the command prints the same
URI. Keep the key on its device. Exchange and verify the printed URIs over a
trusted administrative channel.

On **each** device, run the following for an initial pairing. Enter the
**other device's** complete public URI when prompted. On the
controller, repeat for each remote agent. Skip the co-located agent.

```sh
role=agent  # Set role=controller on the combined controller and agent.
printf 'Peer public DPP URI > '
read -r uri
tool=/usr/libexec/prplmesh/bin/prplmesh-dpp
"$tool" --dpp-peer "$role" add "$uri" - fixed
```

Each registration pins a unique public key. An agent accepts one controller.
The `fixed` policy saves the first authenticated bridge address. To allow the
same key to authenticate with a new address, use `dynamic` when adding the
peer or change an existing registration with the following command.

```sh
"$tool" --dpp-peer "$role" policy "$uri" - dynamic
```

Changing the policy back to `fixed` records the next authenticated address.
For a key change, use `replace "$new_uri" "$uri" fixed` in place of
`add "$uri" - fixed`. To remove a key, use `remove "$uri" - fixed`.
The helper validates and atomically updates `/etc/prplmesh/dpp/peers`.
Keep this directory private when backing up OpenWrt and verify it after
a firmware upgrade.

When both nodes are configured and paired, run these commands on each.

```sh
uci set prplmesh.config.enabled='1'
uci commit prplmesh
/etc/init.d/prplmesh restart
```

Restart prplMesh after any further manual changes to the peer list.
Verify the link in **Network → prplMesh → Pairing** on both ends.

The transport rejects missing, malformed or writable-by-others peer files.
If pairing fails, local Wi-Fi keeps operating. Check the bridge addresses,
file permissions, peer URIs and `logread`. After startup, look for the
remote agent's radios and associated stations on the controller. A running
transport alone does not establish that the devices have paired.

The wired exchange uses the DPP paths in [EasyMesh 6.1, sections 5.3.5
through 5.3.8](https://www.wi-fi.org/system/files/Wi-Fi%20EasyMesh%20Specification%20v6.1.pdf).
Each pair uses mutual QR bootstrap keys, ephemeral connectors and a 1905
four-way handshake. BSS responses carry a null SSID and the radio identifier
only. The agent checks the exact JSON emitted by this fork, rejecting an
added BSSID, credentials, VLAN settings or other configuration. It advertises
only eligible local APs. A returning agent triggers rotation of the group
key. The controller then asks the other remote agents to pair again at once.
An agent that misses this request retries after three minutes without contact.

This DPP-only implementation deliberately retries DPP on timeout instead of
the WSC fallback in section 5.3.5. It supports neither wireless onboarding
nor independent in-session group rekey. Use matching builds on all nodes.
Interoperability with third-party controllers and EasyMesh certification
have not been established.

### Prepare the network

* Use one controller and connect the agents over a trusted wired LAN.
  Stop prplMesh on all nodes before updating. Upgrade all participants to
  this fork's r9, then [pair the wired nodes with DPP](#pair-the-wired-nodes-with-dpp).
  See [Upgrading from r8](luci.md#upgrading-from-r8)
  to remove obsolete settings preserved by APK.
* Use the same network, SSID and passphrase with SAE and CCMP on each
  participating AP. prplMesh checks live AP capabilities and cannot check
  passphrase equality. Mixed WPA2/SAE on 2.4 or 5 GHz works for clients
  that negotiated SAE. Use SAE only on 6 GHz.
* Use a non-MLO client with active 802.11k measurements and 802.11v.
  The source needs full hostapd or wpad with RRM, BSS transition support,
  management frame notifications and the `STA` control interface. The live
  station entry must expose authorization, `AKMSuiteSelector` and `ext_capab`.
* Enable radio statistics and client measurements. Enable both
  `assoc_sta_link_metrics_inclusion_policy` and
  `assoc_sta_traffic_stats_inclusion_policy` on the controller. Without
  these the controller cannot compare signals and confirm transitions.
* In **/etc/config/prplmesh**, bind each radio to its local primary AP.
  Match `mandatory_interfaces` to those APs. A single-radio node using
  `phy0-ap0` needs only the `radio0` binding and that single mandatory
  interface. A radio's optional `hostap_iface_steer_vaps` lists eligible
  local APs on that radio. Omitting it selects only the primary AP.
* On each access point, use `iw dev` to find the interface and frequency.
  Run `iw dev phy1-ap0 survey dump` twice a few seconds apart, substituting
  the actual interface. Check for `[in use]` and advancing channel time
  on the active frequency. Check that busy time advances under traffic.

Use [Band steering in LuCI](luci.md#band-steering)
or run these commands on each potential source agent, then on the controller.
Enable all agents for moves in both directions.

```sh
uci set prplmesh.config.steering_enabled='1'
uci commit prplmesh
/etc/init.d/prplmesh restart
```

### Tune the controller

Each component ranges from 0 to 100. The controller rounds the weighted
average to the nearest integer. Weights are relative. Set a weight to zero
to ignore a component in the score. The measurement requirements still apply.

| UCI option in `prplmesh.config` | Default | Component |
| --- | ---: | --- |
| `steering_weight_capacity` | 30 | Radio channel width, 25 for 20 MHz, 50 for 40, 75 for 80, 100 for 160 or wider |
| `steering_weight_airtime` | 25 | Available airtime, calculated from channel utilization |
| `steering_weight_signal` | 15 | RCPI scaled linearly from −85 to −45 dBm and clamped |
| `steering_weight_band` | 15 | Preference for the radio's band |
| `steering_weight_backhaul` | 10 | Gateway or Ethernet 100, wireless 25, unknown 50 |
| `steering_weight_history` | 5 | 100 by default, 0 for the client's most recently declined, unconfirmed or reversed destination for 30 minutes |

Channel width and backhaul type are proxies. Actual client throughput and
backhaul capacity may differ. The source signal is measured on the uplink
by the access point. The destination signal is measured on the downlink by
the client. Different transmit powers can bias this comparison.

The defaults for `steering_preference_2g`, `steering_preference_5g` and
`steering_preference_6g` are 20, 60 and 100. With identical other inputs,
6 GHz gains six points over 5 GHz even on a lightly loaded network.
The default `steering_min_gain` is five points. Raising it to seven keeps
the current band in that example.

```sh
uci set prplmesh.config.steering_min_gain='7'
uci commit prplmesh
/etc/init.d/prplmesh restart
```

Use whole numbers from 0 to 100, a positive minimum gain and at least one
positive weight. Invalid settings prevent automatic steering. To stop the
policy, set `steering_enabled` to `0`, commit and restart. Measurements can continue
with steering disabled.

### Inspect a decision

Use `logread -f | grep 'task band steering'` on the controller or open the
decision history in LuCI. The controller rotates through clients, probing
one destination every ten seconds. Directed scans can briefly take clients
off channel. It compares each target with the current connection and
selects the largest qualifying gain. Ties use BSSID order. The winner must
clear the margin for three consecutive rounds. Probing another destination
resets the streak.

Each round needs a new directed beacon within 15 seconds, a target signal
of at least −75 dBm, source link metrics and positive utilization for both
radios. A zero value can mean unavailable data, so even an idle radio
reporting zero prevents a move. The source checks the recent beacon and
live client before sending a voluntary 802.11v request without a disconnect
timer or block.

A move succeeds when the client joins the selected BSSID and packet counters
advance there within 30 seconds. Look for `associated and traffic resumed`.
Each offer starts a five-minute cooldown for that client. A return to the
source during the tracking period restarts the cooldown. Restarting the
controller clears its in-memory history.

## Build and verify a test feed

Run the [build script](../tools/openwrt/build-apk.sh) from a full Git checkout
on x86-64 Linux. Run as an ordinary user with the OpenWrt
SDK build prerequisites, Bash, Git, curl, GNU tar, gzip, patch, zstd, OpenSSL and PyYAML for
`/usr/bin/python3`. Both build modes download SDK tools and OpenWrt dependencies.
Use a disk-backed temporary directory without spaces and a new output directory.
From the repository root, run

```sh
export TMPDIR="$HOME/.cache/prplmesh"
mkdir -p "$TMPDIR"
./tools/openwrt/build-apk.sh "$TMPDIR/test-feed"
(cd "$TMPDIR/test-feed" && sha256sum -c SHA256SUMS)
```

This command builds the native packages only. Expect 11 successful checks covering the public key, two signed `packages.adb`
indexes and four APKs under each `25.12.6/<architecture>/` directory. The script
verifies signatures and tests installations in empty roots with scripts disabled.
Set `JOBS` to change the default of three parallel build jobs.

The default test key is temporary. For repeatable signing, set `APK_SIGNING_KEY`
to the path of a private P-256 PEM key you own with mode `0600`. Keep it outside
the repository and feed.

To split existing signed packages for both targets, use the exact revision in
the build script. Pass the feed root and its independently trusted public key.
For example, to reuse the test feed you just built locally, run

```sh
./tools/openwrt/build-apk.sh "$TMPDIR/repacked" \
    "$TMPDIR/test-feed" "$TMPDIR/test-feed/prplmesh.pem"
```

This mode downloads the same MIPS SDK archive but extracts only the host tools
and libraries used for repacking. It verifies and re-signs the full packages,
preserving their compiled code. Use a source build to change optimization flags
or radio detection.

## Publish a feed update

Choose the version to update before opening a PR against `gitlab-master`.

* **LuCI** — Increment `PKG_RELEASE` or change `PKG_VERSION` in the
  [app Makefile](../applications/luci-app-prplmesh/Makefile). The translation
  follows the app version. A UI-only release reuses the signed native files
  and their original source references.
* **Native packages** — Write the full Git SHA of the reviewed source commit
  to [source.commit](../tools/openwrt/source.commit) and increment `revision`
  in [build-apk.sh](../tools/openwrt/build-apk.sh). Check the licenses and
  patch series. Keep the commit reachable and pin the previous signed `apk`
  commit in the workflow's upgrade baseline checkout.

The [workflow](../.github/workflows/openwrt-apk.yml) builds LuCI once and
uses a temporary key to check both indexes. It simulates installation of
the UI and translation with the full package and with the agent alone.
Native changes also trigger parallel architecture builds and the QEMU
upgrade tests for full, agent-only and split installations. The emulator
checks local UCI changes, library loading, version output, the BML C
interface and channel lookups. Search its log for `binaries in bytes`
to compare binary sizes. Package scripts stay disabled.

Merging changes to the app, packaging tools, related tests or workflow
starts a release run. For a retry, choose **Run workflow** on
[GitHub Actions](https://github.com/guilhem/prplMesh/actions/workflows/openwrt-apk.yml)
and select `gitlab-master`.

The signing job reads the repository secret `APK_SIGNING_KEY_PEM` as a PEM
private key and passes a temporary file path to the build script. The public
key must match the fingerprint above. A separate job publishes both indexes,
six APKs per architecture and the checksums together on the `apk` branch.
The two LuCI files are identical across architectures. Older APKs
remain available to clients with cached indexes. Running the same revision
again leaves the published files intact.

After publication, check the [feed commit](https://github.com/guilhem/prplMesh/commits/apk/)
and run `apk update` and `apk policy prplmesh-agent luci-app-prplmesh luci-i18n-prplmesh-fr` on a test system for
each architecture. Verify the expected revision before upgrading devices.

## Choose the packages

| Package | Contents and dependencies |
| --- | --- |
| `prplmesh-agent` | Agent, shared libraries, transport, fronthaul, vendor message helper, init script and UCI configuration |
| `prplmesh-controller` | Controller and its configuration, requires the matching agent |
| `prplmesh-cli` | CLI and `libbml`, requires the matching agent |
| `prplmesh` | All native components in one package, conflicts with the split layout |
| `luci-app-prplmesh` | Optional LuCI views, rpcd methods and permissions |
| `luci-i18n-prplmesh-fr` | Optional French translation, requires the LuCI app |

The [splitter](../tools/openwrt/split-apk.py) sets fresh agent installs to
`enabled=0`, `management_mode=Multi-AP-Agent`, `master=0` and `gateway=0`.
Adding the controller preserves these settings. Before enabling the service,
check interface names, radio provisioning and the intended UCI role. A combined
node uses `Multi-AP-Controller-and-Agent` and `master=1`. Set `gateway` according
to the network topology.

## What saves space

Starting with r7, an agent-only installation omits the local controller and
CLI message implementations. Their consumers link the required code privately.
The SDK uses `gc-sections` to discard unused code. Shared TLVF code handles
message finalization and buffer bounds errors. The test payload, sample vendor
extension and dummy vendor handlers stay out of the OpenWrt binaries.

Upgrade all installed roles together. The internal C++ ABI has changed.
The stock OpenWrt build of `libbml` exports the `bml_*` C interface.
Rebuild external C++ consumers and use the public API for management.
Source builds require OpenSSL 3.5.5 or later with AES-128-SIV in libcrypto.
At startup the transport verifies that the active provider can encrypt and
authenticate an ACK with no payload. If this check fails, network CMDUs
stay disabled. OpenSSL 3.0.13 drops these ACKs even when AES-SIV is present.

The APK build enables `PRPLMESH_COMPACT_LOGS`. It keeps INFO, WARNING, ERROR
and FATAL logging, including the 6 GHz decision log, and shortens the function
name in diagnostics. DEBUG, TRACE and VERBOSE output cannot be enabled at
runtime in these packages. For a diagnostic build, set
`-DPRPLMESH_COMPACT_LOGS=OFF` in the [build script](../tools/openwrt/build-apk.sh)
and rebuild the test feed.

### Earlier measurements

Installed sizes from APK metadata are in MiB before filesystem compression and
exclude external dependencies. The r2 and r3 measurements use the same split.

| Architecture | Full r2, `-O2` | Agent r2, `-O2` | Full r3, `-Os` | Agent r3, `-Os` |
| --- | ---: | ---: | ---: | ---: |
| `mipsel_24kc` | 14.38 | 10.72 | 11.14 | 8.19 |
| `aarch64_generic` | 17.40 | 13.27 | 12.90 | 9.77 |

On a WSM20, staging the r2 and r3 agent files on UBIFS used 4.18 and 3.05 MiB
respectively, a 27.1% reduction. Including the nine dependencies missing on that
device, the two sets used 7.32 and 6.26 MiB. These measurements track the drop
in free space after syncing staged files. Allow extra space for package database
updates and temporary files during upgrades.

## Build and radio behavior

Starting with r6, the package version retains the OpenWrt recipe’s 6.2.0
number for upgrades. The actual source is the **complete fork commit** linked
in the published `NOTICES.txt`. The [source helper](../tools/openwrt/prepare-source.sh)
archives that commit, sets the SDK checksum and removes the platform patch
hunks already present in the fork. This includes the controller’s validated
6 GHz beacon observations, per-station failure counters and deterministic TLVF
file ordering. Local edits outside the pinned commit do not enter the archive.

* The OpenWrt recipe passes `-DPRPLMESH_RELEASE_OPTIMIZATION:STRING=` so the
  SDK's `-Os` takes effect for C and C++. Other Release builds retain the
  project's default `-O2`.
* The stock APK build sets `CMAKE_VISIBILITY_INLINES_HIDDEN=ON` to reduce
  dynamic symbol tables. This changes which weak C++ symbols the libraries
  export. Upgrade all installed roles together. Third-party binaries that
  rely on these internal symbols may need rebuilding.
* For initial nl80211 detection, an explicit hostapd `band` takes precedence.
  Without it, `hw_mode=a` selects 6 GHz for a recognized 6 GHz operating class
  such as `op_class=133`. Missing or invalid classes fall back to 5 GHz.
  Modes `b` and `g` remain on 2.4 GHz. The opt-in policy above evaluates 6 GHz
  from measured evidence separately from the legacy PHY estimates.
* Channel lookups avoid temporary sets. Scan reports keep a single snapshot
  of the neighbors and stop cleanly if the radio disappears.
* A client that roams to another agent does not tell its previous access point.
  Starting with r16, an agent that receives another node's association
  announcement probes the client and removes its old hostapd entry after three
  to four seconds without an answer. Otherwise clients left on the previous
  access point cannot reach it until hostapd's inactivity timeout, five minutes
  by default. Removal sends no frame over the air. Look for `Forgot client` in
  `logread`. Install r16 on every access point.
* Starting with r17, the controller repeats a remote agent's announcement to the
  other remote agents, which cannot authenticate each other. Roams between any
  two access points then remove the old entry. When an agent restarts, the
  controller also asks the other agents to pair again at once after it rotates
  the group key. Install r17 on the controller and every agent.
* The agent checks each 802.11k beacon report before reading it. A truncated
  frame contributes no measurements. An empty result can share a frame with
  valid measurements.
* The agent keeps one collection and one follow-up per station. Retries
  receive an ACK without restarting the measurement. An association change
  invalidates the collection. The local ID isolates delayed IPC responses.
  With an unavailable radio dialog token, a late over-the-air response for
  the same channel and BSSID in a later window can still be ambiguous.
