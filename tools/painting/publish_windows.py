"""Publish a tested candidate without replacing any earlier archive."""
import argparse
import json
import os
import shutil
import tempfile
import zipfile
from pathlib import Path

from package_windows import deploy_if_configured, digest, git

# Legacy filenames predate semantic versioning. Keep the original identities.
LEGACY = {
    "54d29cb3": ("2", "Regional rectangles, protected painting and hide-aware picking"),
    "0d4e1596": ("3", "Spatial traversal, dirty pages and timing diagnostics"),
    "b28fefd6": ("3", "Shared-edge visibility correction"),
    "0c3245f9": ("4", "Advanced geometry selection tools"),
}


def info(archive):
    with zipfile.ZipFile(archive) as bundle:
        raw = bundle.read(archive.stem + "/RELEASE_INFO.txt").decode("utf8")
    return dict(line.split(": ", 1) for line in raw.splitlines() if line)


def version_key(version):
    base, _, rc = version.partition("-rc.")
    return (*map(int, base.split(".")), not rc, int(rc or 0))


def publish(receipt, dist):
    report = json.loads(receipt.read_text(encoding="utf8"))
    archive = Path(report["archive"]).resolve(strict=True)
    metadata = info(archive)
    version = metadata["Version"]
    if archive.stem != f"OrcaSlicer-RP-v{version}-Win64" or metadata["Git commit"] != report["commit"]:
        raise ValueError("Archive identity differs from the qualification receipt")
    if report["status"] != "qualified" or not report["checks"] or not all(report["checks"].values()):
        raise ValueError("A passing qualification receipt is required")
    sha = digest(archive)
    sidecar = archive.with_suffix(".sha256")
    if sha != report["sha256"] or sidecar.read_text().split() != [sha, archive.name]:
        raise ValueError("Archive checksum mismatch")
    dist.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dist) as staging:
        staging = Path(staging)
        existing = list(dist.glob("OrcaSlicer-RP-v*-Win64.zip"))
        if any(version_key(info(a)["Version"]) > version_key(version) for a in existing):
            raise ValueError("The new version must follow the latest qualified version")
        for src in (archive, sidecar):
            dest = dist / src.name
            if dest.exists():
                if digest(dest) != digest(src):
                    raise FileExistsError("Version already published with different content: " + str(dest))
            else:
                new = staging / src.name
                shutil.copyfile(src, new)
                os.link(new, dest)
        manifests = []
        for release in dist.glob("OrcaSlicer-RP-v*-Win64.zip"):
            m = info(release)
            manifests.append((version_key(m["Version"]), release, m))
        manifests.sort(reverse=True)
        latest = manifests[0][1]
        lines = ["# Regional painting Windows releases", "",
                 f"Latest qualified experimental release · [{latest.stem}]({latest.name})", "",
                 "| Version or legacy checkpoint | Git revision | Phase | Changes | Qualification |",
                 "| --- | --- | --- | --- | --- |"]
        for _, path, m in manifests:
            lines.append(f'| [v{m["Version"]}]({path.name}) · [SHA-256]({path.with_suffix(".sha256").name}) '
                         f'| {m["Git commit"]} | {m["Development phase"]} | {m["Changes"]} | Qualified experimental |')
        for rev, (phase, change) in reversed(LEGACY.items()):
            for path in dist.glob("*-" + rev + ".zip"):
                lines.append(f"| [Legacy {rev}]({path.name}) | {git('rev-parse', rev)} "
                             f"| {phase} | {change} | Previously qualified, superseded |")
        index = staging / "RELEASE_HISTORY.md"
        index.write_text("\n".join(lines) + "\n", encoding="utf8")
        index.replace(dist / index.name)
    deploy_if_configured(archive)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("receipt", type=Path)
    parser.add_argument("dist", type=Path)
    args = parser.parse_args()
    publish(args.receipt, args.dist)
