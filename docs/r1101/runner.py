#!/usr/bin/env python3
"""r1.101 companion to the immutable r1.99 Synology deployment."""

import argparse
import fcntl
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
VERSION = "2026.12.3"
ORIGINAL = {
    "runner.py": "35c1bcc83d7a3134dcc4515c2bb11ed421ef7da1c284e6045042a809ac3bc26d",
    "matrix.csv": "d9874ee7fe12f31565d80bceead648a9f579dec62910dbe5a6efc6b2b4032eb0",
    "r198-archives.sha256": "ae61af1b770bf8989347adbd64e4ffcf4a03d9e03daeadd5eb949c5d87c106d9",
}


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def source_runner(root):
    for name, pin in ORIGINAL.items():
        require(sha(root / name) == pin, f"Archived input differs: {name}")
    spec = importlib.util.spec_from_file_location("r199_runner", root / "runner.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read(path):
    return json.loads(path.read_text())


def separate_state(path, original):
    protected = (original, original.parent / ".esphome")
    require(not any(path.is_relative_to(root) or root.is_relative_to(path) for root in protected),
            "Use a separate r1.101 state directory outside the deployment and ESPHome data")


def enrollment(old, receipt, probe_path, image_id):
    require(re.fullmatch(r"sha256:[0-9a-f]{64}", image_id), "Supply the image ID shown in Portainer")
    probe = read(probe_path)
    stock = probe["esphome_entry_point"]["python"]
    stock_ready = (probe["esphome_entry_point"]["version"] == VERSION
                   and stock and stock.get("esphome", {}).get("version") == VERSION)
    receipt.parent.mkdir(parents=True, exist_ok=True)
    require(not receipt.exists(), "Use a fresh receipt path")
    manifest = receipt.with_suffix(".sdk611.sha256")
    require(not manifest.exists(), "Use a fresh SDK manifest path")
    sdk = Path(probe["frameworks"]["6.1.1"]["path"]).resolve(strict=True)
    require(sha(sdk / "tools/cmake/version.cmake") ==
            probe["frameworks"]["6.1.1"]["version_file_sha256"], "SDK changed after probe")
    idf_python = probe["idf_pythons"]["6.1.1"]
    require(idf_python["idf-component-manager"]["version"] == "3.1.3"
            and idf_python["esp-idf-size"]["version"] == "2.4.0", "Unexpected SDK Python packages")

    def pick(items, suffix, version):
        hits = [t for t in items if t["path"].endswith(suffix)
                and t.get("exit_code") == 0 and version in (t.get("version") or "")]
        require(len(hits) == 1, f"Missing or ambiguous live tool: {suffix} {version}")
        return hits[0]

    tools = {"python": idf_python,
             "cmake": pick(probe["cmake"], "/4.0.3/bin/cmake", "4.0.3"),
             "ninja": pick(probe["ninja"], "/1.12.1/ninja", "1.12.1"),
             "compiler": {t: pick(probe["compilers"],
                                  f"/esp-15.2.0_20251204/xtensa-esp-elf/bin/xtensa-{t}-elf-gcc",
                                  "15.2.0") for t in ("esp32", "esp32s3")}}
    for pin in (tools["python"], tools["cmake"], tools["ninja"], *tools["compiler"].values()):
        require(sha(Path(pin["path"])) == pin["sha256"], f"Tool changed after probe: {pin['path']}")
    mirror = Path(probe["component_mirror"]["cached_path"])
    if stock_ready:
        require(sha(Path(stock["path"])) == stock["sha256"], "ESPHome interpreter changed after probe")
        require(sha(Path(probe["esphome_entry_point"]["path"])) == probe["esphome_entry_point"]["sha256"],
                "ESPHome entry point changed after probe")
    files = sorted(p for p in sdk.rglob("*") if p.is_file() and ".git" not in p.relative_to(sdk).parts)
    with manifest.open("x") as stream:
        for path in files:
            require(path.resolve().is_relative_to(sdk), f"SDK file escapes SDK root: {path}")
            stream.write(f"{sha(path)}  {path.relative_to(sdk).as_posix()}\n")
    profile = {"idf_path": str(sdk), "tools": tools,
               "python_packages_sha256": idf_python["python_packages_sha256"],
               "sdk_manifest": {"path": manifest.name, "sha256": sha(manifest)}}
    old.dump(receipt, {"image_id": image_id, "probe_sha256": sha(probe_path),
                       "esphome_entry_point": probe["esphome_entry_point"],
                       "esphome_runtime": stock if stock_ready else None, "local_component_storage": str(mirror),
                       "environments": {"6.1.1": profile}})


def environment(old, job, receipt, expected):
    # Wave B shares the already installed SDK, not the dashboard interpreter.
    native = {**job, "wave": "A"} if job["wave"] == "B" else job
    sdk, python, env, _, profile = old.environment(native, receipt, expected)
    stock = None
    if job["wave"] == "B":
        pin = expected["esphome_runtime"]
        require(pin and re.fullmatch(r"sha256:[0-9a-f]{64}", expected["image_id"])
                and pin["esphome"]["version"] == VERSION, f"Live ESPHome {VERSION} receipt required")
        stock = Path(pin["path"])
        require(sha(stock) == pin["sha256"], "ESPHome interpreter differs from receipt")
        entry = expected["esphome_entry_point"]
        require(entry["version"] == VERSION and sha(Path(entry["path"])) == entry["sha256"],
                "ESPHome CLI entry point differs from receipt")
        lines = subprocess.check_output(
            [stock, "-IB", "-c", "import importlib.metadata as m; "
             "print('\\n'.join(sorted(d.metadata['Name']+'=='+d.version for d in m.distributions())))"], env=env)
        require(f"esphome=={VERSION}".encode() in lines.lower().splitlines()
                and hashlib.sha256(lines).hexdigest() == pin["python_packages_sha256"],
                "ESPHome installation differs from live receipt")
        env.pop("IDF_COMPONENT_MANAGER")
        mirror = Path(expected["local_component_storage"]).resolve(strict=True)
        require((mirror / "components").is_dir(), "Existing local component mirror is incomplete")
        env.update(IDF_COMPONENT_LOCAL_STORAGE_URL=mirror.as_uri(), IDF_COMPONENT_CHECK_NEW_VERSION="0")
    return sdk, python, stock, env, profile


def check_graph(old, job, build, library, sdk, profile):
    desc = read(build / "project_description.json")
    require(Path(desc["idf_path"]).resolve() == sdk and desc["target"] == job["target"],
            "CMake selected a different SDK or target")
    config = Path(desc["config_file"])
    require(f'CONFIG_IDF_TARGET="{job["target"]}"' in config.read_text(), "Wrong target in sdkconfig")
    cache = (build / "CMakeCache.txt").read_text()
    compiler = re.search(r"^CMAKE_C_COMPILER:[^=]+=(.+)$", cache, re.M)
    require(compiler and Path(compiler[1]).resolve() ==
            Path(profile["tools"]["compiler"][job["target"]]["path"]).resolve(), "Wrong C compiler")
    enabled = set(re.findall(r"^ESP_DMX_ENABLE_(V5[1-4]_[A-Z_0-9]+):[^=]+=(?:ON|TRUE|1)$", cache, re.M))
    require(enabled == old.expected_features(job), f"Unexpected features: {sorted(enabled)}")
    db = read(build / "compile_commands.json")
    paths = {Path(c["directory"], c["file"]).resolve() for c in db if c["file"].endswith("/src/dmx/io.c")}
    require(paths == {library / "src/dmx/io.c"}, f"Wrong ESP-DMX source: {paths}")
    require("CMAKE_SUPPRESS_REGENERATION:UNINITIALIZED=ON" in cache
            or "CMAKE_SUPPRESS_REGENERATION:BOOL=ON" in cache, "CMake regeneration not disabled")
    require("RERUN_CMAKE" not in (build / "build.ninja").read_text(), "Ninja can re-run CMake")
    return config


def snapshot(attempt, generated):
    # Capture immutable inputs, not Ninja's intermediate objects or volatile logs.
    roots = [attempt / n for n in ("source", "reference")] + [generated]
    build = generated / "build"
    graph = [build / n for n in ("CMakeCache.txt", "build.ninja", "CMakeFiles/rules.ninja",
                                "compile_commands.json", "project_description.json")]
    graph.extend(p for p in (build / "config").rglob("*") if p.is_file())
    files = [attempt / "bench.yaml", *graph]
    for root in roots:
        files.extend(p for p in root.rglob("*") if p.is_file() and not p.is_relative_to(build))
    return {p.relative_to(attempt).as_posix(): sha(p) for p in sorted(files)}


def clean_env(env, attempt):
    env = {k: v for k, v in env.items() if not k.startswith(("XDG_", "GIT_", "PIP_"))}
    home = attempt / "home"
    env.update(HOME=str(home), XDG_CACHE_HOME=str(home / "cache"),
               XDG_CONFIG_HOME=str(home / "config"), IDF_COMPONENT_CACHE_PATH=str(home / "components"),
               IDF_TOOLS_PATH=str(attempt / "tools-not-installed"),
               GIT_CONFIG_NOSYSTEM="1", GIT_TERMINAL_PROMPT="0")
    return env


def resolve(old, job, archive, attempt, identity, bench, env_info, guard):
    sdk, _, stock, env, profile = env_info
    evidence = attempt / "evidence"
    library, product, yaml = old.stage(job, archive, attempt)
    env = clean_env(env, attempt)
    env.update(PYTHONPATH=str(product), ESPHOME_DATA_DIR=str(attempt / "esphome-data"),
               ESPHOME_BUILD_PATH=str(attempt / "generated"))
    subs = dict(zip(("board", "tx", "rx", "rts"), old.BOARDS[job["target"]], strict=True))
    subs["esp_dmx_source"] = str(library)
    recipe = job["recipe"]
    if job["profile"] == "controller":
        subs.update(bench)
    if recipe in ("retry-off", "retry-on"):
        subs["retries"] = str(int(recipe == "retry-on"))
    name = "r195-responder" if "legacy" in recipe else "r194-controller"
    generated = attempt / "generated" / name
    args = [stock, "-B", HERE / "configure.py", product, yaml]
    args += [value for pair in subs.items() for value in pair]
    old.check_call(args, attempt, env, evidence / "configure.log", guard)
    manifest = generated / "src/idf_component.yml"
    require(str(library) in manifest.read_text(), "Generated manifest did not select archived ESP-DMX")
    if "retries" in subs:
        require(re.search(rf"configure\([^,\n]+, {subs['responder_sd']}, 2000, {subs['retries']}\)",
                          (generated / "src/main.cpp").read_text()), "Wrong generated retry policy")
    lock = generated / "dependencies.lock"
    raw = lock.read_text()
    require(re.search(rf"^target: {job['target']}$", raw, re.M)
            and re.search(r"^manifest_hash: [a-f0-9]{64}$", raw, re.M), "Invalid candidate lock")
    build = generated / "build"
    config = check_graph(old, job, build, library, sdk, profile)
    require(config.resolve().is_relative_to(generated), "sdkconfig is outside the configured project")
    for p in (lock, manifest, yaml, config, build / "project_description.json"):
        shutil.copyfile(p, evidence / p.name)
    old.dump(evidence / "resolution.json", {"identity": identity, "generated": str(generated),
             "library": str(library), "name": name, "files": snapshot(attempt, generated)})


def admission(old, state, job, identity, approval):
    require(approval, "No approved resolution for this job; run resolve then review its evidence")
    matches = []
    for attempt in (state / "resolve" / job["id"]).glob("attempt-*"):
        manifest = attempt / "evidence/SHA256SUMS.txt"
        if manifest.is_file() and sha(manifest) == approval:
            matches.append(attempt)
    require(len(matches) == 1, "Approval does not identify a unique resolution for this job")
    attempt = matches[0]
    evidence = attempt / "evidence"
    old.verified_files(evidence, evidence / "SHA256SUMS.txt")
    require(read(evidence / "status.json")["state"] == "ok", "Resolution did not complete successfully")
    resolution = read(evidence / "resolution.json")
    require(resolution["identity"] == identity, "Wrong job, archive, bench, runner or environment")
    generated = Path(resolution["generated"])
    library = Path(resolution["library"])
    require(all(p.resolve().is_relative_to(attempt) for p in (generated, library)),
            "Approved paths are not in the original resolution directory")
    require(snapshot(attempt, generated) == resolution["files"], "Resolved source, graph or lock drifted")
    require(sha(generated / "dependencies.lock") == sha(evidence / "dependencies.lock"),
            "The reviewed dependency lock does not match the configured lock")
    return attempt, generated, library, resolution["name"]


def locked_build(old, state, job, identity, approval, evidence, env_info, guard):
    sdk, python, _, env, profile = env_info
    attempt, generated, library, name = admission(old, state, job, identity, approval)
    build = generated / "build"
    config = check_graph(old, job, build, library, sdk, profile)
    env = clean_env(env, attempt)
    env["IDF_COMPONENT_MANAGER"] = "0"
    ninja = profile["tools"]["ninja"]["path"]
    old.check_call([ninja, "-n", "all", "size"], build, env, evidence / "dry-run.log", guard)
    old.check_call([ninja, "all", "size"], build, env, evidence / "build.log", guard)
    admission(old, state, job, identity, approval)
    for p in (config, generated / "dependencies.lock", *(build / n for n in
              ("CMakeCache.txt", "compile_commands.json", "project_description.json",
               f"{name}.elf", f"{name}.map", f"{name}.bin"))):
        shutil.copyfile(p, evidence / p.name)
    old.check_call([python, "-m", "esp_idf_size", "--format", "json", build / f"{name}.map"],
                   build, env, evidence / "memory-size.log", guard)
    old.dump(evidence / "image-size.json", {"app_image_bytes": (build / f"{name}.bin").stat().st_size})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("enroll", "probe", "resolve", "build"))
    parser.add_argument("--original", type=Path, default=Path("/config/r199-synology-r1"))
    parser.add_argument("--environment", type=Path, required=True)
    parser.add_argument("--observation", type=Path)
    parser.add_argument("--image-id")
    parser.add_argument("--state", type=Path)
    parser.add_argument("--approvals", type=Path)
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--group", choices=("priority", "release", "compat"))
    selection.add_argument("--job", action="append")
    parser.add_argument("--responder-uid", default="0001:00000001")
    parser.add_argument("--responder-sub-device", type=int, default=0)
    parser.add_argument("--configure-only-approved", action="store_true")
    parser.add_argument("--fresh-resolution", action="store_true")
    parser.add_argument("--compile-only-approved", action="store_true")
    args = parser.parse_args()
    old = source_runner(args.original.resolve(strict=True))
    receipt = args.environment.resolve()
    if args.action == "enroll":
        require(args.observation and args.image_id, "Supply the live observation and Portainer image ID")
        separate_state(receipt.parent, old.ROOT)
        enrollment(old, receipt, args.observation, args.image_id)
        return 0
    require(args.group or args.job, "Select a group or explicit job IDs")
    require(re.fullmatch(r"[a-fA-F0-9]{4}:[a-fA-F0-9]{8}", args.responder_uid)
            and 0 <= args.responder_sub_device <= 512, "Expected RDM UID and sub-device in 0..512")
    bench = {"responder_uid": args.responder_uid, "responder_sd": str(args.responder_sub_device)}
    jobs = [r for r in old.matrix() if r["group"] == args.group or r["id"] in (args.job or ())]
    require(jobs and (not args.job or set(args.job) == {r["id"] for r in jobs}), "Unknown job ID")
    expected = read(receipt)
    if args.action == "probe":
        failed = 0
        for job in jobs:
            try:
                environment(old, job, receipt, expected)
                print(job["id"], "ENVIRONMENT OK" + ("; reviewed lock still required" if job["wave"] == "B" else ""))
            except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
                failed += 1
                print(job["id"], "BLOCKED:", error)
        return int(bool(failed))
    require(args.state, "Supply separate r1.101 state directory")
    require(not args.fresh_resolution or args.action == "resolve", "--fresh-resolution is only for resolve")
    require(args.action != "build" or args.compile_only_approved, "No firmware compilation approval")
    require(args.action != "resolve" or args.configure_only_approved, "No dependency resolution approval")
    approvals = {}
    if args.approvals:
        for line in args.approvals.read_text().splitlines():
            pin, job_id = line.split()
            require(re.fullmatch(r"[a-f0-9]{64}", pin) and job_id not in approvals, "Invalid approval list")
            approvals[job_id] = pin
    state = args.state.resolve()
    separate_state(state, old.ROOT)
    state.mkdir(parents=True, exist_ok=True)
    pins = old.sha_entries((old.ROOT / "r198-archives.sha256").read_text())
    verified = {}
    failed = 0
    with (state / ".runner.lock").open("a") as guard:
        fcntl.flock(guard, fcntl.LOCK_EX | fcntl.LOCK_NB)
        for job in jobs:
            wave_b = job["wave"] == "B"
            if args.action == "resolve" and not wave_b:
                print(job["id"], "NO MANAGED DEPENDENCIES; no resolution needed")
                continue
            parent = state / args.action / job["id"]
            parent.mkdir(parents=True, exist_ok=True)
            prior = sorted(parent.glob("attempt-*"))
            attempt = parent / f"attempt-{len(prior) + 1:04d}"
            approval = approvals.get(job["id"])
            identity = {"job": job, "archive": pins[old.archive_name(job["archive"])], "bench": bench,
                        "receipt": sha(receipt), "runner": sha(Path(__file__)), "configure": sha(HERE / "configure.py")}
            inputs = {"identity": identity, "approval": approval}
            rc = 0
            error = None
            try:
                env_info = environment(old, job, receipt, expected)
                digest_key = job["archive"]
                if digest_key not in verified:
                    verified[digest_key] = old.archive_check(old.ROOT / "archives", digest_key, pins)
                archive = verified[digest_key]
                for previous in reversed([] if args.fresh_resolution else prior):
                    e = previous / "evidence"
                    if not (e / "SHA256SUMS.txt").is_file() or not (e / "status.json").is_file():
                        continue
                    status = read(e / "status.json")
                    if status["state"] == "ok" and status["inputs"] == inputs:
                        old.verified_files(e, e / "SHA256SUMS.txt")
                        if wave_b:
                            pin = sha(e / "SHA256SUMS.txt") if args.action == "resolve" else approval
                            admission(old, state, job, identity, pin)
                        print(job["id"], "SKIP verified prior success",
                              sha(e / "SHA256SUMS.txt") if args.action == "resolve" else "", flush=True)
                        break
                else:
                    (attempt / "evidence").mkdir(parents=True)
                    if args.action == "resolve":
                        resolve(old, job, archive, attempt, identity, bench, env_info, guard)
                    elif wave_b:
                        locked_build(old, state, job, identity, approval, attempt / "evidence", env_info, guard)
                    else:
                        (attempt / "evidence").rmdir()
                        old.run(job, archive, attempt, receipt, expected, bench, guard)
                    # Process results are sealed below, including failed attempts.
                    rc = 0
                if not attempt.exists():
                    continue
            except (OSError, ValueError, KeyError, subprocess.CalledProcessError) as exc:
                rc = exc.returncode if isinstance(exc, subprocess.CalledProcessError) else 1
                error = str(exc)
                failed += 1
            evidence = attempt / "evidence"
            evidence.mkdir(parents=True, exist_ok=True)
            old.dump(evidence / "status.json", {"state": "failed" if rc else "ok", "exit_code": rc,
                                               "error": error, "inputs": inputs})
            old.seal(evidence)
            print(job["id"], f"FAIL {rc}: {error}" if rc else "OK",
                  sha(evidence / "SHA256SUMS.txt") if args.action == "resolve" and not rc else "", flush=True)
    return int(bool(failed))


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f"STOP: {exc}")
