# r1.99 Synology compile-only runner

These are preliminary source inputs, not approved releases or flashable
deliverables. No firmware compilation or upload was performed in r1.99.
Use the existing ESPHome Synology container. Do not start a replacement
container, install an SDK, update the image, substitute a Git pin, or modify
the RC4 configuration. The runner has no flash command.

## What is and is not supported

| Group | Jobs | Existing-environment evidence | Before compilation |
|---|---:|---|---|
| Priority: ESPHome Wave B | 10 | H57 Synology used ESPHome 2026.12.2 / IDF 6.1.1; historical controller r0.2 built for ESP32 and ESP32-S3. This does not prove the live paths, exact r1.99 fixture compatibility or managed dependency locks. | Inspect the live runtime, existing IDF and compiler paths, component mirror, and approve a lock for each row. Use the archived fork code on the existing Python runtime, not the installed stock DMX component. |
| Priority: native Wave A | 2 | Same SDK version as historical ESPHome; standalone `idf.py` access in the existing environment is not attested. | Verify existing 6.1.1 native build entrypoint and tools. These rows produce the standard two-child responder. |
| Remaining Wave A | 10 | Same prerequisite as the two native priority rows. | Verify existing 6.1.1 native tooling. Each row makes an independent responder-based selection/link probe. |
| Compatibility Wave C | 6 | No existing 5.4.3 Synology installation evidenced. The 6.1.1 ESPHome setup is not a substitute. | Run only if the existing 5.4.3 environment can be attested. Otherwise leave all six blocked. |

`matrix.csv` is the canonical 28-row plan. The native controller example is
an optional supplemental build outside that matrix. The board controller
retry comparison is Wave B. The native compatibility group is independent
of Wave B and can be selected separately.

## Commands in the existing Synology ESPHome shell

Extract the Synology package into a new `/config/r199-synology-r1` directory.
Keep `archives/` alongside `runner.py`. Keep work on a Synology volume with
working POSIX file locking and space for separate extracts and attempts:

```sh
cd /config/r199-synology-r1
sha256sum -c SHA256SUMS.txt
python3 runner.py verify --group all
python3 runner.py prepare --group all --state /config/r199-work
```

`verify` checks the frozen outer ZIP digests, every inner member and the
archived plan/profile relationship. `prepare` extracts the exact sources
and writes the derived ESPHome YAML with explicit IDF 6.1.1. It does not
invoke ESPHome or a compiler. The r1.96 rows reconstruct both embedded
r1.96 tarballs and restore the pinned `Kconfig`. Neither reference is the
approved v5.0.0 baseline.

Copy `environment.example.json` to a separate private receipt under
`/config/r199-local`. Fill it from observed, existing inputs; do not use
guessed paths or placeholders. For native jobs add a `6.1.1` and/or
`5.4.3` entry with `idf_path`, `sdk_manifest`, `tools` and
`python_packages_sha256`. `tools.python.path` must be the existing IDF-capable
Python; for Wave B it must also have the existing 2026.12.2 distribution and
dependencies. `tools.compiler` pins the executable selected by CMake for
each target; the executable name is not assumed. Pin SDK content using a
trusted SHA256 manifest relative to that SDK root (including
`tools/cmake/version.cmake` and `tools/idf.py`); pin the manifest's own bytes
in the `sdk_manifest` receipt object. Record the existing container
image ID from the running container via Synology's container inspection.
Record the sorted distribution-list digest using the same interpreter:

```sh
/absolute/existing/bin/python -c "import importlib.metadata as m; print('\n'.join(sorted(d.metadata['Name']+'=='+d.version for d in m.distributions())))" | sha256sum
sha256sum /absolute/existing/bin/python /absolute/existing/bin/cmake /absolute/existing/bin/ninja
```

For each B row add `"<job-id>": {"path": "pins/<job-id>.lock", "sha256": "<digest>"}`
to `locks` for its reviewed `dependencies.lock`. A
lock may use `@ESP_DMX@` for the one staged absolute library path; the
runner substitutes it before use. Add no other tokens. Locks are checked
byte-for-byte after build; a resolver rewrite is a failed attempt, not a
new pin. The historical H57 lock is evidence, not a universal lock for
different YAMLs and targets. If approved locks for these rows do not yet
exist, obtain them in a separately authorized dependency-resolution step
using the same existing environment and archived fixtures. Do not use
the runner to discover new versions or publish an unlocked build. Native
standalone projects disable the component manager and attest the SDK
manifest as their dependency pin.

Use the existing local component mirror and Site/DSM network controls if
offline execution is required: selecting a local mirror is not an egress
firewall. Do not allow network fallback to stand in for absent inputs.
No new toolchain is installed by the runner. Do not copy the private
environment receipt or its device/site paths into the external package.

```sh
python3 runner.py probe --group priority --environment /config/r199-local/environment.json
python3 runner.py probe --group release --environment /config/r199-local/environment.json
python3 runner.py probe --group compat --environment /config/r199-local/environment.json
```

The following are **execution commands for after explicit compile
approval only**. Build the target-paired retry/controller and responder
preview before the remaining profiles. For a live bench, pass the same
confirmed responder UID and child to every compared controller row using
`--responder-uid` and `--responder-sub-device`; the default UID is a placeholder.

```sh
python3 runner.py build --group priority --state /config/r199-work \
  --environment /config/r199-local/environment.json --compile-only-approved
python3 runner.py build --group release --state /config/r199-work \
  --environment /config/r199-local/environment.json --compile-only-approved
python3 runner.py build --group compat --state /config/r199-work \
  --environment /config/r199-local/environment.json --compile-only-approved
```

Use repeatable `--job` to select exact rows instead of a group. Before
compilation the ESPHome path generates the project and checks local source
and retry count. After linking the runner checks the actual compiler,
target, feature flags, local ESP-DMX compilation path and dependency lock.
The acceptance review still checks linker placement and compares like-for-like
maps; a successful link is not IRAM proof.

Each attempt has its own output/logs/exit status. The runner retains ELF,
map, app image, sdkconfig, compile database, project description, lock
and resource report (ESP-IDF size classification for Flash, IRAM, DRAM,
including shared regions). It seals the evidence directory with SHA256.
Rerun the same command after interruption: live processes hold the runner
lock; completed, verified attempts with identical input pins are skipped;
failed/incomplete runs get a new numbered attempt. Do not merge old build
directories. Use the raw map and `memory-size.log` rather than summing
IRAM and DRAM when they share physical memory.

## Supplemental native controller example (not a matrix row)

Use the `native-controller/` wrapper with the verified `esp_dmx` tree in a
prepared `a-esp32-controller` or `a-esp32s3-controller` attempt. The wrapper
uses the unchanged archived native example for discovery and standard GET/SET.
It is **not** the retry/streaming controller; use Wave B for those checks.
The C example hardcodes TX/RX/enable GPIO 17/16/21 and issues real Identify
and start-address SETs: use on an isolated bench with verified wiring and
record/restore settings. Do not assume the standard responder's pinout here.
Compile only after the same 6.1.1 standalone probe and explicit approval:

```sh
IDF_TARGET=esp32 idf.py -C native-controller -B /config/r199-native-controller-esp32 \
  -DR199_ARCHIVED_LIBRARY=/absolute/prepared/attempt/source/esp_dmx \
  -DR198_PROFILE=controller -DSDKCONFIG=/config/r199-native-controller-esp32.sdkconfig build size
```

For S3 use `IDF_TARGET=esp32s3` and separate build/sdkconfig paths. This
supplemental example requires manual evidence capture if built.
