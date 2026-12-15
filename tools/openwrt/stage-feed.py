#!/usr/bin/env python3
"""Stage a verified OpenWrt feed for one commit on the apk branch."""

import hashlib
from pathlib import Path
import re
import sys


RELEASE = "25.12.6"
ARCHES = ("mipsel_24kc", "aarch64_generic")
KEY_SHA256 = "8d354637e8d96685d190fb80130c22f4f0c7241856b504e4e5d93f73ba5d6565"


def checked(path):
    if path.resolve() != path or not path.is_file() or not path.stat().st_size:
        sys.exit(f"Expected a non-empty regular file at {path}")
    return path


def verify(root):
    # Older APKs stay available to clients with cached indexes. A partial newer
    # revision must fail validation even if the old checksum list is intact.
    revisions = []
    for package in root.glob(f"{RELEASE}/*/*.apk"):
        match = re.fullmatch(r"prplmesh(?:-agent|-controller|-cli)?-6\.2\.0-r([1-9][0-9]*)\.apk", package.name)
        if not match:
            sys.exit(f"Unexpected package name {package}")
        revisions.append(int(match[1]))
    if not revisions:
        sys.exit(f"No APKs in {root}")
    revision = max(revisions)
    paths = [Path("prplmesh.pem")]
    for arch in ARCHES:
        directory = Path(RELEASE) / arch
        paths.append(directory / "packages.adb")
        for role in ("", "-agent", "-controller", "-cli"):
            paths.append(directory / f"prplmesh{role}-6.2.0-r{revision}.apk")

    hashes = {path: hashlib.sha256(checked(root / path).read_bytes()).hexdigest() for path in paths}
    if hashes[Path("prplmesh.pem")] != KEY_SHA256:
        sys.exit(f"Unexpected public key in {root}")
    expected = [f"{digest}  {path}" for path, digest in hashes.items()]
    if sorted(checked(root / "SHA256SUMS").read_text().splitlines()) != sorted(expected):
        sys.exit(f"Checksum list mismatch in {root}")
    return revision, paths


def stage(feed, repo, source):
    if not re.fullmatch("[0-9a-f]{40}", source):
        sys.exit("Expected a full source commit SHA")
    revision, paths = verify(feed)
    files = {p.relative_to(feed) for p in feed.rglob("*") if p.is_symlink() or not p.is_dir()}
    if files != set(paths) | {Path("SHA256SUMS")}:
        sys.exit("Unexpected files in the release artifact")
    current, _ = verify(repo)
    if revision < current:
        sys.exit(f"Refusing to downgrade r{current} to r{revision}")
    if revision == current:
        print(f"Already published r{revision}. Keeping the original signed files.")
        return

    notices = checked(repo / "NOTICES.txt")
    text = notices.read_text()
    title = f"prplMesh 6.2.0-r{current} for OpenWrt {RELEASE}"
    url = "https://github.com/guilhem/prplMesh/tree/"
    text, count = re.subn(re.escape(url) + "[0-9a-f]{40}/tools/openwrt",
                          f"{url}{source}/tools/openwrt", text)
    if not text.startswith(title + "\n") or count != 1:
        sys.exit("Check the version and build source in NOTICES.txt")

    snapshot = Path(__file__).with_name("source.commit").read_text().strip()
    if not re.fullmatch("[0-9a-f]{40}", snapshot):
        sys.exit("Expected a pinned prplMesh source commit")
    start = text.index("Sources and build")
    end = text.index("OpenWrt package recipe", start)
    text = (text[:start] + "Sources and build\n-----------------\n\n"
            f"prplMesh fork snapshot\n{url}{snapshot}\n\n" + text[end:])

    for path in paths:
        if path.suffix == ".apk":
            with (repo / path).open("xb") as package:
                package.write((feed / path).read_bytes())
    for arch in ARCHES:
        index = Path(RELEASE) / arch / "packages.adb"
        (repo / index).write_bytes((feed / index).read_bytes())
    (repo / "SHA256SUMS").write_bytes((feed / "SHA256SUMS").read_bytes())
    notices.write_text(text.replace(f"-r{current} ", f"-r{revision} ", 1))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit("Usage: stage-feed.py FEED REPOSITORY SOURCE_SHA")
    stage(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), sys.argv[3])
