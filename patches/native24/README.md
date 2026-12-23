# Native24: December 22 DPM dispatcher observer

`20261222-dpm-dispatch-observer.patch` is the original archived source delta affecting `drivers/base/power/main.c`.

- Patch SHA-256: `a1a61e356f61cc71a3f51da7e35f0da44870ad8b3d6b103d54e48c8efe38b880`
- Exact retained V2 `main.c` preimage SHA-256: `fcc83d8fa6be034ab1a6a420da209a4becdb8039d4c8005bcd4417a551e1b1ea`
- Retained original ARM64 object SHA-256: `f180b7ce2967781ae9319e9e55064f99bc2d81bb0a612562d7ce156dbd423fd5`
- Replacement object SHA-256: `8e61e0cc28155f4f84d8f40fcb01c4a97141df9bb9c25de8b8ca7e8eacfbc7ec`
- Reproduced linked kernel GNU build ID: `b6445a14a24f835ff0fa9b6a8cbd30c8251eee7a`
- Running kernel release: `7.4.0-rc1-a14-v60-r12-sec1-native24-usb4-qual` (relinked December 22, 2026; inherited earlier version timestamp).

The original archive confirms the trace-only single-slot replacement. The build was verified on an A14 by matching the actual running GNU build ID, and the earlier platform-only PM-test confirmed dispatcher ordering. This is not proof of deep sleep, rail transitions or general device support. No new hardware writes or power policy are introduced by the observer patch.

The exact retained V2 `main.c` preimage has now been recovered: it is byte-for-byte identical to [Linux v7.4-rc1, commit 6628e7d4c6b25c8d18f1345e3a20d21829aae7e4](https://github.com/torvalds/linux/blob/6628e7d4c6b25c8d18f1345e3a20d21829aae7e4/drivers/base/power/main.c). Independently verified SHA-256 matches the archived preimage. On December 23, `git apply --check` and `git apply` succeeded against that exact file. The resulting 65,810-byte source has SHA-256 `ea68abe48fa0f15a82608fd079577c3ddb5c901052b9afc858f303950d7a1623`.

Matching configuration, headers and compiler environment are still necessary to reproduce the kernel objects. The complete integrated V2 source tree remains pending; this record does not by itself establish reproducibility of the entire installed release.

Original patch and upstream per-file license notices are preserved. Binaries, signing material, private device captures and local build paths are not included.
