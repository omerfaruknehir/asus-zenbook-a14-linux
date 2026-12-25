# Licensing, copyright and provenance

Copyright © 2026 Ömer Faruk Nehir in his original copyrightable contributions to the ASUS Zenbook A14 Linux project. The original copyright holders retain copyright in upstream and third-party code. Licensing, distribution and future upstream submission do not transfer the maintainer's copyright.

This repository contains differently licensed materials. The root [LICENSE](LICENSE) is the GNU General Public License, version 2, for the Linux-derived kernel material; it does not override the individual file notices or the separate licenses described below.

## Linux kernel material

Kernel source overlays and patch sets retain the licenses, exceptions, copyright notices and per-file SPDX identifiers of the corresponding Linux source. The Linux kernel as a whole is licensed under GPL-2.0-only, with the syscall exception applicable to the UAPI boundary. Original modifications to existing kernel files are offered under the applicable existing file licenses; newly authored kernel code without a different explicit compatible notice is GPL-2.0-only. The maintainer grants these rights for his own contributions, not for unrelated third-party material.

- `patches/**/*.patch` and kernel source files in `source-overlays/`, including the historical Native1 recovery branch: the relevant original kernel file licenses and exceptions.
- [Upstream COPYING](COPYING), [GPL-2.0 text](LICENSES/preferred/GPL-2.0), [Linux syscall exception](LICENSES/exceptions/Linux-syscall-note), and [upstream license rules](Documentation/process/license-rules.rst) are preserved from Linux v7.4-rc1.

Keep existing SPDX notices intact. The archived source and patch checksums are not modified by this licensing clarification.

## Original independent utilities and documentation

The maintainer's independently authored copyrightable material in the following scope is available under the [MIT License](LICENSES/MIT), SPDX identifier `MIT`:

- A14-specific standalone userspace helpers, services and local configuration in `userspace/rootfs/`.
- Project-authored documentation in `README.md`, `CONTRIBUTING.md`, `LICENSES.md`, `docs/`, `userspace/README.md`, `userspace/libssc-a14-color/README.md`, and the project-authored README files in `patches/` and `source-overlays/`.

This MIT grant applies only to the maintainer's original independent work, not to copied or adapted third-party portions, upstream documentation, kernel source, kernel patches, or the libssc code and patches. Preserve any existing notices. License scope is recorded here so that original recovered file bytes and published provenance hashes remain valid.

## Separate third-party material

The libssc color-source changes retain their original AGPL/GPL notices; see [libssc provenance](userspace/libssc-a14-color/README.md). Third-party firmware, the unresolved OEM payload header, private signing material and personal service configurations are excluded. Unidentified third-party portions are not relicensed by this document.

This repository is a work in progress. Publication of recovered source does not establish complete build reproducibility or expand rights to third-party material. See [source status](docs/SOURCE-STATUS.md).
