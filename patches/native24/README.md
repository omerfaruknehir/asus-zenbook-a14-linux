# Native24: December 22 DPM dispatcher observer

`20261222-dpm-dispatch-observer.patch` is the original archived source delta affecting `drivers/base/power/main.c`.

- Patch SHA-256: `a1a61e356f61cc71a3f51da7e35f0da44870ad8b3d6b103d54e48c8efe38b880`
- Exact retained V2 `main.c` preimage SHA-256: `fcc83d8fa6be034ab1a6a420da209a4becdb8039d4c8005bcd4417a551e1b1ea`
- Retained original ARM64 object SHA-256: `f180b7ce2967781ae9319e9e55064f99bc2d81bb0a612562d7ce156dbd423fd5`
- Replacement object SHA-256: `8e61e0cc28155f4f84d8f40fcb01c4a97141df9bb9c25de8b8ca7e8eacfbc7ec`
- Reproduced linked kernel GNU build ID: `b6445a14a24f835ff0fa9b6a8cbd30c8251eee7a`
- Running kernel release: `7.4.0-rc1-a14-v60-r12-sec1-native24-usb4-qual` (relinked December 22, 2026; inherited earlier version timestamp).

The original archive confirms the trace-only single-slot replacement. The build was verified on an A14 by matching the actual running GNU build ID, and the earlier platform-only PM-test confirmed dispatcher ordering. This is not proof of deep sleep, rail transitions or general device support. No new hardware writes or power policy are introduced by the observer patch.

This delta requires the exact retained V2 `main.c` preimage and matching kernel configuration, headers and compiler environment. It is not intended to apply directly to the older historical r8 patch or arbitrary upstream source. Recovery of the complete V2 source tree remains pending; do not assume this record makes the installed release reproducible by itself.

Original patch and upstream per-file license notices are preserved. Binaries, signing material, private device captures and local build paths are not included.
