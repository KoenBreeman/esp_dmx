"""Run the Fix22P negative control on Linux, using the candidate tests."""
from collections import Counter
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

BASE = "77360720a81f8e2d25afcf52382a096550f21a23"
HERE = Path(__file__).resolve().parents[1]
ROOT = HERE.parents[1]
# Predicted by inspection of Fix22N. Check each test, expression and multiplicity.
EXPECTED = {
    "test_isr_regression": {
        ("t_break_fifo_overflow", "hm_driver.dmx.size == previous"): 4,
        ("t_break_fifo_overflow", "hm_driver.dmx.err == DMX_ERR_UART_OVERFLOW"): 4,
        ("t_break_fifo_overflow", "hm_notify.value == DMX_ERR_UART_OVERFLOW"): 4,
        ("t_break_fifo_overflow", "lease.metadata.error == DMX_ERR_UART_OVERFLOW"): 4,
        ("t_break_overflow_pool_pressure", "hm_driver.dmx.size == 512 && POOL.dropped_dmx == 1"): 2,
    },
    "test_rx_consumer_io": {
        ("t_break_overflow_consumer", "p.err == DMX_ERR_UART_OVERFLOW && !p.is_rdm && p.size == 4"): 2,
    },
}
B1 = {
    "test_isr_regression": "XFAIL [t_b1_frame_ready_without_next_break] B1: POOL.dmx_ready.count == 1 && hm_dm.count == 1",
    "test_rx_consumer_io": "XFAIL [t_b1_dmx_receive_after_last_slot] B1: n == 25",
}


def check_result(name, result):
    expected = EXPECTED[name]
    failures = Counter()
    xfails = []
    lines = result.stdout.splitlines()
    total = sum(expected.values())
    if (result.returncode != 1 or result.stderr or not lines
            or not re.fullmatch(rf"SUMMARY pass=[1-9]\d* fail={total} xfail=1 xpass=0", lines[-1])):
        raise SystemExit(f"{name}: wrong exit status, stderr or summary")
    for line in lines[:-1]:
        match = re.fullmatch(r"FAIL \[([^]]+)\] .*?:\d+ (.*)", line)
        if match:
            failures[match.groups()] += 1
        elif line.startswith("XFAIL "):
            xfails.append(line)
        elif not line.startswith("INFO ["):
            raise SystemExit(f"{name}: unexpected output: {line}")
    if xfails != [B1[name]] or failures != expected:
        raise SystemExit(f"{name}: wrong negative-control result")


def main():
    cc = os.environ["CC"]
    if cc not in ("gcc", "clang"):
        raise SystemExit("Set CC to gcc or clang")
    os.chdir(ROOT)
    with tempfile.TemporaryDirectory() as tmp:
        build = Path(tmp)
        # Extract the real ISR from the pinned Git object without touching the checkout.
        uart = build / "src/dmx/hal/uart.c"
        uart.parent.mkdir(parents=True)
        uart.write_bytes(subprocess.check_output(["git", "show", f"{BASE}:src/dmx/hal/uart.c"]))
        print(f"Negative control: {BASE} UART, candidate tests, {cc}", flush=True)
        subprocess.run([sys.executable, HERE / "tools/extract_isr.py", build,
                        build / "isr_extract.inc"], check=True)
        flags = ["-std=gnu11", "-g", "-O1", "-Wall", "-Wextra", "-Wno-unused-function",
                 "-Wno-unused-parameter", "-Wno-sign-compare", "-Wno-missing-field-initializers",
                 "-fsanitize=address,undefined", "-fno-sanitize-recover=all",
                 "-fno-omit-frame-pointer", "-DDMX_RX_POOL_HOST_TEST=1",
                 "-DESP_IDF_VERSION_MAJOR=5", "-include", "tests/assert.h",
                 "-include", HERE / "mocks/host_compat.h"]
        for inc in (HERE / "mocks", build, HERE / "host", HERE / "tests",
                    "tests/rx_runtime_mocks", "tests", "src", "src/dmx/include",
                    "src/rdm/include", "."):
            flags.extend(["-I", inc])
        for name in EXPECTED:
            exe = build / name
            sources = [HERE / "tests" / (name + ".c"), HERE / "host/host_mocks.c",
                       "src/dmx/rx_pool.c", "src/rdm/driver.c"]
            if name == "test_rx_consumer_io":
                sources.append("src/dmx/io.c")
            subprocess.run([cc, *flags, *sources, "-o", exe], check=True)
            result = subprocess.run([exe], capture_output=True, text=True)
            print(result.stdout, end="", flush=True)
            print(result.stderr, end="", file=sys.stderr)
            check_result(name, result)
        print("Fix22P negative control matched. Full candidate suite still required.")


if __name__ == "__main__":
    main()
