"""Probe the ESPHome flag bridge and link real portable component objects."""
import ast
import re
import subprocess
import tempfile
from pathlib import Path

root = Path.cwd()
home = root.parent / "ESPHome_fork_v5-next"
code = (home / "esphome/components/dmx/__init__.py").read_text()
tree = ast.parse(code)
func = next(n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name == "_dmx_idf_features")
exec(ast.get_source_segment(code, func))
assert "for option in _dmx_idf_features" in code
assert 'cg.add_cmake_arg(option, "ON")' in code
names = ["V51_SESSION", "V51_OWNER", "V52_NETWORK", "V53_OTA", "V54_ROUTE"]
sources = ["rdm_v51_transaction.c", "rdm_v51_owner.c", "rdm_v52_owner.c",
           "rdm_v53_transfer.c", "rdm_v54_inventory.c"]
owner = (root / "src/rdm/v51/rdm_v51_owner.c").read_text()
symbol = re.search(r"bool (v51_owner_scan_\w+)\(v51_owner_t \*\w+\)", owner).group(1)
assert symbol in (home / "esphome/components/dmx/dmx_controller_owner.h").read_text()

with tempfile.TemporaryDirectory() as tmp:
    d = Path(tmp)
    (d / "dummy.c").write_text("int placeholder;")
    (d / "CMakeLists.txt").write_text("""
cmake_minimum_required(VERSION 3.16)
project(profile C)
set(IDF_VERSION_MAJOR 6)
set(IDF_VERSION_MINOR 1)
set(IDF_VERSION_PATCH 1)
function(idf_component_register)
  add_library(probe STATIC dummy.c)
  set(COMPONENT_LIB probe PARENT_SCOPE)
endfunction()
include("${LIB}/CMakeLists.txt")
get_target_property(src probe SOURCES)
get_target_property(defs probe COMPILE_DEFINITIONS)
file(WRITE "${CMAKE_BINARY_DIR}/selection" "${defs}\n${src}")
""")
    for mode in ("off", "on"):
        profile = (home / f"tests/components/dmx/r138-{mode}.yaml").read_text()
        assert "platformio_options:" not in profile
        flags = re.findall(r"^    - (-DESP_DMX_\w+)$",profile,re.M)
        assert flags == (["-DESP_DMX_"+n for n in names] if mode=="on" else [])
        options = _dmx_idf_features(flags)
        build = d / mode
        subprocess.run(["cmake","-S",d,"-B",build,"-DLIB="+str(root),
                        *["-D"+key+"=ON" for key in options]],check=True,stdout=subprocess.DEVNULL)
        defs, paths = (build/"selection").read_text().splitlines()
        selected = [Path(p) for p in paths.split(";")]
        for name in sources + ["native_controller.c","rdm_v51_discovery.c","rdm_v51_cap_probe.c",
                               "rdm_v52_ipv4.c","rdm_v54_continuation.c","rdm_v51_continuation.c"]:
            assert sum(p.name==name for p in selected)==int(mode=="on"), name
        for name in names[:3]:
            assert ("ESP_DMX_"+name+"=1" in defs)==(mode=="on")
        print(mode, options)
        if mode=="off":
            continue
        (d/"main.cpp").write_text('#include "rdm_v51_owner.h"'+chr(10)+
            'int main(){return '+symbol+'(nullptr) ? 1 : 0;}')
        for cc,cxx in [("gcc","g++"),("clang","clang++")]:
            common = ["-fsanitize=address,undefined","-fno-pie","-ffunction-sections",
                      "-I"+str(root/"src/rdm/v51"),"-I"+str(root/"src")]
            objects = []
            for path in selected:
                if path.name.startswith('rdm_v') and path.is_absolute():
                    obj = d/(path.stem+".o")
                    subprocess.run([cc,*common,*["-D"+x for x in defs.split(";")],"-c",path,"-o",obj],check=True)
                    objects.append(obj)
            subprocess.run([cxx,*common,*flags,"-no-pie","-Wl,--gc-sections",d/"main.cpp",*objects,"-o",d/"probe"],check=True)
            subprocess.run([d/"probe"],check=True)
            print(cc,symbol,"PASS")
