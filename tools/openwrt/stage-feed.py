#!/usr/bin/env python3
"""Assemble and stage a signed OpenWrt feed for one commit on the apk branch."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


RELEASE = "25.12.6"
ARCHES = ("mipsel_24kc", "aarch64_generic")
KEY_SHA256 = "8d354637e8d96685d190fb80130c22f4f0c7241856b504e4e5d93f73ba5d6565"
NATIVE = ("prplmesh", "prplmesh-agent", "prplmesh-controller", "prplmesh-cli")
LUCI = ("luci-app-prplmesh", "luci-i18n-prplmesh-fr")
VERSION = r"(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)-r[1-9]\d*"
URL = "https://github.com/guilhem/prplMesh/tree/"


def checked(path):
    if path.resolve() != path or not path.is_file() or not path.stat().st_size:
        sys.exit(f"Expected a non-empty regular file at {path}")
    return path


def digest(path):
    return hashlib.sha256(checked(path).read_bytes()).hexdigest()


def version_key(version):
    return tuple(map(int, re.split(r"\.|-r", version))) if version else ()


def luci_names(version):
    return [f"{name}-{version}.apk" for name in LUCI] if version else []


def release_paths(revision, version):
    paths = [Path("prplmesh.pem")]
    for arch in ARCHES:
        folder = Path(RELEASE) / arch
        paths.append(folder / "packages.adb")
        paths.extend(folder / f"{name}-6.2.0-r{revision}.apk" for name in NATIVE)
        paths.extend(folder / name for name in luci_names(version))
    return paths


def checksums(root, paths):
    return sorted(f"{digest(root / path)}  {path}" for path in paths)


def verify(root, *, artifact=False, key_hash=None):
    # Historical packages stay downloadable but only the latest two independent
    # revisions belong in SHA256SUMS. A partially uploaded newer revision fails.
    revision, version = 0, ""
    for package in root.glob(f"{RELEASE}/*/*.apk"):
        match = re.fullmatch(rf"({'|'.join(NATIVE + LUCI)})-({VERSION})\.apk", package.name)
        if not match or package.parent.name not in ARCHES:
            sys.exit(f"Unexpected package name {package}")
        if match[1] in LUCI:
            version = max(version, match[2], key=version_key)
        elif match[2].startswith("6.2.0-r"):
            revision = max(revision, version_key(match[2])[-1])
        else:
            sys.exit(f"Unexpected native version in {package}")
    if not revision:
        sys.exit(f"No native APKs in {root}")
    paths = release_paths(revision, version)
    if artifact:
        files = {p.relative_to(root) for p in root.rglob("*") if p.is_symlink() or not p.is_dir()}
        if files != set(paths) | {Path("SHA256SUMS")}:
            sys.exit("Unexpected files in the release artifact")
    if digest(root / "prplmesh.pem") != (key_hash or KEY_SHA256):
        sys.exit(f"Unexpected public key in {root}")
    if sorted(checked(root / "SHA256SUMS").read_text().splitlines()) != checksums(root, paths):
        sys.exit(f"Checksum list mismatch in {root}")
    for name in luci_names(version):
        if len({digest(root / RELEASE / arch / name) for arch in ARCHES}) != 1:
            sys.exit(f"Mismatched noarch packages for {name}")
    return revision, version, paths


def assemble(current, luci, tools, output, native=None, *, test=False):
    revision, previous, paths = verify(current)
    key = checked(Path(os.environ.pop("APK_SIGNING_KEY")).absolute())
    if key.stat().st_uid != os.getuid() or key.stat().st_mode & 0o777 != 0o600:
        sys.exit("Expected a private signing key owned by you with mode 0600")
    output.mkdir()
    public = output / "prplmesh.pem"
    subprocess.run(["openssl", "pkey", "-in", key, "-passin", "pass:", "-pubout", "-out", public], check=True)
    if not test and digest(public) != KEY_SHA256:
        sys.exit("Unexpected signing key")

    with tempfile.TemporaryDirectory() as tmp:
        keys = Path(tmp) / "keys"
        keys.mkdir()
        apk = [tools / "bin/apk", "--no-network", "--logfile=no", "--keys-dir", keys]
        shutil.copyfile(current / "prplmesh.pem", keys / "published.pem")
        subprocess.run([*apk, "verify", *(current / path for path in paths[1:])], check=True)

        # A PR test can use a second key for newly built packages only.
        shutil.copyfile(public, keys / "build.pem")
        base = current
        if native:
            new, ui, items = verify(native, artifact=True, key_hash=digest(public))
            if ui or new < revision:
                sys.exit("Expected a current or newer native-only feed")
            if new > revision:
                subprocess.run([*apk, "verify", *(native / path for path in items[1:])], check=True)
                revision, base = new, native

        files = sorted(luci.iterdir())
        match = files and re.fullmatch(rf"{LUCI[0]}-({VERSION})\.apk", files[0].name)
        if not match or [p.name for p in files] != luci_names(match[1]):
            sys.exit("Expected one matching LuCI application and French translation")
        version = match[1]
        if version_key(version) < version_key(previous):
            sys.exit("Refusing to downgrade LuCI")
        for path, name in zip(files, LUCI):
            info = subprocess.check_output([*apk, "--allow-untrusted", "adbdump", checked(path)], text=True)
            fields = dict(re.findall(r"^  (name|version|arch): (.+)$", info, re.M))
            if fields != {"name": name, "version": version, "arch": "noarch"}:
                sys.exit(f"Unexpected LuCI metadata in {path}")
            dest = Path(tmp) / path.name
            if previous == version and not test:
                shutil.copyfile(current / RELEASE / ARCHES[0] / path.name, dest)
            else:
                shutil.copyfile(path, dest)
                subprocess.run([*apk, "adbsign", "--allow-untrusted", "--reset-signatures",
                                "--sign-key", key, dest], check=True)
            subprocess.run([*apk, "verify", dest], check=True)

        # Index exactly the bytes to be published, without historical versions.
        for arch in ARCHES:
            folder = output / RELEASE / arch
            folder.mkdir(parents=True)
            for name in NATIVE:
                filename = f"{name}-6.2.0-r{revision}.apk"
                shutil.copyfile(base / RELEASE / arch / filename, folder / filename)
            for name in luci_names(version):
                shutil.copyfile(Path(tmp) / name, folder / name)
            index = folder / "packages.adb"
            subprocess.run([*apk, "mkndx", "--sign-key", key, "--output", index,
                            *sorted(folder.glob("*.apk"))], check=True)
            subprocess.run([*apk, "verify", index], check=True)
    paths = release_paths(revision, version)
    (output / "SHA256SUMS").write_text("\n".join(checksums(output, paths)) + "\n")


def update_notices(text, current, revision, previous, version, source):
    title = f"prplMesh 6.2.0-r{current} for OpenWrt {RELEASE}"
    if not text.startswith(title + "\n"):
        sys.exit("Check the version in NOTICES.txt")
    if current != revision:
        text, count = re.subn(re.escape(URL) + "[0-9a-f]{40}/tools/openwrt",
                              f"{URL}{source}/tools/openwrt", text)
        if count != 1:
            sys.exit("Check the build source in NOTICES.txt")
        snapshot = Path(__file__).with_name("source.commit").read_text().strip()
        if not re.fullmatch("[0-9a-f]{40}", snapshot):
            sys.exit("Expected a pinned prplMesh source commit")
        start = text.index("Sources and build")
        end = text.index("OpenWrt package recipe", start)
        text = (text[:start] + "Sources and build\n-----------------\n\n"
                f"prplMesh fork snapshot\n{URL}{snapshot}\n\n" + text[end:])
        text = text.replace(f"-r{current} ", f"-r{revision} ", 1)
    if previous != version:
        label = "LuCI application and French translation (BSD-2-Clause-Patent)"
        block = f"{label} {version}\n{URL}{source}/applications/luci-app-prplmesh\n\n"
        end = text.index("Attribution\n")
        start = text.index(f"{label} {previous}\n") if previous else end
        text = text[:start] + block + text[end:]
    return text


def stage(feed, repo, source):
    if not re.fullmatch("[0-9a-f]{40}", source):
        sys.exit("Expected a full source commit SHA")
    revision, version, paths = verify(feed, artifact=True)
    current, previous, _ = verify(repo)
    if not version or revision < current or version_key(version) < version_key(previous):
        sys.exit("Refusing a missing package or a downgrade")
    for path in paths:
        if path.suffix == ".apk" and (repo / path).exists() and digest(repo / path) != digest(feed / path):
            sys.exit(f"Refusing to replace published {path}")
    if (revision, version) == (current, previous):
        print(f"Already published r{revision} with LuCI {version}. Keeping the original signed files.")
        return

    notices = checked(repo / "NOTICES.txt")
    text = update_notices(notices.read_text(), current, revision, previous, version, source)
    for path in paths:
        if path.suffix == ".apk" and not (repo / path).exists():
            with (repo / path).open("xb") as package:
                package.write((feed / path).read_bytes())
    for arch in ARCHES:
        index = Path(RELEASE) / arch / "packages.adb"
        (repo / index).write_bytes((feed / index).read_bytes())
    (repo / "SHA256SUMS").write_bytes((feed / "SHA256SUMS").read_bytes())
    notices.write_text(text)


def os_path(name):
    return Path(name).resolve()


if __name__ == "__main__":
    if sys.argv[1:2] == ["assemble"]:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("--test", action="store_true")
        for arg in ("current", "luci", "tools", "output"):
            parser.add_argument(arg, type=os_path)
        parser.add_argument("native", type=os_path, nargs="?")
        assemble(**vars(parser.parse_args(sys.argv[2:])))
    elif len(sys.argv) == 4:
        stage(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), sys.argv[3])
    else:
        sys.exit("Usage: stage-feed.py FEED REPOSITORY SOURCE_SHA")
