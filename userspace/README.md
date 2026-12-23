# A14 userspace integration

Snapshot from the physical UX3407RA running Native24, 2026-12-23. These are recovered A14-specific files, not an installer. The `rootfs/` layout preserves their original paths; the listed SHA-256 values refer to the exact installed text. Distro-supplied units are not copied. Source availability is distinct from runtime qualification.

| Integration | Status and dependencies |
|---|---|
| Fn Lock persistence | Service running/enabled; Python helper and kernel-specific drop-ins included. Requires the A14 kernel's acknowledged Fn Lock sysfs interface and a writable state directory. |
| Fan profile/OS power mode synchronization | Service running/enabled; Python helper included. Requires ASUS fan profile sysfs and power-profiles-daemon. Does not change fan curves directly. |
| SSC Hexagon RPC | Path and daemon running/enabled; path unit recovered. Daemon unit and complete userspace dependency chain not yet recovered; not independently installable. |
| Ambient light via SSC | iio-sensor-proxy running; AF_QIPCRTR drop-in included. A second drop-in is not yet recovered. The [libssc ambient-light/color patch set](libssc-a14-color/README.md) is recovered; standard package alone is insufficient for this configuration. |
| Proximity via SSC | Experimental udev rule included; live HasProximity=false. Not working as a desktop proximity sensor. |
| IR camera CCI runtime PM | Device-specific udev rule recovered. Current camera privacy and full mode qualification are tracked separately. |
| RTC alarm backend | Kernel-version-gated module-load rules recovered for Native1/22/23/24 and earlier r12. Depends on the corresponding kernel modules. |
| Keyboard backlight key | udev key mapping recovered. |
| Fan cycle and fine keyboard control | Historical module-load configs recovered. Module availability and operational behavior must be confirmed against the matching kernel. |
| Bluetooth wake | Historical Native1 helper and modprobe config recovered; matching module is not bundled in this snapshot. Do not install on another kernel as a wake fix. |
| RTC v4 module selection | Historical blacklist recovered; do not apply generically. |
| Suspend and lid handling | Local s2idle, console-suspend and lid-policy configurations recovered. These settings do not establish successful low-power sleep. |

## Installation considerations

There is deliberately no bulk installer. Inspect the hardware support matrix and match each configuration to its kernel and userspace prerequisites before adopting it. Do not copy the entire rootfs overlay: it includes historical experiments and incomplete components. Installed unit state was read from systemd; no service was restarted or reconfigured for this snapshot.

## Omitted and pending

- Personal remote access and diagnostic transport services, authentication data, signing material, and machine-specific ownership rules are excluded.
- Two udev rules contained machine-specific user ownership; general-purpose replacements need separate review.
- `a14-ssc-hexagonrpcd.service`, `90-a14-ssc.conf` and `90-a14-x1e-deep.conf` were not readable in the unprivileged inventory; no substitute has been invented.
- Old inactive camera, audio, suspend, power and CPU tuning trial units are not promoted to supported services; their source recovery and qualification remain separate.
- Modified sensor-proxy and fwupd integration, complete libssc source packaging, and other userspace components are not yet complete in the repository.

## Source manifest

| Installed path | Mode | SHA-256 |
|---|---|---|
| `/etc/systemd/system/a14-74-fnlock.service` | `0o644` | `656c6a57b23c7a4bbb666377d2391dda263aaba9287616089eafb8597a2437ec` |
| `/etc/systemd/system/a14-74-fnlock.service.d/20-native1.conf` | `0o644` | `535f8cca6e067d3640a00c2fe51e5905792c5fb4e7920b628be3cf32b84ea31b` |
| `/etc/systemd/system/a14-74-fnlock.service.d/30-native17.conf` | `0o644` | `02f989964c1c3ad9ed7dcc20de12beb07c709b582743b8a9e66a2497e3b1e1e4` |
| `/etc/systemd/system/a14-74-fnlock.service.d/40-native18.conf` | `0o644` | `e110d032f023164d9d509627442bf428a59be93389f62728bfa53d0479c33c2a` |
| `/etc/systemd/system/a14-74-fnlock.service.d/50-native19.conf` | `0o644` | `9935c95f88442bc48db24666b29e5130ed9c2000676de87ba6b4e10149225963` |
| `/etc/systemd/system/a14-74-fnlock.service.d/60-native20.conf` | `0o644` | `ea9ae3a6b779c11c52a65ddae9abfc27d0da7bf03672826c033732b0da01a5c5` |
| `/etc/systemd/system/a14-74-fnlock.service.d/70-native21.conf` | `0o644` | `40d981b267f415ad977b6ddad24c59f218ed20f8abb197a37da3d99a82024983` |
| `/etc/systemd/system/a14-74-fnlock.service.d/80-native22.conf` | `0o644` | `864cdf332d1ecc90ebb395330e5c16b8aead92c1c19588f6655d9ac8b911343c` |
| `/etc/systemd/system/a14-74-fnlock.service.d/80-native23.conf` | `0o644` | `d846c81381a97cb5203a7d02e28c9e89d1097b224f102576220d791ec9d610d4` |
| `/etc/systemd/system/a14-74-fnlock.service.d/81-native24.conf` | `0o644` | `75aa3bf13c2ce81b381c2144db4ad0a7ed9af814fbbae728aee91caaa64a4ec4` |
| `/etc/systemd/system/a14-fan-profile-sync.service` | `0o644` | `f03c56869890689acf4e99313604c9f914a5a2fb89a627325e14ac913b92ed93` |
| `/etc/systemd/system/a14-ssc-hexagonrpcd.path` | `0o644` | `8bfb88512e399c389c35dc33ebc691ea4d0ffb5c260482181e1750d379f66891` |
| `/etc/systemd/system/iio-sensor-proxy.service.d/61-a14-ssc.conf` | `0o644` | `4856c9ecf371140d3789a70d73720e19002a67a371019f44932396baa4fc4f16` |
| `/etc/udev/rules.d/61-asus-a14-ssc-proximity.rules` | `0o644` | `04a90de51cc25f0dd75ed6314e752fe1fd5a2d6168f9f030f4f58f05be77c22c` |
| `/etc/udev/rules.d/70-a14-ir-cci-runtime-pm.rules` | `0o644` | `ae390081d0d53f724d80e7ddbeab2a10ecb5c8a1f2443ff4537606aaf6412f46` |
| `/etc/udev/rules.d/85-a14-r12-sec1-native1-rtc.rules` | `0o644` | `ee20b401a514f3736954778b1c47c1bf61f6e1798ca4f8431a32d1edab69f820` |
| `/etc/udev/rules.d/85-a14-r12-sec1-native22-rtc.rules` | `0o644` | `f5b75243b10e63a8ff460fa0184579ec2fa0e179abf404419d8b1a843bc3ef2d` |
| `/etc/udev/rules.d/85-a14-r12-sec1-native23-rtc.rules` | `0o644` | `8cde164f5904e356f4c7f340aa3c6b2d19182e4c4adfd76f32cb7a9159f8a6b2` |
| `/etc/udev/rules.d/85-a14-r12-sec1-native24-rtc.rules` | `0o644` | `fa976c3edbdf7e6719957190f0eadc4041a8f1f1a58903ca708a8ffdd197b2fe` |
| `/etc/udev/rules.d/85-a14-r12-sec1-rtc.rules` | `0o644` | `0025de19051fe59e6cf1e0c880a4b8360f169275fe81fcf4f7b207f506e16bbc` |
| `/etc/udev/rules.d/91-a14-backlight-toggle.rules` | `0o644` | `af38b78c536742abbd1785b4af9846074e0de68bc5366f17dcadce26e289027c` |
| `/etc/modules-load.d/a14-fan-cycle.conf` | `0o644` | `e2239a44e2879e7b35b48fd86996ac0d8bb8a1937c3c339c3fc62530f8778707` |
| `/etc/modules-load.d/a14-kbd-fine.conf` | `0o644` | `3b854053eaebe2efc607c222984eab9b740ba113d74ee74c25bdd40a7a1fd6ad` |
| `/etc/modprobe.d/98-a14-bluetooth-wake.conf` | `0o644` | `4996425dde504d91cc651dfc8f65feca37ea05c9e3cb8acb68e71dccf1a73d18` |
| `/etc/modprobe.d/a14-rtc-v4.conf` | `0o644` | `2957241c8f5b49d75298f495ef91288ddff28ce00c7c747794557204c984c291` |
| `/etc/tmpfiles.d/a14-console-suspend.conf` | `0o644` | `8720359bb1018ac3b6398c75d13bec9783c6791e73bf1c6928d4418554e5500e` |
| `/etc/systemd/sleep.conf.d/99-a14-v13-s2idle.conf` | `0o644` | `b5b18dc595dcc326273c43d5d2c50b58a285c72a0206f87828fb08704bbf2230` |
| `/etc/systemd/logind.conf.d/99-a14-lid-suspend.conf` | `0o644` | `07e33084be7417b99ee3435cea3500d76114a782e4e78da8407cb66dcfb9ed3d` |
| `/usr/local/libexec/a14-74-fnlock.py` | `0o644` | `723aba8125c474957b8256084e095edfddc8eced96fcd7f661a7c585cc72595e` |
| `/usr/libexec/a14-fan-profile-sync` | `0o755` | `cd1d935417a146f9ca20f239cab2a534ee519373bdf8b5b923dc74d01eaefd2d` |
| `/usr/libexec/a14-bluetooth-wake` | `0o755` | `5cba4083740a8393587a73c98a2c2ccb345aa784d14522fb737327ab99dda190` |
