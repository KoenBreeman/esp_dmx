#!/usr/bin/env python3
"""Verify, prepare, or compile the frozen r1.99 matrix. Never flashes."""

import argparse
from collections import Counter
import csv
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import subprocess
import sys
import tarfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parent
PROFILES = ("v51", "controller", "v52", "v53", "v54", "combined")
BOARDS = {"esp32": ("esp32dev", "GPIO17", "GPIO16", "GPIO4"),
          "esp32s3": ("esp32-s3-devkitc-1", "GPIO17", "GPIO18", "GPIO16")}
FEATURES = {
    "v51": "SESSION OWNER STATUS PML DIAGNOSTICS METADATA CONTROLS",
    "v52": "NETWORK NETWORK_SET FIXTURE",
    "v53": "TRANSFER_CORE",
    "v54": "INVENTORY_CORE NATIVE_INVENTORY PROPERTIES NATIVE_PROPERTIES CONTROLLER_INVENTORY NATIVE_POLICY",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def sha_entries(text):
    entries = {}
    for line in text.splitlines():
        sha, name = line.split("  ", 1)
        p = PurePosixPath(name)
        require(re.fullmatch(r"[a-f0-9]{64}", sha) and name not in entries
                and not p.is_absolute() and ".." not in p.parts
                and str(p) == name and name != "." and "\\" not in name,
                f"Invalid manifest entry: {line}")
        entries[name] = sha
    require(entries, "Empty checksum manifest")
    return entries


def verified_files(directory, manifest):
    entries = sha_entries(manifest.read_text())
    for name, sha in entries.items():
        path = directory / name
        require(path.resolve().is_relative_to(directory.resolve()) and digest(path) == sha,
                f"Digest mismatch: {path}")
    return entries


def archive_name(profile):
    return f"r198-{profile}-synology-source-r1.zip"


def archive_check(directory, profile, pins):
    path = directory / archive_name(profile)
    require(digest(path) == pins[path.name], f"Wrong candidate digest: {path}")
    with ZipFile(path) as z:
        entries = sha_entries(z.read("SHA256SUMS.txt").decode())
        require(len(z.namelist()) == len(entries) + 1 and
                set(z.namelist()) == entries.keys() | {"SHA256SUMS.txt"},
                f"Unlisted or duplicate ZIP members: {path}")
        for name, sha in entries.items():
            with z.open(name) as stream:
                require(hashlib.file_digest(stream, "sha256").hexdigest() == sha,
                        f"Member digest mismatch: {path}:{name}")
        plan = json.loads(z.read("BUILD-PLAN.json"))
    require(plan["candidate"] == f"r1.98-{profile}"
            and plan["cmake_args"] == [f"-DR198_PROFILE={profile}"]
            and not plan["flash_authorized"] and not plan["final_baseline_reconciled"],
            f"Wrong candidate plan: {path}")
    return path


def matrix():
    with (ROOT / "matrix.csv").open(newline="") as stream:
        rows = list(csv.DictReader(stream))
    require(len({r["id"] for r in rows}) == len(rows) and
            Counter(r["wave"] for r in rows) == {"A": 12, "B": 10, "C": 6},
            "Matrix must have unique IDs and 12/10/6 rows")
    return rows


def expected_features(job):
    if job["wave"] == "B":
        return {"V51_SESSION", "V51_OWNER"} if job["profile"] == "controller" else set()
    profile = job["profile"]
    return {f"{release.upper()}_{flag}" for release, flags in FEATURES.items()
            if profile in (release, "combined") or
            release == "v51" and profile in ("controller", "v52", "v54")
            for flag in flags.split()}


def dump(path, values):
    temp = path.with_suffix(".tmp")
    temp.write_text(json.dumps(values, indent=2, sort_keys=True) + "\n")
    temp.replace(path)


def stage(job, archive, work):
    source = work / "source"
    with ZipFile(archive) as z:
        z.extractall(source)
    library = source / "esp_dmx"
    if job["wave"] != "B":
        return library, None, library / "examples/r197-98/idf"
    recipe = job["recipe"]
    product = source / "ESPHome_fork_v5-next"
    if recipe.startswith("ref-"):
        library = work / "reference/esp_dmx"
        product = work / "reference/product"
        for dest, name in ((library, "r194-96-sources"), (product, "r194-96-esphome-sources")):
            dest.mkdir(parents=True)
            with tarfile.open(source / f"reference-r196/{name}.tar.gz") as tar:
                require(all(m.isfile() or m.isdir() for m in tar.getmembers()),
                        f"Unexpected tar entry: {name}")
                tar.extractall(dest, filter="data")
        shutil.copyfile(source / "reference-r196/Kconfig", library / "Kconfig")
    if "legacy" in recipe:
        yaml = library / "examples/r194-96/responder.yaml"
    elif recipe == "ref-controller":
        yaml = library / "examples/r194-96/controller.yaml"
    else:
        yaml = library / "examples/r197-98/controller.yaml"
    fixture = yaml.read_text()
    require(fixture.count("    type: esp-idf\n") == 1, f"Unexpected framework stanza: {yaml}")
    config = work / "bench.yaml"
    config.write_text(fixture.replace("    type: esp-idf\n",
                                      f"    type: esp-idf\n    version: {job['idf']}\n"))
    return library, product, config


def environment(job, receipt, spec):
    profile = spec.get("environments", {}).get("esphome" if job["wave"] == "B" else job["idf"])
    require(profile, f"No existing toolchain attestation for {job['wave']}/{job['idf']}")
    root = Path(profile["idf_path"]).resolve(strict=True)
    files = verified_files(root, pin_file(receipt, profile["sdk_manifest"]))
    require("tools/cmake/version.cmake" in files and "tools/idf.py" in files, "Incomplete SDK manifest")
    versions = re.findall(r"set\(IDF_VERSION_(?:MAJOR|MINOR|PATCH)\s+(\d+)\)",
                          (root / "tools/cmake/version.cmake").read_text())
    require(".".join(versions) == job["idf"], f"Wrong SDK version at {root}: {versions}")
    tools = profile["tools"]
    for name in ("python", "cmake", "ninja", "compiler"):
        pin = tools[name] if name != "compiler" else tools[name][job["target"]]
        require(digest(Path(pin["path"])) == pin["sha256"], f"Tool digest mismatch: {pin['path']}")
    python = Path(tools["python"]["path"])
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("IDF_", "ESP_IDF_", "ESPHOME_", "CMAKE_", "CCACHE_", "PYTHON"))
           and k not in {"CC", "CXX", "CFLAGS", "CXXFLAGS", "LDFLAGS", "VIRTUAL_ENV"}}
    path = [str(Path(tools[n]["path"]).parent) for n in ("python", "cmake", "ninja")]
    path.append(str(Path(tools["compiler"][job["target"]]["path"]).parent))
    env.update(IDF_PATH=str(root), PATH=os.pathsep.join(path + [env["PATH"]]),
               PYTHONDONTWRITEBYTECODE="1", PYTHONNOUSERSITE="1", IDF_TARGET=job["target"])
    for n in ("python", "cmake", "ninja"):
        require(Path(shutil.which(n, path=env["PATH"]) or "/nonexistent").resolve()
                == Path(tools[n]["path"]).resolve(), f"PATH will not select pinned {n}")
    packages = subprocess.check_output(
        [python, "-c", "import importlib.metadata as m; "
         "print('\\n'.join(sorted(d.metadata['Name']+'=='+d.version for d in m.distributions())))"],
        env=env)
    require(hashlib.sha256(packages).hexdigest() == profile["python_packages_sha256"],
            "Existing Python distribution set differs from receipt")
    if job["wave"] == "B":
        require(profile["synology_esphome"] == "2026.12.2" and profile["image_id"],
                "Existing Synology ESPHome image attestation required")
        require(b"esphome==2026.12.2" in packages.lower().splitlines(),
                "Installed ESPHome runtime is not 2026.12.2")
        mirror = Path(profile["local_component_storage"]).resolve(strict=True)
        env["IDF_COMPONENT_LOCAL_STORAGE_URL"] = mirror.as_uri()
        env["IDF_COMPONENT_CHECK_NEW_VERSION"] = "0"
    else:
        env["IDF_COMPONENT_MANAGER"] = "0"
    return root, python, env, packages, profile


def pin_file(receipt, pin):
    path = receipt.parent / pin["path"]
    require(digest(path) == pin["sha256"], f"Dependency input digest mismatch: {path}")
    return path


def call(args, cwd, env, log, lock):
    args = [str(arg) for arg in args]
    with log.open("ab", buffering=0) as out:
        out.write((json.dumps(args) + "\n").encode())
        result = subprocess.run(args, cwd=cwd, env=env, stdout=out,
                                stderr=subprocess.STDOUT, pass_fds=(lock.fileno(),))
    return result.returncode


def check_call(args, cwd, env, log, lock):
    code = call(args, cwd, env, log, lock)
    if code:
        raise subprocess.CalledProcessError(code, args)


def run(job, archive, work, receipt, spec, bench, lock):
    sdk, python, env, packages, profile = environment(job, receipt, spec)
    evidence = work / "evidence"
    evidence.mkdir()
    (evidence / "python-packages.txt").write_bytes(packages)
    dump(evidence / "inputs.json", {"job": job, "archive_sha256": digest(archive),
                                  "environment_sha256": digest(receipt), "tools": profile["tools"],
                                  "sdk_manifest_sha256": profile["sdk_manifest"]["sha256"],
                                  "bench": bench, "preliminary": True})
    library, product, project = stage(job, archive, work)
    log = evidence / "build.log"
    expected_lock = None
    build = work / "build"
    if product:
        env.update(PYTHONPATH=str(product), ESPHOME_DATA_DIR=str(work / "esphome-data"),
                   ESPHOME_BUILD_PATH=str(work / "generated"))
        args = [python, "-m", "esphome"]
        subs = dict(zip(("board", "tx", "rx", "rts"), BOARDS[job["target"]], strict=True))
        subs["esp_dmx_source"] = str(library)
        recipe = job["recipe"]
        if job["profile"] == "controller":
            subs.update(bench)
        if recipe in ("retry-off", "retry-on"):
            subs["retries"] = str(int(recipe == "retry-on"))
        for key, value in subs.items():
            args.extend(("-s", key, value))
        name = "r195-responder" if "legacy" in recipe else "r194-controller"
        generated = work / "generated" / name
        expected = pin_file(receipt, spec["locks"][job["id"]])
        expected_lock = expected.read_bytes().replace(b"@ESP_DMX@", str(library).encode())
        (evidence / "expected-dependencies.lock").write_bytes(expected_lock)
        check_call(args + ["compile", "--only-generate", project], work, env, log, lock)
        manifest = generated / "src/idf_component.yml"
        require(str(library) in manifest.read_text(), "Generated ESPHome project did not select archived ESP-DMX")
        if "retries" in subs:
            main = (generated / "src/main.cpp").read_text()
            require(re.search(rf"configure\([^,\n]+, {subs['responder_sd']}, 2000, {subs['retries']}\)", main),
                    "Generated controller retry count differs")
        shutil.copyfile(manifest, evidence / "idf_component.yml")
        shutil.copyfile(project, evidence / "bench.yaml")
        (generated / "dependencies.lock").write_bytes(expected_lock)
        build = generated / "build"
        check_call(args + ["compile", project], work, env, log, lock)
        resolved_lock = generated / "dependencies.lock"
        shutil.copyfile(resolved_lock, evidence / "dependencies.lock")
        require(resolved_lock.read_bytes() == expected_lock, "Resolved managed dependency lock differs")
    else:
        name = "r198_bench"
        check_call([python, sdk / "tools/idf.py", "-C", project, "-B", build,
                    f"-DR198_PROFILE={job['profile']}", f"-DSDKCONFIG={work / 'sdkconfig'}",
                    "build", "size"], work, env, log, lock)
        require(not (project / "managed_components").exists() and
                not (project / "dependencies.lock").exists(), "Standalone profile unexpectedly uses managed dependencies")
        dump(evidence / "standalone-dependency-policy.json",
             {"managed_components": [], "manager_enabled": False, "sdk_manifest": profile["sdk_manifest"]})
    for filename in ("CMakeCache.txt", "compile_commands.json", "project_description.json",
                     f"{name}.elf", f"{name}.map", f"{name}.bin"):
        shutil.copyfile(build / filename, evidence / filename)
    description = json.loads((build / "project_description.json").read_text())
    require(Path(description["idf_path"]).resolve() == sdk and description["target"] == job["target"],
            "CMake selected a different SDK or target")
    sdkconfig = Path(description["config_file"])
    shutil.copyfile(sdkconfig, evidence / "sdkconfig")
    require(f'CONFIG_IDF_TARGET="{job["target"]}"' in sdkconfig.read_text(), "Wrong target in sdkconfig")
    cache = (build / "CMakeCache.txt").read_text()
    compiler = re.search(r"^CMAKE_C_COMPILER:[^=]+=(.+)$", cache, re.M)
    require(compiler and Path(compiler[1]).resolve() ==
            Path(profile["tools"]["compiler"][job["target"]]["path"]).resolve(), "CMake used a different compiler")
    enabled = set(re.findall(r"^ESP_DMX_ENABLE_(V5[1-4]_[A-Z_0-9]+):[^=]+=(?:ON|TRUE|1)$", cache, re.M))
    require(enabled == expected_features(job), f"Unexpected features: {sorted(enabled)}")
    db = json.loads((build / "compile_commands.json").read_text())
    dmx_sources = {Path(c["directory"], c["file"]).resolve() for c in db
                   if c["file"].replace("\\", "/").endswith("/src/dmx/io.c")}
    require(dmx_sources == {library / "src/dmx/io.c"}, f"Wrong ESP-DMX source in compile database: {dmx_sources}")
    check_call([python, "-m", "esp_idf_size", "--format", "json", build / f"{name}.map"],
               work, env, evidence / "memory-size.log", lock)
    dump(evidence / "image-size.json", {"app_image_bytes": (build / f"{name}.bin").stat().st_size})


def seal(directory):
    files = sorted(p for p in directory.rglob("*") if p.is_file()
                   and p != directory / "SHA256SUMS.txt")
    (directory / "SHA256SUMS.txt").write_text("".join(
        f"{digest(p)}  {p.relative_to(directory).as_posix()}\n" for p in files))
    verified_files(directory, directory / "SHA256SUMS.txt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("verify", "probe", "prepare", "build"))
    parser.add_argument("--archives", type=Path, default=ROOT / "archives")
    parser.add_argument("--state", type=Path)
    parser.add_argument("--environment", type=Path)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--group", choices=("priority", "release", "compat", "all"))
    selection.add_argument("--job", action="append")
    parser.add_argument("--responder-uid", default="0001:00000001")
    parser.add_argument("--responder-sub-device", type=int, default=0)
    parser.add_argument("--compile-only-approved", action="store_true")
    args = parser.parse_args()
    require(re.fullmatch(r"[a-fA-F0-9]{4}:[a-fA-F0-9]{8}", args.responder_uid)
            and 0 <= args.responder_sub_device <= 512, "Expected RDM UID and sub-device in 0..512")
    bench = {"responder_uid": args.responder_uid, "responder_sd": str(args.responder_sub_device)}
    if args.action == "build":
        require(args.compile_only_approved, "No build: explicit compilation approval required")
    rows = matrix()
    jobs = [r for r in rows if (r["id"] in args.job if args.job else
            not args.group or args.group in ("all", r["group"]))]
    require(jobs and (not args.job or set(args.job) == {r["id"] for r in jobs}),
            "No matching jobs or unknown job ID")
    pins = sha_entries((ROOT / "r198-archives.sha256").read_text())
    archives = {p: archive_check(args.archives.resolve(), p, pins) for p in
                sorted({r["archive"] for r in jobs})}
    if args.action == "verify":
        for row in jobs:
            print(row["id"], row["idf"], row["recipe"], ",".join(sorted(expected_features(row))) or "no optional flags")
        print(f"Verified {len(archives)} archives for {len(jobs)} job inputs; no build run")
        return 0
    if args.action in ("probe", "build"):
        require(args.environment, "Supply the receipt for the existing toolchain; no environment will be installed")
        receipt = args.environment.resolve(strict=True)
        spec = json.loads(receipt.read_text())
    if args.action == "probe":
        blocked = 0
        for job in jobs:
            try:
                environment(job, receipt, spec)
                if job["wave"] == "B":
                    pin_file(receipt, spec["locks"][job["id"]])
                print(job["id"], "PREFLIGHT OK")
            except (OSError, ValueError, KeyError, subprocess.SubprocessError) as e:
                print(job["id"], "BLOCKED:", e)
                blocked += 1
        return int(bool(blocked))
    require(args.state and (args.group or args.job), "Explicit --state and --group or --job required")
    state = args.state.resolve()
    state.mkdir(parents=True, exist_ok=True)
    failed = 0
    with (state / ".runner.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        for job in jobs:
            archive = archives[job["archive"]]
            parent = state / args.action / job["id"]
            parent.mkdir(parents=True, exist_ok=True)
            attempts = sorted(parent.glob("attempt-*"))
            identity = {"archive": digest(archive), "job": job, "runner": digest(Path(__file__)),
                        "environment": digest(receipt) if args.action == "build" else None}
            if job["wave"] == "B" and job["profile"] == "controller":
                identity["bench"] = bench
            if args.action == "build":
                key = "esphome" if job["wave"] == "B" else job["idf"]
                profile = spec.get("environments", {}).get(key, {})
                pins = [profile.get("sdk_manifest")]
                if key == "esphome":
                    pins.append(spec.get("locks", {}).get(job["id"]))
                identity["dependency_inputs"] = {
                    pin["path"]: digest(receipt.parent / pin["path"])
                    if (receipt.parent / pin["path"]).is_file() else None
                    for pin in pins if pin
                }
            status = attempts[-1] / "status.json" if attempts else None
            if status and status.is_file() and (previous := json.loads(status.read_text()))["state"] == "ok":
                verified_files(status.parent / "evidence", status.parent / "evidence/SHA256SUMS.txt")
                if previous["inputs"] == identity:
                    print(job["id"], "SKIP verified prior success", flush=True)
                    continue
            attempt = parent / f"attempt-{len(attempts) + 1:04d}"
            attempt.mkdir()
            status = attempt / "status.json"
            dump(status, {"state": "running", "inputs": identity})
            rc = 0
            error = None
            try:
                if args.action == "prepare":
                    library, product, project = stage(job, archive, attempt)
                    evidence = attempt / "evidence"
                    evidence.mkdir()
                    dump(evidence / "prepared.json", {"library": str(library), "project": str(project),
                         "expected_features": sorted(expected_features(job)), "board": BOARDS[job["target"]],
                         "product": str(product) if product else None})
                else:
                    run(job, archive, attempt, receipt, spec, bench, lock)
            except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as e:
                rc = e.returncode if isinstance(e, subprocess.CalledProcessError) else 1
                error = str(e)
                failed += 1
            evidence = attempt / "evidence"
            evidence.mkdir(exist_ok=True)
            result = {"state": "failed" if rc else "ok", "exit_code": rc, "error": error, "inputs": identity}
            dump(evidence / "status.json", result)
            seal(evidence)
            dump(status, result)
            print(job["id"], f"FAIL {rc}: {error}" if rc else "OK", flush=True)
    return int(bool(failed))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f"STOP: {exc}")
