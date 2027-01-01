# r1.97–98 validation record

Validation ran in native Ubuntu 24.04 WSL temporary directories. The tested
working trees were overlays on ESP-DMX `0a3640c6c23a5f005b223ee753e65f5d289ae9c6`
and ESPHome `ea3ae902117fecb587a337cb2559fea8c37a7c8f`. The source archives,
not the base commits alone, identify the candidate inputs.

| Layer | Result |
|---|---|
| Portable C, ASan/UBSan | GCC 13.3.0 and Clang 18.1.3 each passed the v5.1 retry fixture and v5.3 FTC codec/snapshot fixture. The immediate GET test also covers unexpected ACK_TIMER after the final retry: terminal protocol result, quarantine, and no queued poll. |
| ESPHome production-header adapters, ASan/UBSan | G++ and Clang++ each passed feature-off and feature-on. The new direct-binding case observes one admission, two actions, one retry, two clean losses, one terminal timeout, and no completion from a stale ticket. |
| ESPHome DMX native host suite | 22 tests passed using the existing C++ test runner with address/undefined sanitizer flags. This suite is separate from the adapter checks. |
| Release selection | Six profiles passed with each C compiler: standalone v5.1, controller, v5.2, v5.3, v5.4 and combined. Both combined runs also passed network durability/recovery, firmware lifecycle/recovery status and gateway admission/cancellation/ownership. These are host builds, not ESP linker results. |
| Standard standalone responder | GCC and Clang passed syntax checks using the existing mocks and a host-only newlib macro shim. No target execution or on-wire behavior verified. |
| ESPHome generation | ESP32 and ESP32-S3 each generated retry-off controller, retry-on controller and legacy responder (six passes). Generated metadata selected the staged local ESP-DMX source, and controller C++ included the expected retry count. Two negative cases rejected retry count `4` and retry opt-in with downstream inventory. No compiler firmware phase was invoked. |
| B1 | Both existing XFAILs retained; neither was rerun or promoted. |
| Target and physical | Not run. No new ELF/map, resource, UART timing, frame-loss or latency result. The standalone matrix uses the native responder bench for source-selection/link checks; the board controller profile is the ESPHome build in Wave B. The standalone C controller example shows an application-owned session, not a second board firmware. See the [acceptance plan](r197-98-hardware.md) and [proposed matrix](r1.98.md). |

Original output is under `r197-98-evidence`: `initial` and `final` retain
attempts separately. The first extended replay completed the portable
executables and isolation profiles but failed the example syntax step
(missing log mock include) and YAML generation (unsupported override tag).
The corrected example result is `final/standard-local.log`; the corrected
generation is `final/yaml-verified.log`. Intermediate YAML runs failed
on the working-directory environment. The first native host attempt was
missing shared test support; `final/esphome-host-final.log` records the
successful run with that support staged. Earlier failing logs are not
reclassified as passes.

The six r1.98 ZIPs have an internal member-level SHA256 manifest and a
separate archive-level `SHA256SUMS.txt` in validation history. All six
archive digests and all member digests were independently verified after
the transfer: 5,689 entries per ESPHome-containing package and 349 per
other package. Byte comparison against native WSL staging matched 5,676
source/test/generated-input files per ESPHome-containing package and 340
per other package. The 12 r1.94, 14 r1.95 and 44 r1.96 manifest entries
also verified without rewriting historical evidence. The r1.96 reference
is not the final approved v5.0.0 baseline. No firmware was built, flashed
or published.
