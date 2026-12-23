# Native24 retained build-input source subset

This source snapshot was recovered from a checksum-authenticated December 15 project build-input archive. It contains 165 exact source files from the archived Native24 input tree: Thunderbolt/USB4, Qualcomm PHYs, clocks, SoC support and headers. The source archive SHA-256 is recorded in [SOURCE-MANIFEST.json](SOURCE-MANIFEST.json). Every included file was compared against its archived SHA-256 and independently matched to the repository Git blob identity.

The original archive contains 168 source files; three diagnostic files are separated pending further review. The original project archive remains unchanged. Unmodified upstream code may be present along with A14 changes. Per-file SPDX licenses are retained.

**This is not a complete kernel tree, not an upstream patch series, and not a proof of exact integrated December 22 source.** The archive did not contain the exact retained DPM dispatcher preimage. The [observer patch](../../patches/native24/README.md) and [hardware qualification matrix](../../docs/HARDWARE-SUPPORT.md) are separate records. Do not replace a running kernel with a build derived solely from this subset. The native USB4 controllers were enumerated; successful USB4/PCIe tunneling was not established.

Upstream comparison, integration of later compiled objects, full source reconstruction and build validation remain outstanding. The source here is recovered for inspection and reconciliation only.
