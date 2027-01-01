#!/usr/bin/env bash
set -euo pipefail

root=${1:?Windows repositories root mounted in WSL}
work=${2:?empty native directory under /tmp}
[[ -t 0 && "$(realpath "$work")" == /tmp/* && -d "$work" && -z "$(ls -A "$work")" ]]
lib=$root/esp_dmx_v5-next
product=$root/ESPHome_fork_v5-next
mkdir -p "$work/common/esp_dmx" "$work/product/ESPHome_fork_v5-next" \
  "$work/product/ESP-DMX_v5-next_r137_package" "$work/output"
tar -C "$lib" --exclude=.esphome --exclude=__pycache__ \
  -cf - CMakeLists.txt Kconfig LICENSE src examples tests docs/r197-98-validate.sh |
  tar -C "$work/common/esp_dmx" -xf -
tar -C "$product" --exclude=.esphome --exclude=__pycache__ \
  -cf - esphome pyproject.toml |
  tar -C "$work/product/ESPHome_fork_v5-next" -xf -
tar -C "$root/ESP-DMX_v5-next_r137_package" -cf - tests/mocks |
  tar -C "$work/product/ESP-DMX_v5-next_r137_package" -xf -
cp "$lib/docs/"{r1.97.md,r1.98.md,r197-98-hardware.md,r197-98-fields.csv,r197-98-package.sh} "$work/common/"
mkdir "$work/product/reference-r196"
cp "$lib/docs/r194-96-evidence/"r194-96-{sources,esphome-sources}.tar.gz "$work/product/reference-r196/"
cp "$lib/Kconfig" "$work/product/reference-r196/"

python3 - "$work" <<'PY'
import hashlib
import json
import sys
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

work = Path(sys.argv[1])
profiles = ("v51", "controller", "v52", "v53", "v54", "combined")

def files(base):
    return {p.relative_to(base).as_posix(): p for p in base.rglob("*") if p.is_file()}

def write(zipped, name, data):
    info = ZipInfo(name, (2027, 1, 1, 0, 0, 0))
    info.create_system = 3
    info.external_attr = 0o100644 << 16
    zipped.writestr(info, data, compress_type=ZIP_DEFLATED, compresslevel=9)

for profile in profiles:
    has_product = profile in {"controller", "combined"}
    members = files(work / "common")
    if has_product:
        members.update(files(work / "product"))
    plan = {
        "candidate": f"r1.98-{profile}",
        "reference": "r1.96 validated source snapshot; not an approved v5.0.0 baseline",
        "esp_dmx_base": "0a3640c6c23a5f005b223ee753e65f5d289ae9c6",
        "esphome_base": "ea3ae902117fecb587a337cb2559fea8c37a7c8f" if has_product else None,
        "proposed_toolchain": {"esp_idf": "v6.1.1", "historical_control": "v5.4.3"},
        "targets": ["esp32", "esp32s3"],
        "standalone_project": "esp_dmx/examples/r197-98/idf",
        "cmake_args": [f"-DR198_PROFILE={profile}"],
        "esphome_local_source": "esp_dmx" if has_product else None,
        "target_build_validated": False,
        "flash_authorized": False,
        "final_baseline_reconciled": False,
    }
    archive = work / "output" / f"r198-{profile}-synology-source-r1.zip"
    hashes = {}
    with ZipFile(archive, "x") as zipped:
        data = (json.dumps(plan, indent=2) + "\n").encode()
        write(zipped, "BUILD-PLAN.json", data)
        hashes["BUILD-PLAN.json"] = hashlib.sha256(data).hexdigest()
        for name, file in sorted(members.items()):
            data = file.read_bytes()
            write(zipped, name, data)
            hashes[name] = hashlib.sha256(data).hexdigest()
        write(zipped, "SHA256SUMS.txt",
              "".join(f"{digest}  {name}\n" for name, digest in sorted(hashes.items())).encode())
    with ZipFile(archive) as zipped:
        manifest = dict((line.split("  ", 1)[1], line.split("  ", 1)[0])
                        for line in zipped.read("SHA256SUMS.txt").decode().splitlines())
        if zipped.testzip() is not None or set(zipped.namelist()) != manifest.keys() | {"SHA256SUMS.txt"}:
            raise SystemExit(f"{archive.name}: archive member validation failed")
        for name, digest in manifest.items():
            if hashlib.sha256(zipped.read(name)).hexdigest() != digest:
                raise SystemExit(f"{archive.name}: SHA256 mismatch for {name}")
    print(f"{archive.name}: verified {len(hashes)} members")
PY
