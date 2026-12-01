# ax201-userspace

Driving the Intel Wi-Fi 6 **AX201** from an ordinary Windows program, without a
kernel driver of our own.

The long-term goal is AirDrop-compatible file transfer between an iPhone and a
Windows PC using the built-in card. **Nothing here transfers files yet.** This
is early research code.

[Türkçe açıklama](README.tr.md)

## Status

| Step | What | State |
|---|---|---|
| 1 | Read the card's identification registers | Works |
| 2 | DMA memory from user mode; boot Intel's firmware and get its ALIVE message | Works |
| 3 | Receive 802.11 frames in monitor mode | Not started |
| 4 | Transmit frames and acknowledge | Not started |
| 5 | AWDL and AirDrop | Not started |

It may turn out that steps 3 to 5 cannot be made to work on this card.
[Owly](https://github.com/t4t5/owly) reports that on Linux the AX201 can do
AWDL only with Wi-Fi taken down, and slowly.

Tested on **one** machine, once per step: Intel AX201 `8086:43F0` (subsystem
`8086:0074`, `HW_REV 0x351`, `RF_ID 0x0010a100`), 64-bit Windows 11 build
26300 with memory integrity on, 2026-12-01.

Output of the first firmware boot (messages are in Turkish):

```text
Firmware: release/core74::3cda2a2c (LMAC 14, UMAC 15, sayfalama 20, phy 0x00330018)
HW_REV 0x00000351 -> 0x354, RF_ID 0x0010a100
66 ms: alim tamponlari bildiriliyor (ALIVE kesmesi geldi)
  mesaj: tampon 0, kod 0x01, grup 0x00, 152 bayt
  mesaj: tampon 0, kod 0xb1, grup 0x00, 28 bayt
112 ms: ALIVE mesaji, durum 0xcafe
DMA durdu: evet
SONUC: BASARILI
```

## How it works

* `src/driver.c`: a small UMDF 2 (user-mode) driver bound to the card in place
  of Intel's. It maps the card's register window and forwards register reads and
  writes. When the controlling program's handle closes, also because it crashed,
  the driver stops the card's DMA and resets it.
* DMA memory is allocated by the program itself with
  `AllocateUserPhysicalPages2` (locked 2 MiB blocks with known physical
  addresses).
* `src/fwboot.c`: builds the boot "context information", hands the firmware
  sections to the card and waits for ALIVE.

The idea of a register proxy plus user-mode DMA comes from
[winawdl](https://github.com/raph559/winawdl), which does AirDrop on a Realtek
card. The Intel boot sequence follows OpenBSD's `iwx` driver.

## Read this before running anything

* **Blue screens, freezes and data loss are possible.** The card writes into
  physical memory under the control of a user-mode program, with nothing of ours
  fencing it. Save your work. Do not run this on a machine you cannot afford to
  reboot or repair.
* Any administrator process using this driver can aim the card at arbitrary
  physical memory. That is inherent in the design.
* Wi-Fi is **off** while a test runs (under a minute in the runs so far). Have
  another way online in case it does not come back.
* Not handled: a crash of the driver host process itself, and sleep or
  hibernation during a test.

### What changes on your system

* You grant **Lock pages in memory** to the `Administrators` group yourself
  (`secpol.msc` → Local Policies → User Rights Assignment), then sign in again.
  Remove it the same way when you are done.
* During a test, `probe.ps1` creates a self-signed certificate, adds it to the
  machine's **Trusted Root** and **Trusted Publishers** stores, signs the driver,
  deletes the private key, installs the driver, runs the test, then removes the
  driver and the certificate and gives the card back to Intel's driver.
* If a test is interrupted, run `restore.ps1`. It is safe to run repeatedly.

Read the scripts before running them with administrator rights.

## Requirements

* The card above. The loader refuses other chip revisions.
* Visual Studio 2022 Build Tools with: Desktop C++ tools, CMake, the
  Spectre-mitigated libraries, Windows 11 SDK 26100 and the Windows Driver Kit
  build tools component.
* Windows Driver Kit 10.0.26100.

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--passive --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.CMake.Project --add Microsoft.VisualStudio.Component.VC.Runtimes.x86.x64.Spectre --add Microsoft.VisualStudio.Component.Windows11SDK.26100 --add Component.Microsoft.Windows.DriverKit.BuildTools --includeRecommended"
```

```powershell
winget install --id Microsoft.WindowsWDK.10.0.26100 -e
```

## Running

Script output is in Turkish. `SONUC: BASARILI` means success and
`SONUC: BASARISIZ` failure; answer `E` to continue.

Download Intel's firmware (not included here):

```powershell
powershell -ExecutionPolicy Bypass -File .\fetch-firmware.ps1
```

Build (changes nothing on the system; output goes to
`%USERPROFILE%\axprobe-build`):

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
```

Memory test (elevated, touches no hardware):

```powershell
powershell -ExecutionPolicy Bypass -File .\memtest.ps1
```

Step 1, read registers:

```powershell
powershell -ExecutionPolicy Bypass -File .\probe.ps1
```

Step 2, boot the firmware:

```powershell
powershell -ExecutionPolicy Bypass -File .\boot.ps1
```

Give the card back to Intel's driver if something went wrong:

```powershell
powershell -ExecutionPolicy Bypass -File .\restore.ps1
```

`fwboot.exe <firmware> --dry` builds the boot memory without touching hardware,
and `fwinfo.exe <firmware>` lists the firmware sections.

## License

MIT, see [LICENSE](LICENSE). Third-party notices:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This is an independent project, not affiliated with or endorsed by Apple or
Intel. AirDrop is a trademark of Apple Inc.
