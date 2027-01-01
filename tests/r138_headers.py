"""Exercise component-local resolution without an extra DMX include path."""
from pathlib import Path
import re
import subprocess
import tempfile

home = Path.cwd().parent / "ESPHome_fork_v5-next"
component = home / "esphome/components/dmx"
for mode in ("on", "off"):
    yaml = (home / f"tests/components/dmx/r138-{mode}.yaml").read_text()
    assert "components/dmx/" not in yaml
    assert "includes:" not in yaml

headers = sorted(component.glob("*.h"))
for header in headers:
    for name in re.findall(r'^#include "([^"]+)"', header.read_text(), re.M):
        if name.startswith("dmx_") or name.startswith("rdm/v"):
            assert (component/name).is_file() or (Path("src")/name).is_file(), name

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    (root/"esphome/components").mkdir(parents=True)
    (root/"esphome/components/dmx").symlink_to(component)
    (root/"esp_netif.h").touch()
    source = root/"main.cpp"
    include = '#include "esphome/components/dmx/dmx_network_esp32.h"'
    source.write_text(include+chr(10))
    for cc in ["g++","clang++"]:
        cmd = [cc,"-E","-DESP_DMX_V52_NETWORK","-DUSE_ESP32","-I"+str(root),
               "-I"+str(Path.cwd()/"src"),"-Itests/driver_semaphore_test_mocks",
               "-Itests",source]
        result = subprocess.run(cmd, capture_output=True)
        if result.returncode:
            raise RuntimeError(result.stderr.decode()[-500:])
        assert b"dmx_network_snapshot.h" in result.stdout
        print(cc, "component path PASS")
