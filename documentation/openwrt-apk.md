# Build a smaller prplMesh agent for OpenWrt

For an access point managed by a separate controller, install only `prplmesh-agent`.
The [build script](../tools/openwrt/build-apk.sh) produces signed prplMesh
`6.2.0-r3` feeds for OpenWrt 25.12.6 on both targets below.

| Device | Target | Package architecture |
| --- | --- | --- |
| Zyxel WSM20 | `ramips/mt7621` | `mipsel_24kc` |
| NanoPi R5C | `rockchip/armv8` | `aarch64_generic` |

## Build and verify a test feed

Use a full Git checkout on x86-64 Linux. Run as an ordinary user with the OpenWrt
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
the repository and feed. Authenticate the public key independently before trusting
it on a device. The checksum list alone cannot establish trust.

To split existing signed `prplmesh-6.2.0-r3.apk` files for both targets, pass the
source feed root and its independently trusted public key. For example, to reuse
the test feed you just built locally, run

```sh
./tools/openwrt/build-apk.sh "$TMPDIR/repacked" \
    "$TMPDIR/test-feed" "$TMPDIR/test-feed/prplmesh.pem"
```

This mode verifies and re-signs the full packages. It preserves their compiled code.
Use a source build to change optimization flags or radio detection.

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

The script applies the OpenWrt package patches and backports changes to two
source files from the Git range `fbe3ca312..c778e8823`. Keep both commits
reachable when integrating the branch. To include subsequent changes, update
the pinned range in the script and rebuild. Local edits are excluded.

* The OpenWrt recipe passes `-DPRPLMESH_RELEASE_OPTIMIZATION:STRING=` so the
  SDK's `-Os` takes effect for C and C++. Other Release builds retain the
  project's default `-O2`.
* For initial nl80211 detection, an explicit hostapd `band` takes precedence.
  Without it, `hw_mode=a` selects 6 GHz for a recognized 6 GHz operating class
  such as `op_class=133`. Missing or invalid classes fall back to 5 GHz.
  Modes `b` and `g` remain on 2.4 GHz. Automatic client steering from 5 to
  6 GHz requires separate controller support.
