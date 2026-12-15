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

## Observe one possible 5 to 6 GHz move

This experimental policy is **off by default**. It is for two separate mesh
agents with a working controller. The controller may run on either node.
Use the same release on all roles. Start with a test SSID and one non-MLO
client that supports 6 GHz, active 802.11k measurements and 802.11v.

* Verify the published BSSIDs, SSID, passphrase and fronthaul settings on
  both radios. Give the controller explicit matching BSS profiles. Use AES
  and SAE on 6 GHz. A mixed WPA2/SAE source is acceptable if the client
  negotiated SAE. A WPA2-only session cannot receive a suggestion.
* Keep radio statistics, client measurements and the controller's
  `assoc_sta_traffic_stats_inclusion_policy` enabled. The source needs full
  hostapd or wpad with RRM, BSS transition support, management frame
  notifications and the `STA` control interface. The live station entry must
  expose authorization, `AKMSuiteSelector` and `ext_capab`.
* Both modes reserve one client for this policy and suppress competing
  legacy steering and vendor beacon requests. Other stations retain their
  usual policy. Observation sends measurement requests and can cause short
  off-channel scans.

On **both agents and the controller**, replace the example addresses below
with the same client, source BSSID and target BSSID. Restarting prplMesh
interrupts mesh management. Schedule this step on an isolated network.

```sh
uci set prplmesh.config.six_ghz_sta='02:00:00:00:00:01'
uci set prplmesh.config.six_ghz_source='02:00:00:00:00:02'
uci set prplmesh.config.six_ghz_target='02:00:00:00:00:03'
uci set prplmesh.config.six_ghz_mode='observe'
uci commit prplmesh
/etc/init.d/prplmesh restart
logread -f | grep 'voluntary 6 GHz'
```

Check the decision log on the controller. Every ten seconds it requests
both AP loads and a 6 GHz beacon measurement. A candidate needs three
consecutive favorable rounds. These initial thresholds need field validation.

| Evidence | Requirement |
| --- | --- |
| Beacon | New report for this association and target within the round, at most 15 seconds old, RCPI at least 90 (−65 dBm) |
| Airtime | 5 GHz utilization at least 128/255 and at least 51/255 higher than 6 GHz |
| Missing statistics | A zero load on either radio invalidates the round, including an idle radio reporting zero |

Only after checking `candidate=1` on a test network, change the mode to
`suggest` on the source agent and controller. Use the same commit and restart
commands. The target agent can remain in `observe` for radio statistics.
A suggestion uses a Steering Opportunity. The source checks the actual
station on the current VAP immediately before transmitting. Unsupported
agents can ignore it. Missing traffic policy keeps the controller in
observation mode.

The request has no disassociation timer, imminent flag or temporary block.
The client decides whether to roam. Check for `associated and traffic resumed`
on the controller. An accept alone does not count. The client must join
the chosen BSSID and its packet counters must advance within 30 seconds.
Refusal, an unconfirmed outcome or a return to the source starts a five-minute
cooldown. Policy state is in memory. Restarting the process clears that state.

Set `six_ghz_mode` to `off`, commit and restart on every participating node
to end the trial. Before a wider rollout, capture a request and response,
confirm BTM flags, and compare packet loss and audio gaps at equal offered
load. For primary channel 5 at 80 MHz, expect measurement class 131/channel 5
and candidate class 133/center 7. A 2.4 GHz class 81/channel 5 must never qualify.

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
Source builds require OpenSSL 3 and use its Crypto component.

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
* The agent checks each 802.11k beacon report before reading it. A truncated
  frame contributes no measurements. An empty result can share a frame with
  valid measurements.
* The agent keeps one collection and one follow-up per station. Retries
  receive an ACK without restarting the measurement. An association change
  invalidates the collection. The local ID isolates delayed IPC responses.
  With an unavailable radio dialog token, a late over-the-air response for
  the same channel and BSSID in a later window can still be ambiguous.
