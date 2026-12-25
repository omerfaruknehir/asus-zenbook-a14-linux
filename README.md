# ASUS Zenbook A14 — Snapdragon Linux kernel development

Source reconciliation and patch tracking for the UX3407RA (Qualcomm X1E80100), focused on native ACPI platform support.

**Work in progress:** this is a source-recovery and hardware-qualification project, not an installable release. See [source verification](docs/VERIFYING-SOURCE.md) and [contributing](CONTRIBUTING.md) before testing or proposing changes.

## Userspace integration

[Recovered services, helpers, udev rules and configuration](userspace/README.md), with live status, dependencies and original-file checksums. Historical configurations and incomplete dependencies are marked separately.

## Hardware support at a glance

For every component, its status, actual validation evidence and remaining work, see the [hardware support matrix](docs/HARDWARE-SUPPORT.md). This covers the broader native ACPI project and the physical UX3407RA, not a claim that the current public-source reconstruction is a complete driver distribution.

| Area | Status |
|---|---|
| UEFI/GRUB, Secure Boot, CPU, NVMe | Working; full CPU power/performance parity partial |
| Adreno GPU, internal OLED, HDMI, backlight, DDC/CI | Working; HDR, PSR, external resume and Type-C DP partial/WIP |
| Speaker and microphone, EC/input, fan and battery | Working core paths; audio quality, idle power, charge-limit regressions and full EC parity partial |
| Wi-Fi, Bluetooth, USB host and Type-C charging | Basic operation working; low-power, high-speed/dock and wake qualification partial |
| USB4/Thunderbolt | Controllers enumerated; operational USB4/PCIe tunneling not verified |
| RGB/IR cameras, privacy, ambient color/light | RGB and light sensing working, IR partial, 720p and human presence WIP |
| TPM/IMA and Secure Boot | Physically qualified; complete HSI/TEE/firmware-update coverage partial |
| Iris video codec, NPU | Not qualified; substantial WIP |
| s2idle/Modern Standby and wake | Partial; deep platform residency and flexible wake-source parity not established |

Current reference: December 22 DPM observer running on the laptop, identified by GNU build ID rather than its inherited kernel version timestamp.

## Historical source checkpoint (v60-r8)

- Linux upstream tag: `v7.4-rc1`
- Upstream Git commit: `6628e7d4c6b25c8d18f1345e3a20d21829aae7e4`
- Historical A14 integration snapshot: `e404977379d942f69318b50c2d25358ea0063e9a` (November 30, 2026; archival imported history, not an upstream commit).
- `patches/historical-r8-v7.4-rc1.patch` contains the recovered source changes against the genuine upstream tag. Verify its SHA-256 with `sha256sum -c SHA256SUMS`.

The complete original archived patch was independently applied to the upstream tree and reproduced the archived source tree. This distribution candidate leaves the two upstream self-test key fixtures at their original upstream contents and omits `sound/soc/qcom/qdsp6/oem_payload.h` pending redistribution-rights review. Consequently **this candidate alone is not a complete buildable kernel release**. No owner signing keys, vendor firmware binaries, or private device dumps are included.

To inspect the recovered source:

```sh
git clone https://github.com/omerfaruknehir/asus-zenbook-a14-linux.git
(cd asus-zenbook-a14-linux && sha256sum -c SHA256SUMS)
git clone --depth 1 --branch v7.4-rc1 https://github.com/torvalds/linux.git linux-a14
cd linux-a14
git rev-parse HEAD
git apply --check ../asus-zenbook-a14-linux/patches/historical-r8-v7.4-rc1.patch
git apply ../asus-zenbook-a14-linux/patches/historical-r8-v7.4-rc1.patch
```

## Current source status

See the [source reconstruction and reproducibility matrix](docs/SOURCE-STATUS.md) for the exact known provenance, verified deltas and outstanding source gaps.

The [Native24 retained source subset](source-overlays/native24-retained-inputs/README.md) contains 165 byte-verified files from an authenticated build-input archive, including USB4/Thunderbolt, PHY, clock and SoC support. Its [verified upstream delta](patches/native24/native24-retained-v7.4-rc1.patch) contains the 35 changed or added files against v7.4-rc1; it is not a complete latest kernel tree.

The [Guard2 / retained V2 recovery inputs](source-overlays/guard2-recovered-inputs/README.md) contain a further 30 source files from the authenticated later recovery archive, kept separate where versions differ.

The [verified Native1 source overlay branch](https://github.com/omerfaruknehir/asus-zenbook-a14-linux/tree/recovery/native1-verified-source/source-overlays/native1), [Native24 observer patch](patches/native24/README.md), and [separate experimental deltas](patches/experimental/README.md) record later recovery work. Later Native24 source is still being reconciled against original manifests and integration records. This historical checkpoint is **not** the December 22 DPM observer kernel or the latest integrated source. Independent experimental patches must remain separated from hardware-tested releases.

## Licensing

Linux kernel material retains its GPL-2.0-compatible per-file licenses. Original independent A14 userspace helpers and project documentation are MIT-licensed. Copyright in original contributions remains with their respective authors; see [licensing and provenance](LICENSES.md), [GPL-2.0 license](LICENSE), and [MIT license](LICENSES/MIT).

## Related work

The earlier [A14 EC driver fork](https://github.com/omerfaruknehir/asus-zenbook-a14-ec) contains model-gated fan, keyboard and platform support. Preserve original contributor credits and the Linux kernel's per-file licenses when importing code. This repository retains original source notices; no blanket relicensing is asserted.
