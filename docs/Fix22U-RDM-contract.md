# RDM transaction and integration contract

## Subdevices and parameter registration

Allocate subdevices in address order starting at 1. Remove them in reverse
order. The 512-device storage limit and the optional index do not limit
controller wire addresses (0 through 65520). An out-of-range NACK echoes
the requested address. Install actual parameter definitions on the devices
that implement the parameter, even when a root prototype supplies metadata.
Use immutable definitions and personality masks. A PID in a supported list
does not by itself install a handler.

## Atomic parameter values

ALL SET excludes the root. The responder owns the lifetime guard and port
mutex throughout validation, commit and response handling. It checks every
participating entry before writing. Standard participants use independently
owned dynamic or staged non-volatile storage. A failed prepare, invalidated
unicast request, or failed response encoding leaves the values as they were.
A successful RAM commit survives TX start or completion failure. Flash
persistence is separate. A failed individual NVS write remains staged for
retry, and a concurrent newer value remains pending after an older write.

Custom handlers opt in with validate_all and apply_all. Validation may
inspect pre-existing state and fail without visible changes. Apply must be
infallible and operates with the port mutex held. In particular there can be
no fallible resource acquisition, flash access, waiting for another task, or
notification with side effects. An ordinary response callback is observational
and cannot serve as a transaction participant. Code which requires fallible
external resources must reserve them under its own correctly ordered contract
before it can adopt these hooks.

Use dmx_parameter_copy_snapshot to copy related owned values and their
generation under one mutex. The generation changes in the same critical
section as successful writes, including local dmx_parameter_set. Raw borrowed
pointers have no multi-value consistency guarantee.

## ESPHome Number integration

Use the owned values as the shared source for RDM GET and channel assignment.
Local or HA edits update that source through dmx_parameter_set. Use the
snapshot generation to drive publication in the existing loop. Keep the
generation pending until publication has caught up. A missed notification
cannot remove that pending generation. The application must make its existing
loop eligible to run after a commit. If the loop can sleep indefinitely,
integration requires a reliable existing wake mechanism. The driver has no
new task or polling loop. Use the latest generation after a delayed wake,
and keep timeouts and equal-value recovery in the existing RX processing.

Do not enter the driver with an application mutex held if a transactional
participant can require that mutex. Prefer a single owned value rather than
a second unsynchronized channel map. ESPHome integration and the wake
guarantee need separate application-level tests.

## Protocol and compatibility

The driver responds to classic and enhanced supported-parameter requests.
Enhanced pages contain at most 57 whole records and commit their cursor only
after TX completion. The controller API falls back to classic only on an
initial UNKNOWN_PID. Callers provide capacity for the entire result and
inspect the return value and ACK.

LANGUAGE 0x0000 restores the configured default. Configure additional
supported two-character codes using rdm_register_language_with_capabilities
during setup. The legacy registration function configures the default code
as the sole supported code. Run CLI/HA state migration against the explicit
list when other languages were previously accepted.

DEVICE_INFO exposes the version bytes to controllers and preserves the 1.0
compatibility profile on the responder. This does not claim full E1.20-2025
conformance. Verify the product-specific requirements and target timing
before changing the advertised profile. Zero queue capacity supports empty
GET QUEUED_MESSAGE and has no capacity for deferred or locally queued data.
Products with local user changes need a queue capacity sized for their policy.

Norm references are ANSI E1.20-2025, sections 6.2.8, 6.3.2, 9.2,
10.3.1, 10.4.1, 10.4.4, 10.5.1, 10.5.7, 10.5.8 and 10.7,
plus tables A-3 and A-17. Host validation cannot establish physical
turnaround, ISR jitter, wake latency, flash crash atomicity or heap usage
on an ESP32.
