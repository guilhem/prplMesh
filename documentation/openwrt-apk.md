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

## Build and verify a test feed

Run the [build script](../tools/openwrt/build-apk.sh) from a full Git checkout
on x86-64 Linux. Run as an ordinary user with the OpenWrt
SDK build prerequisites, Bash, Git with `git diff -I`, curl, GNU tar, zstd, OpenSSL and PyYAML for
`/usr/bin/python3`. Both build modes download SDK tools and OpenWrt dependencies.
Use a disk-backed temporary directory without spaces and a new output directory.
From the repository root, run

```sh
export TMPDIR="$HOME/.cache/prplmesh"
mkdir -p "$TMPDIR"
./tools/openwrt/build-apk.sh "$TMPDIR/test-feed"
(cd "$TMPDIR/test-feed" && sha256sum -c SHA256SUMS)
```

Expect 11 successful checks covering the public key, two signed `packages.adb`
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

1. Write the full Git SHA of the reviewed source commit to
   [source.commit](../tools/openwrt/source.commit) and increment `revision` in
   [build-apk.sh](../tools/openwrt/build-apk.sh). Check the license notices and
   the OpenWrt patch series against that snapshot. Keep the commit reachable.
2. Open a pull request against `gitlab-master`. The [workflow](../.github/workflows/openwrt-apk.yml)
   builds both architectures in parallel and tests the combined feed with a
   temporary key. Check both builds and the isolated installations before merging.
3. Merging a change to `tools/openwrt/` or the workflow starts the release run.
   To retry manually, select **Run workflow** on
   [GitHub Actions](https://github.com/guilhem/prplMesh/actions/workflows/openwrt-apk.yml)
   and choose `gitlab-master`.

The signing job reads the repository secret `APK_SIGNING_KEY_PEM` as a PEM
private key and passes a temporary file path to the build script. The public
key must match the fingerprint above. A separate job publishes both indexes,
all eight packages and the checksums together on the `apk` branch. Older APKs
remain available to clients with cached indexes. Running the same revision
again leaves the published files intact.

After publication, check the [feed commit](https://github.com/guilhem/prplMesh/commits/apk/)
and run `apk update` and `apk policy prplmesh-agent` on a test system for
each architecture. Verify the expected revision before upgrading devices.

## Choose the packages

| Package | Contents and dependencies |
| --- | --- |
| `prplmesh-agent` | Agent, shared libraries, transport, fronthaul, vendor message helper, init script and UCI configuration |
| `prplmesh-controller` | Controller and its configuration, requires the matching agent |
| `prplmesh-cli` | CLI and `libbml`, requires the matching agent |
| `prplmesh` | All components in one package, conflicts with the split layout |

The [splitter](../tools/openwrt/split-apk.py) sets fresh agent installs to
`enabled=0`, `management_mode=Multi-AP-Agent`, `master=0` and `gateway=0`.
Adding the controller preserves these settings. Before enabling the service,
check interface names, radio provisioning and the intended UCI role. A combined
node uses `Multi-AP-Controller-and-Agent` and `master=1`. Set `gateway` according
to the network topology.

## What saves space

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
  Modes `b` and `g` remain on 2.4 GHz. Automatic client steering from 5 to
  6 GHz requires separate controller support.
* Channel lookups avoid temporary sets. Scan reports keep a single snapshot
  of the neighbors and stop cleanly if the radio disappears.
* The agent checks each 802.11k beacon report before reading it. A truncated
  frame contributes no measurements. An empty result can share a frame with
  valid measurements.
