#!/bin/sh
# Run in the existing ESPHome container. Output JSON only; no changes or builds.
set -eu
export PYTHONDONTWRITEBYTECODE=1
exec python3 -B - <<'PY'
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
from urllib.parse import urlsplit


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def identify(executable):
    path = Path(executable)
    if not path.is_file():
        return {"path": str(path), "status": "missing"}
    proc = subprocess.run([path, "--version"], capture_output=True, text=True, timeout=15)
    return {"path": str(path), "sha256": sha(path), "exit_code": proc.returncode,
            "version": proc.stdout.splitlines()[0] if proc.returncode == 0 and proc.stdout else None}


python_code = r"""
import hashlib, importlib.metadata as m, json, sys
packages = sorted(d.metadata["Name"] + "==" + d.version for d in m.distributions())
result = {"path": sys.executable, "python_version": sys.version.split()[0],
          "python_packages_sha256": hashlib.sha256(("\n".join(packages)+"\n").encode()).hexdigest()}
for package in ("esphome", "idf-component-manager", "esp-idf-size"):
    try:
        dist = m.distribution(package)
    except m.PackageNotFoundError:
        continue
    result[package] = {"version": dist.version, "location": str(dist.locate_file(""))}
print(json.dumps(result))
"""


def python_info(path):
    path = Path(path)
    if not path.is_file():
        return {"path": str(path), "status": "missing"}
    proc = subprocess.run([path, "-IB", "-c", python_code], capture_output=True, text=True, timeout=20)
    if proc.returncode != 0:
        return {"path": str(path), "exit_code": proc.returncode}
    info = json.loads(proc.stdout)
    info["sha256"] = sha(path)
    return info


def mirror_setting(name):
    value = os.environ.get(name)
    if not value:
        return {"status": "unset in probe shell"}
    public = []
    for item in value.split(";"):
        parsed = urlsplit(item)
        path = parsed.path if parsed.scheme in ("", "file") and not parsed.netloc else ""
        if (not parsed.query and not parsed.fragment and
                re.fullmatch(r"/config/[A-Za-z0-9_./-]+", path) and ".." not in Path(path).parts):
            public.append({"local_path": path, "exists": Path(path).is_dir()})
        else:
            public.append({"status": "nonlocal or unsafe value redacted"})
    return {"locations": public}


def lock_info(path):
    content = path.read_text()
    target = re.search(r"^target: (esp32s3|esp32)$", content, re.M)
    return {"path": str(path), "sha256": sha(path), "size": path.stat().st_size,
            "target": target[1] if target else None,
            "manifest_hash": next(iter(re.findall(r"^manifest_hash: ([a-f0-9]{64})$", content, re.M)), None)}


cache = Path("/config/.esphome/idf")
cli = shutil.which("esphome")
cli_python = None
cli_version = None
if cli:
    with Path(cli).open("rb") as stream:
        shebang = stream.readline(512).decode("ascii", "replace")
    if shebang.startswith("#!"):
        words = shlex.split(shebang[2:])
        if words and re.fullmatch(r"python(?:\d+(?:\.\d+)?)?", Path(words[0]).name):
            cli_python = words[0]
        elif len(words) == 2 and Path(words[0]).name == "env" and re.fullmatch(r"python[\d.]*", words[1]):
            cli_python = shutil.which(words[1])
if cli_python:
    proc = subprocess.run([cli_python, "-IB", cli, "version"], capture_output=True, text=True, timeout=20)
    version = re.fullmatch(r"Version: ([\w.+-]+)", proc.stdout.strip()) if proc.returncode == 0 else None
    cli_version = version[1] if version else None

frameworks = {}
for sdk in sorted((cache / "frameworks").glob("*")):
    version_cmake = sdk / "tools/cmake/version.cmake"
    if version_cmake.is_file():
        version = ".".join(re.findall(r"set\(IDF_VERSION_(?:MAJOR|MINOR|PATCH)\s+(\d+)\)",
                                      version_cmake.read_text()))
        frameworks[version] = {"path": str(sdk), "version_file_sha256": sha(version_cmake)}

locks = {}
for name in ("h58-rc4-controller-r1", "h58-rc4-responder-r1"):
    path = cache.parent / "build" / name / "dependencies.lock"
    if path.is_file():
        locks[name] = lock_info(path)

mir = cache / "component_mirror"
print(json.dumps({
    "scope": "existing container CLI and tools; no dashboard process arguments/environment read",
    "shell_python": python_info(sys.executable),
    "esphome_entry_point": {"path": cli, "sha256": sha(Path(cli)) if cli else None,
                            "version": cli_version,
                            "python": python_info(cli_python) if cli_python else None},
    "frameworks": frameworks,
    "idf_pythons": {p.name: python_info(p / "bin/python") for p in sorted((cache / "penvs").glob("*"))
                    if re.fullmatch(r"\d+\.\d+\.\d+", p.name)},
    "compilers": [identify(p) for target in ("esp32", "esp32s3")
                  for p in sorted((cache / "tools/xtensa-esp-elf").glob(
                      f"*/xtensa-esp-elf/bin/xtensa-{target}-elf-gcc"))],
    "cmake": [identify(p) for p in sorted((cache / "tools/cmake").glob("*/bin/cmake"))],
    "ninja": [identify(p) for p in sorted((cache / "tools/ninja").glob("*/ninja"))],
    "component_mirror": {"cached_path": str(mir), "cached_path_exists": mir.is_dir(),
                         "IDF_COMPONENT_LOCAL_STORAGE_URL": mirror_setting("IDF_COMPONENT_LOCAL_STORAGE_URL"),
                         "IDF_COMPONENT_STORAGE_URL": mirror_setting("IDF_COMPONENT_STORAGE_URL"),
                         "IDF_COMPONENT_REGISTRY_URL": mirror_setting("IDF_COMPONENT_REGISTRY_URL")},
    "existing_rc4_locks_not_approved_for_candidate_jobs": locks,
}, indent=2))
PY
