# ASUS Zenbook A14 — Snapdragon Linux kernel development

Source reconciliation and patch tracking for the UX3407RA (Qualcomm X1E80100), focused on native ACPI platform support.

## Historical source checkpoint (v60-r8)

- Linux upstream tag: `v7.4-rc1`
- Upstream Git commit: `6628e7d4c6b25c8d18f1345e3a20d21829aae7e4`
- Historical A14 integration snapshot: `e404977379d942f69318b50c2d25358ea0063e9a` (November 30, 2026; archival imported history, not an upstream commit).
- `patches/historical-r8-v7.4-rc1.patch` contains the recovered source changes against the genuine upstream tag. Verify its SHA-256 with `sha256sum -c SHA256SUMS`.

The complete original archived patch was independently applied to the upstream tree and reproduced the archived source tree. This distribution candidate leaves the two upstream self-test key fixtures at their original upstream contents and omits `sound/soc/qcom/qdsp6/oem_payload.h` pending redistribution-rights review. Consequently **this candidate alone is not a complete buildable kernel release**. No owner signing keys, vendor firmware binaries, or private device dumps are included.

To inspect the recovered source:

```sh
git clone --depth 1 --branch v7.4-rc1 https://github.com/torvalds/linux.git linux-a14
cd linux-a14
git rev-parse HEAD
git apply --check ../patches/historical-r8-v7.4-rc1.patch
git apply ../patches/historical-r8-v7.4-rc1.patch
```

## Current source status

Later Native1 and Native24 updates are being reconciled against their original manifests and integration records. This historical checkpoint is **not** the December 22 DPM observer kernel or the latest integrated source. Independent experimental patches must remain separated from hardware-tested releases.

## Related work

The earlier [A14 EC driver fork](https://github.com/omerfaruknehir/asus-zenbook-a14-ec) contains model-gated fan, keyboard and platform support. Preserve original contributor credits and the Linux kernel's per-file licenses when importing code. This repository retains original source notices; no blanket relicensing is asserted.
