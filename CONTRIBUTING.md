# Contributing

The native ACPI project targets the ASUS UX3407RA (Qualcomm X1E80100). Check the [hardware support matrix](docs/HARDWARE-SUPPORT.md) and [source status](docs/SOURCE-STATUS.md) before opening an issue. The separate [EC/DKMS project](https://github.com/omerfaruknehir/asus-zenbook-a14-ec) covers standalone EC drivers.

## Reports

Include:
- Exact laptop model, BIOS/firmware version and Linux distribution.
- Kernel release, source commit or patch identity, and GNU build ID (if available).
- Expected behavior, observed behavior, reproducible steps, and whether the issue also occurs with a known-good kernel.
- Relevant, redacted kernel logs and device information, including whether the symptom occurs on AC or battery and with which peripherals.

Remove personal identifiers, credentials, signing material and machine-specific private data before sharing logs. Do not upload proprietary firmware or other material without redistribution rights.

## Changes

Use a focused patch or pull request against an identified baseline. Explain the mechanism, dependencies, potential regressions and how to revert it. Preserve the original license notices and attribution; see [licensing](LICENSES.md). Distinguish source verification, compilation, module loading, device binding, and actual hardware functionality. State which checks were performed and which remain untested.

The currently published source is incomplete. Do not install the patch collection as a complete kernel or enable recovered services in bulk. See [source verification](docs/VERIFYING-SOURCE.md).

## Upstream submission

Kernel contributions intended for mainline Linux must preserve existing per-file copyright and compatible licensing. Use a suitable SPDX identifier for genuinely new source, typically `GPL-2.0-only`. Prepare focused patches against the relevant current upstream baseline; use the kernel's checkpatch and maintainer discovery tools. Each human contributor must review the [Developer's Certificate of Origin](https://docs.kernel.org/process/submitting-patches.html#sign-your-work-the-developer-s-certificate-of-origin) and add their own valid sign-off when they are ready to submit. This does not transfer copyright. Do not invent sign-offs or present recovered code as original work. Follow the [Linux kernel contribution guidance](https://docs.kernel.org/process/submitting-patches.html) and [licensing rules](https://docs.kernel.org/process/license-rules.html).
