"""Reuse the historical durable owner test with revocation during NVS commit."""
from pathlib import Path
import tempfile
import subprocess
import os

root = Path.cwd()
history = next(root.parent.glob("*r137_package"))/"tests"
with tempfile.TemporaryDirectory() as temp:
    d = Path(temp)
    (d/"esp_dmx").symlink_to(root)
    (d/"ESPHome_fork").symlink_to(root.parent/"ESPHome_fork_v5-next")
    (d/"mocks").symlink_to(history/"mocks")
    original = (history/"test_product.cpp").read_text()
    scenario = original.replace("  drop_on_commit=true;", "  drop_on_commit=true; unsigned checks=0;")
    scenario = scenario.replace("!owner.mutation()->service(true)&&executed==1",
                                "!owner.mutation()->service([&](){return ++checks==1;})&&checks==2&&executed==1")
    assert "checks==2" in scenario
    (d/"test_product.cpp").write_text(scenario)
    for cc,cxx in [("gcc","g++"),("clang","clang++")]:
        env=dict(os.environ,CC=cc,CXX=cxx,ASAN_OPTIONS="halt_on_error=1",UBSAN_OPTIONS="halt_on_error=1")
        for runner in [history/"run_product.sh", d/"run_product.sh"]:
            if runner.parent == d:
                runner.write_bytes((history/runner.name).read_bytes())
            subprocess.run(["bash",runner,d],env=env,check=True)
