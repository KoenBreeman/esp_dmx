"""Reconcile P15-P18 from verified test content, independent of patch names."""
import hashlib
import json
import re
import zipfile
from pathlib import Path

history = json.loads(Path("docs/r141-history.json").read_text())
archive = next(Path("../esp_dmx/roadmap").rglob(history["archive"]))
sha = lambda data: hashlib.sha256(data).hexdigest()
assert sha(archive.read_bytes()) == history["sha256"]
sources = {}
for root in [Path("src/rdm/v51"), Path("../ESPHome_fork_v5-next/esphome/components/dmx")]:
    for path in root.iterdir():
        if path.suffix in (".inc", ".c", ".h", ".cpp", ".py", ".cmake"):
            sources[path.as_posix()] = path.read_text()
result = {}
with zipfile.ZipFile(archive) as z:
    for stage in ("15", "16", "17", "18"):
        record = history["packages"][stage]
        for name, digest in record["artifacts"].items():
            data = z.read(name)
            assert sha(data) == digest
            if "/tests/" not in name and "/tools/" not in name:
                continue
            body = data.decode(errors="replace")
            tokens = set(re.findall(r"\b(?:v51_|rdm_v51_|DMX|RDM_V51_|ESP_DMX_)[A-Za-z0-9_]+", body))
            matches = {}
            for path, code in sources.items():
                found = sorted(tokens.intersection(re.findall(r"\b\w+",code)))
                if found:
                    matches[path] = {"symbols":found,"sha256":sha(Path(path).read_bytes())}
            result[name] = {"sha256":digest,"production":matches,
                            "historical_calls":[l.strip() for l in body.splitlines() if "19/tools" in l]}
            print(name,len(matches))
# Index exact input names in the checked runners. Keep historical tool-only
# destinations explicit when the corresponding code has moved.
for key,entry in result.items():
    with zipfile.ZipFile(archive) as z:
        body=z.read(key).decode(errors="replace")
    names=set(re.findall(r"[A-Za-z0-9_]+[.](?:h|inc|cpp|c|py|sh)\b",body))
    entry["includes_and_calls"]=sorted(names)
    entry["direct_inputs"]={f:sha(Path(f).read_bytes()) for f in sources if Path(f).name in names and Path(f).name!="__init__.py"}
    if key.endswith("test_word_config.py"):
        f=Path("../ESPHome_fork_v5-next/esphome/components/dmx/__init__.py")
        entry["direct_inputs"][f.as_posix()]=sha(f.read_bytes())
    entry["historical_test_inputs"]=sorted(k for k in result if Path(k).name in names and k!=key)
    if key.startswith("18/"):
        entry["role"]="Build and integration gates"
    elif "/tools/" in key:
        entry["role"]="Historical tooling"
    else:
        entry["role"]="Source or validation reference"
Path("docs/r148-lineage.json").write_bytes(json.dumps(result,indent=2).encode()+b"\n")
