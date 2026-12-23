# ASUS Zenbook A14: Linux hardware support

**Status date: 2026-12-23.** Target: ASUS Zenbook A14 **UX3407RA**, Qualcomm Snapdragon X Elite X1E80100, ARM64, native ACPI. Other A14 variants and other Snapdragon laptops are not qualified by these results.

This is a **project-wide hardware status matrix**, not a claim that all implementation files are already in this repository. The reconstructed source and patch trees are being published incrementally. The historical r8 patch, recovered Native1 overlay, Native24 source deltas and experimental candidates are distinct.

## Status meanings

- **Working** — the named function has been observed operating on physical hardware. Broader parity or future compatibility is not implied.
- **Partial** — important functionality works, but an identified capability, regression or reliability test is outstanding.
- **WIP** — implementation or investigation is underway; end-to-end functionality has not been established.
- **Not working** — an actual qualification failed or the required functional interface is missing.
- **Not verified** — insufficient evidence; do not interpret as hardware absence.
- **Enumerated** — a device or interface is present on the live kernel. It is not a functional test.

## Currently observed reference build

The running laptop was read-only identified on 2026-12-23:

- Kernel: `7.4.0-rc1-a14-v60-r12-sec1-native24-usb4-qual`
- GNU build ID: `b6445a14a24f835ff0fa9b6a8cbd30c8251eee7a` — the signed December 22 DPM observer; its inherited December 11 version timestamp is not its true integration date.
- Native ACPI, Secure Boot enabled, 12 online cores, 3 SCMI CPUFreq policies.
- Internal eDP connected at 1920×1200, render node and Adreno devfreq registered, Native A14 ALSA card, RGB and IR camera sensors in the media graph, TPM/TEE/FastRPC ADSP interfaces present, two Type-C ports and two USB4 controller domains.
- Light-sensor service active and reporting availability; Linux IIO device directory is empty because this sensor path uses Qualcomm SSC and libssc.
- Current kernel taint value is nonzero; earlier Native1 boots demonstrated taint zero. Do not claim the current experimental observer is an untainted production release.

Live enumeration is read-only and does not repeat every historical physical test.

## Boot, CPU, memory and storage

| Feature | Status | Evidence and remaining work |
|---|---|---|
| Native ACPI Linux boot | Working | Graphical ARM64 boot through UEFI/GRUB repeatedly demonstrated; current reference boot verified. |
| Signed kernel and Secure Boot | Working | Owner-signed images and signature enforcement tested; Secure Boot enabled on live reference. Keys are not distributed. |
| Fallback boot entries / rollback | Working | Project trials preserve recovery entries and use separate boot identities; installation tooling still being prepared for public use. |
| CPU topology and scheduling | Working | All 12 cores online; three policies observed. |
| CPU frequency scaling | Partial | Native a14-scmi policies range 710.4–3417.6 MHz, ondemand on reference. Validate sustained boost, thermal and low-frequency parity. |
| CPU idle and performance policies | Partial | Native CPUCP/SCMI paths and policy controls tested; full firmware residency, efficiency and sustained-performance parity pending. |
| Platform power profiles | Partial | Power-profiles-daemon active; EC and CPU profile mechanisms exist. Full GNOME/firmware policy parity unresolved. |
| RAM and normal system memory | Working | Native boot and routine system operation demonstrated on the target. No exhaustive memory-stress qualification claimed. |
| Internal NVMe SSD | Working | NVMe controller enumerated and system boots/operates; suspend recovery and comprehensive ASPM/power tests remain separate. |
| SMMU/IOMMU and DMA | Partial | Native context banks and grouped device binding validated; complete device-to-domain coverage and full DMA isolation are not yet certified. |
| RTC clock read/write | Working | RTC revision 3 and later native builds verified; both RTC providers enumerated. Alarm wake is separate below. |

## Graphics, OLED and external displays

| Feature | Status | Evidence and remaining work |
|---|---|---|
| Adreno GPU / MSM DRM | Working | Graphical boot and actual GPU compute/transfer tests passed; live renderD128 and Adreno devfreq present. |
| 3D acceleration / Freedreno | Working | Historically demonstrated native accelerated rendering; application-specific performance qualification remains. |
| GPU frequency and GMU/AOSS/ACD | Partial | Up to 1.25 GHz observed historically; firmware ownership, workload efficiency and low-power parity incomplete. |
| Built-in OLED / eDP | Working | Samsung 1920×1200 OLED; live eDP connector connected. |
| Display brightness | Working | Native a14-oled backlight interface exposed, maximum scale 2047; brightness controls tested. |
| Factory SDR color profile / LUT | Working | Factory ICC-derived SDR LUT applied and matched in previous validation; current color accuracy has not been independently recalibrated. |
| 10-bit color and HDR | Partial | Panel capability and experimental color pipelines identified; end-to-end HDR accuracy, dynamic metadata and tone mapping not certified. |
| Panel self-refresh / PSR | WIP | Display-off and PSR behavior require target verification; not implied by basic eDP output. |
| HDMI external display | Working | HDMI output demonstrated, including 1080p60 and 4K30 tests; reference boot currently has no external display attached. |
| HDMI 4K60 and HDR | Partial | Full mode/bandwidth/color and resume matrix not proven for the external bridge. |
| DDC/CI | Working | AUX I²C and ddcutil brightness/contrast used successfully on external monitor. |
| External display login and resume | Partial | Previous black-screen and green-wipe regressions were fixed in trials; repeat all outputs/refresh rates and suspend modes. |
| USB-C DisplayPort Alt Mode | WIP | Advertised DP SVID and registered display paths are not proof of a successful alt-mode connection; full connector and dock matrix pending. |
| Display rail shutdown / wake ownership | WIP | December 22 observer validated platform PM-test dispatcher order; no hardware OFF/ON receipt or safe deeper rail collapse established. |

## Audio and multimedia

| Feature | Status | Evidence and remaining work |
|---|---|---|
| Integrated ALSA sound card | Working | X1E80100-A14-ACPI card enumerated in current reference; native ASoC path tested historically. |
| Speaker stereo playback | Working | Audible stereo playback demonstrated. Full quality, loudness and standby parity are separate. |
| Internal microphone | Working | Capture demonstrated on earlier native builds; microphone mute and repeated capture/resume qualification still needed. |
| SoundWire / LPASS / ADSP boot | Partial | Native SoundWire and AudioReach graph paths operate; power management, lifecycle and complete DSP parity pending. |
| WSA speaker protection and calibration | Partial | Normal protection and factory calibration records verified historically; sustain behavior, thermal/current feedback and Windows parity unresolved. |
| Speaker dynamics, bass and maximum volume | Partial | Tuning improved playback, but sustained attenuation and Windows loudness/quality parity remain unfinished. Protection is not disabled to fix volume. |
| Speaker EQ and listening profiles | Partial | Profile and EQ support developed; some profile activation and restore paths required fixes; each profile needs audible validation. |
| Audio idle power | WIP | LPASS/WSA/VA runtime suspend and firmware clock-vote release under investigation. |
| Headphone / headset jack | Not verified | Independent physical insert/remove, playback and microphone matrix required. |
| HDMI/DP digital audio | Not verified | External video success does not establish digital audio and resume. |
| Bluetooth audio profiles | Not verified | Bluetooth controller and basic operation do not establish all audio codecs and profiles. |
| Hardware Iris video decode / encode | Not working / WIP | Resource mapping researched; live video nodes are camera VFE nodes, not a verified V4L2 M2M codec. No hardware codec pipeline or AV1 encode/decode claim. |

## Input, EC, battery and thermal management

| Feature | Status | Evidence and remaining work |
|---|---|---|
| Built-in keyboard and touchpad | Working | Native input and everyday operation demonstrated. Full gestures and wake matrix not certified. |
| Keyboard backlight | Working | ASUS backlight LED class registered; levels and prior restore behavior tested. |
| Fn hotkeys and Fn lock | Partial | Several hotkeys and Fn lock mechanisms validated; all keys, mode persistence and edge cases need qualification. |
| Caps Lock indicator | Working | Existing input LED and prior functional tests. |
| Microphone mute LED | Working | Native ASUS micmute LED and prior mute/indicator validation. |
| Camera privacy key / status | Working | Physical privacy transitions and reopen behavior verified in December; see camera limitations below. |
| Fan RPM and manual/auto control | Working | Native EC/hwmon and fan interfaces developed and exercised; separate [EC driver repository](https://github.com/omerfaruknehir/asus-zenbook-a14-ec) documents the interface and protection behavior. |
| Quiet/performance fan curves | Partial | Profile changes and fan policy support exist; full thermal, performance and failure-mode parity unproven. |
| CPU/GPU temperature monitoring | Working | QCOM X1E TSENS live, historical hardware GPU temperature and per-channel readings demonstrated. |
| PMIC/board thermal sensors | Partial | Multiple PMIC temperature nodes registered; historical SPMI revision/access failure on one slot remains a separate issue. |
| Battery state, energy, capacity, rate and cycles | Working | Firmware-first Qualcomm battery telemetry used on real hardware; AC, USB and battery supplies enumerated. |
| Charge limit / battery care | Partial | Earlier charge-limit operation verified; attributes returned ENODATA on a later qualification. Recheck each current controller and full/low-charge corner case. |
| Charger attachment and charge/discharge reporting | Working | Actual USB-C charging and transition telemetry observed; all power contracts and corners not certified. |
| System power telemetry | Partial | Battery energy/rate and some firmware residency counters work; instantaneous per-rail, CPU/GPU/display watts are not established. |
| EC lifecycle and suspend restoration | Partial | Keyboard, fan and EC functions operate; historical GENI I²C and resume failures require regression testing. |

## Connectivity, USB and docks

| Feature | Status | Evidence and remaining work |
|---|---|---|
| Wi-Fi networking | Working | ath12k Wi-Fi driver enumerated; practical network connectivity demonstrated. |
| Wi-Fi 6/7 bands, performance and roaming | Partial | Wi-Fi 7-class driver present; exhaustive channel, 6 GHz, roaming, throughput and AP tests not performed. |
| WLAN runtime power save | WIP | Firmware offload and power-domain ownership investigation; stable low-power state not fully qualified. |
| Bluetooth basic operation / HID | Working | hci0 present and general paired device operation demonstrated. Wake and audio profile testing are separate. |
| Bluetooth controller power management | Partial | HCI, IBS and GENI UART work studied; deep wake and idle retention not fully qualified. |
| USB-A/USB-C USB 2.0 host | Working | USB devices/hubs have enumerated; six xHCI root hubs visible. |
| SuperSpeed USB host | Partial | Current root hubs advertise up to 10 Gbit/s; confirm negotiated external-device speeds, throughput and all connector orientations. |
| USB-C hotplug and external hubs | Partial | Both connectors affected by earlier login reset; later combined-boot login worked. Full powered/unpowered hotplug and repeated resume validation pending. |
| USB storage / card reader | Partial | External USB card reader/hub enumeration observed; complete storage throughput, UASP, power and resume matrix pending. |
| USB-C charging / UCSI | Partial | Both Type-C ports and UCSI power interfaces registered; actual charging works. Full PD contracts, role swap, orientation and accessory tests pending. |
| USB4/Thunderbolt controller | Enumerated / WIP | Two domains registered. December 13 test observed nopcie domains and a USB2 hub; no downstream USB4/TB device transfer established. |
| USB4 PCIe tunneling / eGPU | Not verified | No successful PCIe tunnel or eGPU qualification; controller registration is not support. |
| Dock display, USB and simultaneous charging | WIP | Separate native USB, UCSI and DP work; integrated docking and repeated suspend tests not complete. |

## Cameras and sensors

| Feature | Status | Evidence and remaining work |
|---|---|---|
| RGB camera (OV02C10) | Working | December 5–6 native RGB capture/power fix verified; live sensor and CAMSS graph enumerated. |
| RGB camera pipeline / exposure and frame-rate parity | Partial | Basic native capture validated; complete Windows quality, exposure, mode and reopen parity pending. |
| IR camera (HM1092) | Partial | Native IR path and physical snapshots/indicator checked in December; live IR sensor enumerated. |
| HM1092 1280×720 | WIP | True 720p qualification requested; 560×360 known path must be preserved. No claim of verified native 720p. |
| IR illumination and activity indicator | Partial | Physical light/indicator observed during controlled qualification; comprehensive safe emitter/power/mode lifecycle remains. |
| Camera privacy gating and reopen | Working | Physical block/reopen and camera privacy recovery evidence exists; per-sensor and resume matrix still needed. |
| Camera-backed face authentication and liveness | WIP | An IR image is not proof of secure Windows Hello-style authentication; no validated face-auth product is claimed. |
| Ambient illuminance (VEML3328 via SSC) | Working | December 9 real changing lux readings validated with native libssc and monitor-sensor. Live HasAmbientLight=true. |
| Color temperature / RGB sensor values | Working | Real SSC color stream delivered lux, CCT and chromaticity; CLI and native library tested. |
| Desktop auto-brightness and adaptive color | Partial | Sensor data and proxy accessible; automatic display policy and calibration across conditions need verification. |
| Human presence detection | WIP | Advertised SSC service accepted bounded configuration, but no verified physical presence events during test windows. |
| Advanced face-distance/gaze metadata | WIP | Mode capability query worked; metadata subscription did not produce validated detector events. No raw frames needed or retained. |
| Accelerometer/gyroscope/magnetometer/barometer | Not verified | Prior SSC inventory did not advertise physical UIDs for these features; do not assume the hardware is installed. |
| Generic proximity sensor | Not verified | Human-presence service is distinct from proximity; current proxy HasProximity=false. |

## Security, firmware and AI acceleration

| Feature | Status | Evidence and remaining work |
|---|---|---|
| Qualcomm TPM 2.0 (fTPM/QSEE) | Working | Actual TPM2 capability query passed (revision 1.62 QCOM); live TPM and resource-manager nodes present. |
| Early TPM registration / IMA measurement | Working | December 3 physical early-TPM boot and exact PCR10 replay validated, including two real suspend cycles. Requalify current observer and all future releases. |
| UEFI signature policy and lockdown | Working | Signed native boots, Secure Boot and integrity enforcement verified historically; live Secure Boot enabled. |
| Kernel taint and security-state reporting | Partial | Earlier Native1 boot demonstrated taint zero; current experimental observer reports nonzero taint. Do not inflate host security claims. |
| Qualcomm SCM secure-state query | Partial | Native read-only secure-state query matched OEM value in physical tests; this does not prove every fuse, anti-rollback or tamper property. |
| fwupd / ARM64 HSI reporting | Partial | Native ARM64 assessment and supplemental valid Qualcomm secure-state attribute implemented/tested; full HSI CPU/security coverage remains unfinished. |
| BIOS/UEFI update via Linux | Not verified | No successful Linux capsule flash operation demonstrated for this model; keep OEM recovery paths. |
| TEE/TrustZone secure execution | Enumerated / Partial | /dev/tee0 present and secure transport used by TPM work; full trusted execution/keystore or secure enclave API not validated. |
| FastRPC / ADSP SSC services | Working for sensors | ADSP FastRPC node and SSC color sensor delivery verified. Other DSP RPC workloads and shutdown/power parity require qualification. |
| Hexagon / NPU inference | WIP | No verified accelerator execution pipeline, accelerator device or real NPU inference result. CPU/GPU acceleration is separate. |
| CDSP/AI profiling and secure AI | WIP | Firmware/subsystem and driver/user-space integration investigated; no working benchmark claimed. |

## Sleep, Modern Standby and wake

| Feature | Status | Evidence and remaining work |
|---|---|---|
| s2idle entry and resume | Partial | Real earlier RTC-backed suspend/resume tests passed, but occasional abrupt or short wake failures and later regressions require repeated qualification. |
| Platform PM-test dispatch observation | Working (diagnostic) | December 22 signed observer boot and actual ordered dispatcher trace verified. This intentionally does not enter physical sleep. |
| Deep S0 / Windows Modern Standby equivalence | Not working / WIP | Recent controlled trials did not show positive AOSS/CXSD/DDR deep-residency counters. Earlier APSS observations do not establish deep platform power. |
| Runtime and standby energy | WIP | Firmware counters and battery telemetry available; repeat measured low-power standby without mixing awake time. No qualified Windows-equivalent standby-power claim. |
| RTC alarm wake | Partial | Earlier real TAD/RTC-backed short suspend cycles succeeded; later deeper independent alarm path and wake attribution remain unresolved. RTC clock read/write is distinct. |
| Lid close and lid wake | Partial | Earlier ACPI lid behavior and trials; repeated reliable sleep transitions, lid-only policy and external-display behavior need validation. |
| Power-button and built-in keyboard wake | Partial | Input works awake; historical wake/resume cases require consistent controlled validation. |
| Touchpad wake | Not verified | Ordinary touchpad operation is not a wake-source test. |
| USB mouse / USB keyboard wake | WIP | Native controller and wake routing work; reliable wake on both USB-C ports and USB-A not yet established. |
| Bluetooth mouse/keyboard wake | WIP | Controller/IBS/UART/PDC qualification underway; deep wake not demonstrated reliably. |
| Wake-on-WLAN and network standby | WIP | Wi-Fi firmware and PDC routing experiments; actual WoWLAN wake and connected standby unverified. |
| Dock hotplug / charger wake | WIP | UCSI and PMIC events researched; independent wake attribution and reliable all-port recovery remain. |
| GPU/display resume and retained rail | WIP | Driver ordering observed; safe physical supplier OFF/ON and IRQ-containment ownership still under investigation. |
| Audio and camera suspend/resume | Partial | Prior reopen/playback/capture paths verified; all devices across repeated suspend and deep sleep not established. |

## Reproducibility and source availability

- [Historical upstream-reconciliation patch](../patches/historical-r8-v7.4-rc1.patch) is tested as an archival source delta, with unresolved vendor-payload exclusion. It is not a current binary release.
- [Native24 DPM observer and exact source provenance](../patches/native24/README.md) records the patch associated with the verified running build.
- [Isolated experimental patches](../patches/experimental/README.md) are not deployed functionality.
- The `recovery/native1-verified-source` branch contains exact recovered Native1 source overlay members and their hashes. Later integration source and complete reproducible release build are still being reconciled.
- ASUS/QCOM proprietary firmware redistribution and owner-specific signing material are excluded. Separate public-facing installation, service, dependency and testing documentation is being assembled.

A device not listed or not verified should not be assumed unsupported, absent, or functional. Report the exact model, kernel GNU build ID, feature, reproduction steps and logs stripped of personal information when filing an issue.
