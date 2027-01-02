"""Build a versioned, isolated Windows archive from the matching clean checkout."""
import argparse
import hashlib
import json
import shutil
import os
import re
import subprocess
import sys
import tempfile
import zipfile
from datetime import datetime, timezone
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
SEMVER = r"(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)\.(?:0|[1-9]\d*)(?:-rc\.[1-9]\d*)?"
LAUNCHER = ('@echo off\r\nsetlocal\r\nset "WEBVIEW2_USER_DATA_FOLDER=%~dp0data_dir\\webview2"\r\n'
            'start "" "%~dp0orca-slicer.exe" --no-single-instance --datadir "%~dp0data_dir" %*\r\n')


def git(*args):
    return subprocess.check_output(["git", *args], cwd=REPO, text=True).strip()


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def deploy_if_configured(archive):
    """Only an explicitly configured local Windows checkout deploys test builds."""
    if os.name != "nt":
        return
    hook = subprocess.run(["git", "config", "--local", "--get", "orca.rpDeployHook"],
                          cwd=REPO, capture_output=True, text=True)
    if hook.returncode == 1:
        return
    hook.check_returncode()
    script = Path(hook.stdout.strip())
    if not script.is_absolute() or not script.is_file():
        raise ValueError("Expected an absolute path for orca.rpDeployHook")
    subprocess.run([sys.executable, "-B", script, "deploy", archive.resolve()], check=True,
                   env=dict(os.environ, ORCA_RP_SOURCE=str(REPO)))


def runtime_file(rel):
    """Keep offline QA settings and earlier portable launchers out of a normal build."""
    name = rel.as_posix().casefold()
    if name in {"resources/virtual-h2c.offline", "start support engineering.cmd",
                "start regional painting.cmd", "release_info.txt", "sha256sums.txt",
                "readme.md", "changelog.md"}:
        return False
    return rel.parts[0].casefold() != "data_dir" and rel.suffix.casefold() != ".pdb"


def cached_presets(profiles):
    """Match scripts/prune_cached_presets.ps1, without deleting staged input files."""
    replaced = set()
    vendors = {p.stem for p in profiles.glob("*.json") if p.name != "blacklist.json"}
    caches = {p.stem for p in profiles.glob("*.opc") if p.stat().st_size}
    if not vendors or vendors != caches:
        raise ValueError(f"Incomplete preset cache set: {sorted(vendors ^ caches)}")
    for vendor in vendors:
        manifest = profiles / (vendor + ".json")
        data = json.loads(manifest.read_text(encoding="utf-8-sig"))
        replaced.add(Path(manifest.name))
        for key in ("machine_model_list", "process_list", "filament_list", "machine_list"):
            for record in data[key]:
                rel = Path(record["sub_path"])
                if rel.anchor or ".." in rel.parts or rel.suffix.lower() != ".json":
                    raise ValueError(f"Invalid preset reference in {manifest}: {rel}")
                replaced.add(Path(vendor) / rel)
    return replaced


def prepare_profiles(install, scratch):
    """Generate caches using the Release tool from the same build. Never prune the checkout."""
    generator = REPO / "build/src/dev-utils/Release/generate_system_cache.exe"
    if not generator.is_file():
        raise FileNotFoundError("Build generate_system_cache in Release with ORCA_TOOLS=ON")
    staged = Path(scratch) / "resources/profiles"
    shutil.copytree(install / "resources/profiles", staged, ignore=shutil.ignore_patterns("*.opc", "*.cache"))
    env = dict(os.environ, PATH=str(install) + os.pathsep + os.environ["PATH"])
    subprocess.run([generator, "--path", staged, "--log_level", "3"], env=env, check=True,
                   creationflags=getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0))
    return staged, cached_presets(staged)


def package(install, output, *, deploy=True):
    header = (REPO / "src/slic3r/GUI/RegionalPaintingVersion.hpp").read_text()
    values = dict(re.findall(r'^#define ORCA_RP_(\w+) "([^"]+)"$', header, re.M))
    version, phase, upstream = (values[k] for k in ("VERSION", "PHASE", "BASELINE"))
    revision = git("rev-parse", "HEAD")
    if not re.fullmatch(SEMVER, version) or not re.fullmatch(r"[a-f0-9]{40}", upstream):
        raise ValueError("Invalid experimental version or upstream baseline")
    git("merge-base", "--is-ancestor", upstream, revision)
    if git("status", "--porcelain", "--untracked-files=normal"):
        raise ValueError("Commit the release sources before packaging")
    compiled = (REPO / "build/src/slic3r/git_commit_hash.h").read_text()
    if f'#define GIT_COMMIT_HASH "{revision[:8]}"' not in compiled or '#define GIT_COMMIT_SUFFIX ""' not in compiled:
        raise ValueError("Rebuild the clean release revision before packaging")
    exe, dll = (install / f for f in ("orca-slicer.exe", "OrcaSlicer.dll"))
    if not (install / "resources/profiles").is_dir():
        raise FileNotFoundError("Missing installed printer profiles")
    hashes = {p.name: digest(p) for p in (exe, dll)}
    for file, checksum in hashes.items():
        if digest(REPO / "build/src/Release" / file) != checksum:
            raise ValueError("Staged binary differs from the build output: " + file)
    date = datetime.fromtimestamp(dll.stat().st_mtime, timezone.utc).isoformat(timespec="seconds")
    changes = (HERE / "CHANGELOG.md").read_text(encoding="utf-8-sig")
    entry = re.search(r"^## " + re.escape(version) + r"\s*\n(.*?)(?=^## |\Z)", changes, re.M | re.S)
    if not entry:
        raise ValueError("Add this version to CHANGELOG.md before packaging")
    summary = next(line[2:] for line in entry[1].splitlines() if line.startswith("- "))
    name = f"OrcaSlicer-RP-v{version}-Win64"
    info = (f"Version: {version}\nGit commit: {revision}\nDevelopment phase: {phase}\n"
            f"Build date (UTC): {date}\nUpstream baseline: {upstream}\n"
            f"Release status: Experimental\nChanges: {summary}\n")
    output.mkdir(parents=True, exist_ok=True)
    archive = output / (name + ".zip")
    sidecar = archive.with_suffix(".sha256")
    if archive.exists() or sidecar.exists():
        raise FileExistsError(f"Version {version} already exists in {output}")
    with tempfile.TemporaryDirectory(dir=output) as scratch:
        staged, replaced = prepare_profiles(install, scratch)
        temporary = Path(scratch) / archive.name
        with zipfile.ZipFile(temporary, "x", zipfile.ZIP_DEFLATED, compresslevel=3) as bundle:
            for path in sorted(install.rglob("*")):
                rel = path.relative_to(install)
                if rel.parts[:2] == ("resources", "profiles"):
                    if rel.suffix.lower() in {".opc", ".cache"} or Path(*rel.parts[2:]) in replaced:
                        continue
                if runtime_file(rel) and path.is_file():
                    bundle.write(path, name + "/" + rel.as_posix())
            for cache in sorted(staged.glob("*.opc")):
                bundle.write(cache, name + "/resources/profiles/" + cache.name)
            if not (install / "LICENSE.txt").is_file():
                bundle.write(REPO / "LICENSE.txt", name + "/LICENSE.txt")
            for doc in ("README.md", "CHANGELOG.md"):
                bundle.write(HERE / doc, name + "/" + doc)
            bundle.writestr(name + "/data_dir/", b"")
            bundle.writestr(name + "/Start Regional Painting.cmd", LAUNCHER)
            bundle.writestr(name + "/RELEASE_INFO.txt", info)
            bundle.writestr(name + "/SHA256SUMS.txt", "".join(f"{v}  {k}\n" for k, v in hashes.items()))
        with zipfile.ZipFile(temporary) as bundle:
            if bad := bundle.testzip():
                raise ValueError("Archive CRC failed: " + bad)
        checksum = digest(temporary)
        temp_sum = Path(scratch) / sidecar.name
        temp_sum.write_text(f"{checksum}  {archive.name}\n", encoding="ascii")
        os.link(temporary, archive)
        os.link(temp_sum, sidecar)
    print(archive, checksum)
    if deploy:
        deploy_if_configured(archive)
    return archive


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("install", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--no-deploy", action="store_true", help="Create a separate archive without changing the active build")
    args = parser.parse_args()
    package(args.install.resolve(strict=True), args.output.resolve(), deploy=not args.no_deploy)
