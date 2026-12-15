"""Split a verified stock OpenWrt prplMesh APK without rebuilding its C++ binaries."""

import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import yaml


def split(host, keys, package, work):
    apk = host / "bin/apk"
    trusted = [apk, "--keys-dir", keys, "--no-network", "--logfile=no"]
    subprocess.run([*trusted, "verify", package], check=True)
    data = yaml.safe_load(subprocess.check_output([*trusted, "adbdump", package]))
    info = data["info"]
    version = info["version"]
    if (info["name"] != "prplmesh" or info["arch"] != package.parent.name
            or package.name != f"prplmesh-{version}.apk"):
        raise ValueError("Unexpected input package, version or architecture")

    agent, controller, cli = (work / name for name in ("agent", "controller", "cli"))
    agent.mkdir()
    subprocess.run([*trusted, "extract", "--no-chown", "--destination", agent, package], check=True)
    binaries = Path("usr/libexec/prplmesh/bin")
    # The upstream helper starts beerocks_vendor_message even in agent mode.
    def move(file, dest):
        target = dest / file.relative_to(agent)
        target.parent.mkdir(parents=True, exist_ok=True)
        file.rename(target)

    move(agent / binaries / "beerocks_controller", controller)
    move(agent / "usr/share/prplmesh/config/beerocks_controller.conf", controller)
    move(agent / binaries / "beerocks_cli", cli)
    for lib in (agent / "usr/lib").glob("libbml.so*"):
        move(lib, cli)

    config = agent / "etc/config/prplmesh"
    uci = config.read_text()
    for option, old, new in (("management_mode", "Multi-AP-Controller-and-Agent", "Multi-AP-Agent"),
                              ("master", "1", "0"), ("gateway", "1", "0")):
        before = f"option {option} '{old}'"
        if uci.count(before) != 1:
            raise ValueError(f"Unexpected UCI default for {option}")
        uci = uci.replace(before, f"option {option} '{new}'")
    config.write_text(uci)

    metadata = Path("lib/apk/packages")
    for old in (agent / metadata).glob("prplmesh.*"):
        old.unlink()
    for root in (agent, controller, cli):
        name = f"prplmesh-{root.name}"
        deps = [*info["depends"], "!prplmesh"] if root == agent else [f"prplmesh-agent={version}"]
        # OpenWrt's default_postinst and sysupgrade read these files by package name.
        paths = sorted(f"/{p.relative_to(root)}\n" for p in root.rglob("*") if p.is_symlink() or p.is_file())
        db = root / metadata
        db.mkdir(parents=True, exist_ok=True)
        (db / f"{name}.list").write_text("".join(paths))
        if root == agent:
            digest = hashlib.sha256(config.read_bytes()).hexdigest()
            (db / f"{name}.conffiles").write_text("/etc/config/prplmesh\n")
            (db / f"{name}.conffiles_static").write_text(f"/etc/config/prplmesh {digest}\n")

        args = [host / "bin/fakeroot", apk, "mkpkg", "--files", root,
                "--output", package.parent / f"{name}-{version}.apk"]
        for field in ("version", "arch", "license", "origin", "url", "maintainer"):
            args.extend(["--info", f"{field}:{info[field]}"])
        args.extend(["--info", f"name:{name}", "--info", f"description:prplMesh {root.name} for OpenWrt",
                     "--info", f"depends:{' '.join(deps)}"])
        for event, body in data["scripts"].items():
            script = work / event
            script.write_text(body.replace('pkgname="prplmesh"', f'pkgname="{name}"'))
            args.extend(["--script", f"{event}:{script}"])
        subprocess.run(args, env=dict(os.environ, STAGING_DIR_HOST=str(host)), check=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        split(*(Path(arg).absolute() for arg in sys.argv[1:]), Path(tmp))
