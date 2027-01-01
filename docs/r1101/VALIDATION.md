# r1.101 sidecar validation

The native WSL harness requires Python 3, CMake and Ninja already present.
It uses the frozen r1.99 runner, matrix and archive pin list as fixture
inputs; it does not open or revalidate the candidate ZIPs. Fixtures cover
split interpreters and the stock version pin, first resolution without a
lock, admission and lock mutation, interrupted evidence, state isolation
and 12/10/6 group selection. The CMake check uses a no-language project and
Ninja dry-run only. The probe is also exercised without a Synology runtime,
with a synthetic credential-bearing URL to check redaction.

Initial harness launches failed at the PowerShell/WSL quoting boundary and
then at script execution because the newly written shell files had CRLF
line endings. The quoting was corrected using `wsl --exec`, and only the
new sidecar texts were normalized to LF and BOM-free UTF-8. The first
successful run and the final run are separate typescript captures.

None of these checks attest the actual running container or prove the
archived ESPHome CMake configuration will succeed with live candidate
dependencies. Those checks must not be inferred from this evidence.
