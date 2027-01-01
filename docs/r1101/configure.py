"""Generate and configure an archived ESPHome project; do not invoke Ninja."""

import logging
import os
from pathlib import Path
import subprocess
import sys

from esphome import __main__, config
from esphome.build_gen.espidf import write_pch_checksum
from esphome.const import Toolchain
from esphome.core import CORE
from esphome.espidf import toolchain


def main():
    archived, project, *pairs = sys.argv[1:]
    if not Path(__main__.__file__).resolve().is_relative_to(Path(archived).resolve()):
        raise SystemExit("ESPHome generator was not loaded from the archived source")
    logging.basicConfig(level=logging.INFO)
    CORE.config_path = Path(project)
    CORE.toolchain = Toolchain.ESP_IDF
    settings = dict(zip(pairs[::2], pairs[1::2], strict=True))
    CORE.config = config.read_config(settings)
    if CORE.config is None or not CORE.using_toolchain_esp_idf:
        raise SystemExit("Expected a valid native ESP-IDF configuration")
    rc = __main__.write_cpp(CORE.config)
    if rc == 0:
        rc = toolchain._configure_project(verbose=True)
    if rc != 0:
        return rc
    build = CORE.relative_build_path("build")
    # Freeze CMake's graph after the normal two-pass ESPHome configuration.
    # Ninja must not implicitly reconfigure and resolve dependencies during compilation.
    proc = subprocess.run(
        [toolchain._get_idf_tool("cmake"), "-S", str(build.parent), "-B", str(build),
         "-DCMAKE_SUPPRESS_REGENERATION=ON"],
        cwd=build, env=toolchain._get_idf_env(), check=False,
    )
    if proc.returncode != 0:
        return proc.returncode
    write_pch_checksum()
    os.utime(build / "build.ninja")
    return 0


if __name__ == "__main__":
    sys.exit(main())
