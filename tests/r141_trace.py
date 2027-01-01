"""Reconcile the archived catalog with the current source matrix."""
import csv
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

history=json.loads(Path("docs/r140-history.json").read_text())
package=next(Path("../esp_dmx/roadmap").rglob(history["archive"]))
digest=lambda data:hashlib.sha256(data).hexdigest()
assert digest(package.read_bytes())==history["sha256"]
files=list(Path("src").rglob("*.*"))
with ZipFile(package) as archive:
    catalog=json.loads(archive.read("02/catalog/pids.json"))
    for number,record in history["packages"].items():
        for name,expected in record["artifacts"].items():
            data=archive.read(name)
            assert digest(data)==expected
            if name.endswith((".c",".h",".inc",".cpp")):
                for f in files:
                    if f.name==Path(name).name:
                        record["production"][f.as_posix()]=digest(f.read_bytes())
        record["evidence"]=[k for k in record["artifacts"] if "test_results" in k.lower() or "/tests/" in k]
        record["trace"]="path" if record["production"] else "no direct production destination"
    Path("docs/r141-history.json").write_bytes(json.dumps(history,indent=2).encode()+b"\n")

rows=list(csv.DictReader(Path("docs/r140-fields.csv").read_text().splitlines()))
lookup={(int(e["pid"],16),cc):(e,cmd) for e in catalog["entries"] for cc,cmd in e["commands"].items()}
assert len(rows)==len(lookup)==150
for row in rows:
    entry,shape=lookup.pop((int(row["pid"],16),{"10":"D","20":"G","30":"S"}[row["cc"]]))
    assert entry["name"]==row["source"]
    row.update(section=entry["section"],historical_case=entry["test_id"],provider=entry["provider"],
               semantic_gate=entry.get("semantic_gate",""),historical_review=entry["review"],
               historical_contract=json.dumps(shape,sort_keys=True))
assert not lookup
with Path("docs/r141-fields.csv").open("w",newline="",encoding="utf-8") as out:
    writer=csv.DictWriter(out,fieldnames=list(rows[0]),lineterminator=chr(10))
    writer.writeheader()
    writer.writerows(rows)
