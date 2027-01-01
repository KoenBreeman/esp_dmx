# r1.94-96 validation and source receipt

Base commits: ESP-DMX `0a3640c6c23a5f005b223ee753e65f5d289ae9c6`;
ESPHome fork `ea3ae902117fecb587a337cb2559fea8c37a7c8f`. Both are the existing
v5-next trees, not checkout points for the previous working overlays.
The [source archive](r194-96-evidence/r194-96-sources.tar.gz) captures the actual
staged library, fixtures, and ESPHome DMX integration used for the replay.
The separate ESPHome source archive captures all Python/code-generation
sources staged by the validation script. No firmware artifact exists.

Run [the replay script](r194-96-validate.sh) from interactive WSL with a fresh
native `/tmp` directory, the Windows repos mapped under `/mnt`, and the
existing ESPHome test virtualenv. ESPHome uses `--only-generate`.

The original raw outputs are grouped by attempt. Attempt 1 used an
overflow test on a non-continuable PID and too short a YAML TX interval.
Attempt 2 corrected those inputs: GCC and the Clang follow-up each
passed the native transport fixture (57 checks) and responder fixture
(174 checks); both portable retry executables and FTC fixtures passed.
Clang initially rejected a link-only flag during the example's `-c` step.
The all-enabled isolation build initially lacked the existing
`examples/provider_contracts` input; that staging omission was corrected
without changing the historical harness. Four YAML generations passed in
attempt 2. See the `final` logs for the complete corrected replay.
The `ftc-fileid` follow-up validates the final controller FileID rejection
of responder-only `0xff` with both compilers. The `yaml-local` follow-up
checks the generated IDF manifest too: the ESPHome default registry pins
a different source commit unless the YAML supplies the local component path.

Final result: GCC and Clang ASan/UBSan each passed the retry fixture,
57 native controller checks, 174 native responder checks, and the final
FTC fixture. The standalone example compiled with both compilers.
All 12 host release-selection profiles passed (six per compiler), and
all four controller/responder ESPHome profiles generated with the local
source override. Generated manifests and original raw logs are archived.
The existing packed-address native fixtures passed with both compilers:
10 checks with the feature off and 83 with it on, including the block
provider that shares the subdevice footprint helper.

Both B1 XFAILs were preserved unchanged and not re-executed. Existing
ESPHome compiled host evidence is carried forward; these YAML checks
exercise only configuration and generation, not target linking.

## Optimization and release isolation

The retry uses the current transaction slot, ticket and scheduling budget.
Counters are optional and have no allocation or ISR, UART, RX-pool, GPTimer,
autonomous TX, IRAM, or FreeRTOS setting changes. Native raw loss detection
reads the existing observation state and adds a clock check only on a
candidate raw timeout. The standard-address fix uses existing parameter
storage and adds no lock or scan. FTC code is header-only and unused when
not selected by an application; no native handler or OTA coupling was added.
These are source and host observations, not measured firmware performance.

Remaining: target compile/link and timing, physical gates in [r1.96](r1.96.md),
approved baseline reconciliation, and the explicit application/product
decisions in the [requirement matrix](r194-96-fields.csv).
