# Verify recovered source

This procedure checks published source patches against their specified preimages. It does not establish a complete reproducible build or physical hardware functionality. See [source status](SOURCE-STATUS.md), [hardware qualification](HARDWARE-SUPPORT.md), and [licensing](../LICENSES.md).

## Obtain and verify the source

Run from a directory with sufficient disk space:

```sh
git clone https://github.com/omerfaruknehir/asus-zenbook-a14-linux.git
(cd asus-zenbook-a14-linux && sha256sum -c SHA256SUMS)
git clone --depth 1 --branch v7.4-rc1 https://github.com/torvalds/linux.git linux-a14
cd linux-a14
test "$(git rev-parse HEAD)" = 6628e7d4c6b25c8d18f1345e3a20d21829aae7e4
```

Run each check independently against the untouched upstream checkout. These commands do not modify it; they are not an integration recipe.

```sh
git apply --check ../asus-zenbook-a14-linux/patches/historical-r8-v7.4-rc1.patch
git apply --check ../asus-zenbook-a14-linux/patches/native24/native24-retained-v7.4-rc1.patch
git apply --check ../asus-zenbook-a14-linux/patches/native24/20261222-dpm-dispatch-observer.patch
```

## Observer source verification

In a separate clean checkout at that same commit, verify the original source before applying the observer delta:

```sh
printf '%s\n' 'fcc83d8fa6be034ab1a6a420da209a4becdb8039d4c8005bcd4417a551e1b1ea  drivers/base/power/main.c' | sha256sum -c -
git apply --check ../asus-zenbook-a14-linux/patches/native24/20261222-dpm-dispatch-observer.patch
git apply ../asus-zenbook-a14-linux/patches/native24/20261222-dpm-dispatch-observer.patch
printf '%s\n' 'ea68abe48fa0f15a82608fd079577c3ddb5c901052b9afc858f303950d7a1623  drivers/base/power/main.c' | sha256sum -c -
```

The [observer provenance](../patches/native24/README.md) identifies the previously verified object and running kernel build ID. These source checks alone cannot reproduce the linked kernel.

## Other retained and experimental source

Use another clean checkout for the retained V2 genpd delta and subsequent checked-noirq candidate. The experimental patch requires the exact retained V2 preimage, not arbitrary upstream. Follow the [experimental verification notes](../patches/experimental/README.md). Do not stack unrelated historical and Native24 patches. The candidate was not installed or physically qualified.

The historical distribution omits an unresolved OEM header and preserves upstream selftest fixtures. The latest integrated source remains incomplete, including a missing exact DispCC source. No build, hardware test, signing material or installation is implied by the checksum and patch checks.
