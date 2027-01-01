#!/usr/bin/env python3
"""Assemble the Synology and RamsetTV source-only handoff ZIPs."""

import argparse
import hashlib
import json
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

from runner import ROOT, PROFILES, archive_check, require, sha_entries

GATE_ARCHIVE_SHA = "49db4ce2296a0c2c53fa36b0dc62ef37ad829448520957cdea5bb629c31d3e88"
GATES = ("05/tools/release_check.py", "05/release/evidence-template.json",
         "05/release/gates.json", "06/tools/latency_gate.py", "06/latency-policy.example.json",
         "06/LATENCY.md")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def write(z, name, data):
    member = ZipInfo(name, (2027, 1, 1, 0, 0, 0))
    member.create_system = 3
    member.external_attr = 0o100644 << 16
    z.writestr(member, data, compress_type=ZIP_DEFLATED, compresslevel=6)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--archives", type=Path, required=True)
    p.add_argument("--history-gates", type=Path, required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    files = ("runner.py", "matrix.csv", "r198-archives.sha256", "environment.example.json",
             "RUNBOOK.md", "HARDWARE.md", "bench-results.csv", "native-controller/CMakeLists.txt",
             "native-controller/main/CMakeLists.txt")
    common = {f: (ROOT / f).read_bytes() for f in files}
    require(sha(a.history_gates.read_bytes()) == GATE_ARCHIVE_SHA, "Original gate ZIP digest differs")
    with ZipFile(a.history_gates) as gates:
        for prefix in ("05", "06"):
            manifest = gates.read(f"{prefix}/SHA256SUMS.txt")
            entries = sha_entries(manifest.decode().replace("  ./", "  "))
            common[f"gates/{prefix}/SHA256SUMS.original.txt"] = manifest
            subset = {}
            for name in (name for name in GATES if name.startswith(prefix + "/")):
                data = gates.read(name)
                rel = name.removeprefix(prefix + "/")
                require(sha(data) == entries[rel], f"Original gate digest differs: {name}")
                common[f"gates/{name}"] = data
                subset[rel] = entries[rel]
            common[f"gates/{prefix}/SHA256SUMS.selected.txt"] = "".join(
                f"{digest}  {name}\n" for name, digest in sorted(subset.items())).encode()
    pins = sha_entries((ROOT / "r198-archives.sha256").read_text())
    sources = {}
    for profile in PROFILES:
        archive = archive_check(a.archives, profile, pins)
        sources[profile] = (f"archives/{archive.name}", archive.read_bytes())
    a.out.mkdir(parents=True, exist_ok=True)
    for name, profiles in (("synology", PROFILES), ("ramsettv", ("controller",))):
        members = common | dict(sources[p] for p in profiles)
        members["BUILD-PLAN.json"] = (json.dumps({
            "checkpoint": "r1.99", "package": name, "preliminary": True,
            "matrix": "matrix.csv", "active_groups": ["priority"] if name == "ramsettv" else
            ["priority", "release", "compat"],
            "active_job_count": 12 if name == "ramsettv" else 28,
            "history_gates_sha256": GATE_ARCHIVE_SHA,
            "build_validated": False, "flash_authorized": False, "final_baseline_reconciled": False,
        }, indent=2) + "\n").encode()
        sums = {n: sha(data) for n, data in members.items()}
        members["SHA256SUMS.txt"] = "".join(f"{h}  {n}\n" for n, h in sorted(sums.items())).encode()
        dest = a.out / f"r199-{name}-source-r1.zip"
        with ZipFile(dest, "x") as archive:
            for n, data in sorted(members.items()):
                write(archive, n, data)
        with ZipFile(dest) as archive:
            require(archive.testzip() is None and set(archive.namelist()) == members.keys(),
                    f"Bad ZIP: {dest}")
            require(all(sha(archive.read(n)) == h for n, h in sums.items()), f"Bad member digest: {dest}")
        print(f"{sha(dest.read_bytes())}  {dest.name}")


if __name__ == "__main__":
    main()
