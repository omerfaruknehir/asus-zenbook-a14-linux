# libssc A14 VEML3328 color/ambient-light integration

Recovered project patch set from the December 9 Native17 qualification. Target upstream: libssc 0.4.2 (Debian packaging 0.4.2-3); [upstream source](https://codeberg.org/DylanVanAssche/libssc). Current physical UX3407RA package inventory (2026-12-23) reports `libssc2`, `libssc-bin` and `libssc-dev` at `0.4.2-3+a14.1`. This is a source recovery, not a byte-for-byte rebuilt package.

- `light.patch`: model-gated color sensor selection, preserved lux signal ABI, validated lux/CCT/xy/XYZ signal, reference lifetime correction.
- `cli.patch`: reports color values in the CLI.
- `libssc-a14-color-private.h`: data/model validation.
- `patch-libssc.py`: equivalent project source transformation; use the patch set or this transform, not both.
- `test-a14-color.c`: standalone format, model, and invalid-value checks.

Original qualification records: ARM64 Meson build, 69/69 exported ABI comparison, 20 live highest-accuracy color events, and four Debian binary packages built. A later on-device package inventory matches that version. Independent host-side verification of the archived standalone test, 2026-12-23: `cc -std=c11 -Wall -Wextra -Werror -O2 test-a14-color.c -lm` passed. This does not independently establish current full package binary/source identity or validate the entire daemon and sensor-proxy stack.

Licensing: the installed upstream packaging identifies AGPL-3+ and GPL-3/GPL-3+ components; the recovered new C header and test explicitly carry AGPL-3.0-or-later. Retain the upstream file notices and corresponding source/license obligations when integrating the patches. [AGPL-3.0 text](https://www.gnu.org/licenses/agpl-3.0.en.html), [GPL-3.0 text](https://www.gnu.org/licenses/gpl-3.0.en.html). The unmodified upstream tree and complete Debian source package are not bundled here.

## Exact recovered source hashes

| File | SHA-256 |
|---|---|
| `cli.patch` | `2873a40b9b8b82000d3884b9cbb180b5b17b1a7bf32d0d888688132b7e5da5ff` |
| `light.patch` | `8f5e48698b06b7b8298ecfe7feed79f486bf3baa78f891335346973474555187` |
| `libssc-a14-color-private.h` | `a8c83a8b8c009903eaa32445dd3ac14dee01fff46f0ae2e51c398ae0351ff87f` |
| `patch-libssc.py` | `65271dc983d2c5afa64f9105ebfacc7355cddfd68a52440bf5484e64411d680e` |
| `test-a14-color.c` | `6ce73db039e5ba3472dd0694734a24b83c309d36203474448cf18b791a33e36b` |
