# Retained V2 source and isolated experimental patches

These are source-provenance checkpoints. **The experimental changes were not installed on the laptop and are not a validated release.**

## V2 generic power-domain source

The base Linux commit is `6628e7d4c6b25c8d18f1345e3a20d21829aae7e4` (`v7.4-rc1`). The recovered retained-V2 `drivers/pmdomain/core.c` has SHA-256 `16ee66dc33e9a7ecaeccb72460359dba482b04ea54bd6b31ed92ed2adc3e6486`; its matching `include/linux/pm_domain.h` has SHA-256 `0b7d6af29780136ed1187318aa4259111ea35b027b715d5efc2a11ef97f425d4`.

Apply [the retained-V2 source delta](../native24/retained-v2-genpd-against-upstream.patch) to the specified upstream files first. Patch SHA-256: `eed16e243b82275bafdcf42b5c51bd7f80b607310cae49a2591b290731fb477f`.

## Experimental checked-noirq candidate (December 22)

`experimental-retained-v2-checked-noirq.patch` has SHA-256 `fcc62aad6e6367109cb6efa02f8198e6ec286c1aaf547a05bc67db732f93ac35`. This is applied **after** the retained-V2 source delta, not directly to arbitrary upstream. The patch applied with zero fuzz to the exact retained source; patched `core.c` SHA-256 is `5f68123af34f8760004085711559496d33c356179a05a39660cfd00966d3351b`.

The archived source-level validation carried a successful ARM64 Werror compile, unchanged object export/CRC names, seven native differential-control groups and five deliberate failing controls. The opt-in was dormant; no production caller enabled it. No physical resume or power-domain correctness is established by these tests. The exact source patches preserve original source notices and are unrelated to the trace-only DPM observer confirmed running on the laptop.

A complete current kernel source tree and verified integration sequence are still required to reproduce that kernel.
