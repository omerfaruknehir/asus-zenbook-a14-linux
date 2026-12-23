# Source reconstruction and reproducibility

The current physical A14 is running the December 22 DPM dispatcher observer on Native24. Its GNU build ID is `b6445a14a24f835ff0fa9b6a8cbd30c8251eee7a`. The upstream base is Linux v7.4-rc1, commit `6628e7d4c6b25c8d18f1345e3a20d21829aae7e4`.

## Recovered components

| Source checkpoint | Evidence | Scope |
|---|---|---|
| Historical r8 | Independently applied to upstream, reproduced the sanitized archived tree | Historical patch; unresolved OEM header excluded; not a complete current build |
| Native1 | 80 original source files matched archived manifests and Git blobs | Historical native ACPI overlay on separate branch |
| Native24 retained inputs | 165 exact source blobs, independently compared against upstream | 130 unchanged, 24 modified, 11 new; 35-file patch reproduces every changed/new blob |
| Guard2 recovery inputs | 30 exact source blobs and archive manifest | Later retained recovery overlay; four overlapping paths differ from Native24 inputs |
| DPM observer | Exact original preimage equals upstream; original observer patch applies cleanly | Single-source replacement, verified running build ID from prior qualification |
| Userspace | Installed service/config snapshot, helpers and libssc color patch set | Tested and unverified components distinguished in userspace documentation |

## What remains incomplete

The later kernels were assembled with retained compiled objects and individual source-driven replacements. Recovery of one archived input overlay does not establish the complete matching source tree. One specifically documented gap is the source corresponding to the retained DispCC object in slot 2484 (SHA-256 `d472a7097e717fb48ce9bc066560e38498d37fa57ef73eac4d2335bcba186788`). Project source recovery found older source candidates, but their compiled data and text sections did not reproduce the retained object. Do not substitute them or treat a source-shaped reconstruction as an exact source match.

A full reproducibility claim requires the correct source for every retained object, configuration, generated headers, compiler and linker recipes, and a verified full build. This repository contains genuine preserved work and independent component verification, but it is currently a **source-recovery work in progress**, not a complete buildable distribution of the installed kernel.

## References within the repository

- [Hardware qualification](HARDWARE-SUPPORT.md)
- [Historical upstream patch](../patches/historical-r8-v7.4-rc1.patch)
- [Native24 input subset](../source-overlays/native24-retained-inputs/README.md)
- [Native24 upstream delta](../patches/native24/native24-retained-v7.4-rc1.patch)
- [Guard2 source subset](../source-overlays/guard2-recovered-inputs/README.md)
- [DPM observer](../patches/native24/README.md)
- [Userspace integration](../userspace/README.md)

No private signing keys, personal remote-access setup, proprietary firmware blobs or private raw hardware captures are needed for the source review. Retain original per-file license notices and respect redistribution requirements for any separately supplied dependencies.
