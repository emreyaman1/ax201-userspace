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
| 3 | Send commands to the firmware and read its replies | Works |
| 4 | Receive 802.11 frames in monitor mode, including Apple's AWDL frames | Works |
| 5 | Transmit frames (probe requests, answered by access points) | Works |
| 5b | Acknowledge received frames | Not started |
| 6a | AWDL: join an iPhone's AWDL network through winawdl's daemon | Works (no data transfer yet) |
| 6b | Virtual adapter, AirDrop layer: receive a photo from an iPhone | Works (one photo, one run) |
| 6c | Send a picture to an iPhone (Bluetooth wake-up, accept on the phone) | Works (one picture, one run) |
| 6d | 5 GHz channels, speed, a friendlier front end | Not started |

Receiving and sending work once each; speed and ease of use are open.
[Owly](https://github.com/t4t5/owly) reports that on Linux the AX201 can do
AWDL only with Wi-Fi taken down, and slowly.

### Keeping Wi-Fi on while using AirDrop (work in progress)

With one Wi-Fi chip, AirDrop and the ordinary Wi-Fi connection exclude each
other as long as Windows' driver owns the chip. The way out chosen here: make
this driver a Wi-Fi client too (plan: [docs/wifi-client-plan.md](docs/wifi-client-plan.md)).

| Stage | What | State |
|---|---|---|
| W1-W3 | The card joins an **open** network as an ordinary Wi-Fi client, gets an address (DHCP) and pings the router, without Windows' driver | Works (one run) |
| W6a | While connected, leave the access point's channel for AWDL's (6) and come back: the iPhone's AWDL frames are heard, the connection survives 25 s away | Works (one run) |
| W4 | Windows reaches the internet through the card's own connection (a Wintun adapter): ping, DNS, HTTPS, 8 MB in 6 s | Works (one run) |
| W6b | AirDrop and the connection together (shared hardware address, channel scheduler) | A 2.5 MB photo received while the card stayed a Wi-Fi client (one run, access point on channel 6); the run with a channel change was cut short by the test script |
| W5 | WPA2 networks | Not started |
| W7 | Speed (HT rates), reconnects, DHCP renewal, start-up memory service, app integration | Not started |

`app/` holds the window application (a fork of winawdl's, MIT) and `installer/`
its installer; they are not yet connected to the Wi-Fi client.

Tested on **one** machine, one successful run per step: Intel AX201
`8086:43F0` (subsystem `8086:0074`, `HW_REV 0x351`, `RF_ID 0x0010a100`), 64-bit
Windows 11 build 26300 with memory integrity on, 2026-12-01.

Step 5, first run: five probe requests on each of channels 1, 6 and 11 from a
made-up locally administered address.

```text
Gonderme kuyrugu 1 acildi (baslangic 0)
--- kanal 1: 5 arama paketi gonderiliyor ---
  firmware: 5 gonderildi, 0 hata, 0 cevapsiz (son durum 0x01)
  duyulan paket: 1, BIZE gelen cevap: 1
--- kanal 6: ...  BIZE gelen cevap: 1
--- kanal 11: ... BIZE gelen cevap: 9
Toplam: 15 paket gonderildi, bize 11 cevap geldi
SONUC: BASARILI
```

(All 15 frames were reported sent; 11 probe responses came back addressed to
us. Nothing acknowledges them yet, so some are probably retransmissions.)
Beacons are still hardly ever counted, which is unexplained.

Step 4, first run: 15 seconds on channel 6 with an iPhone showing the AirDrop
share sheet next to the PC.

```text
Duyulan paket: 3116 (bozuk: 179)
  yonetim 262 (ag duyurusu 1, arama 48, eylem 207), kontrol 2211, veri 643
  farkli gonderici: 13, en guclu sinyal: -21 dBm, kanal: 6
  Apple AWDL paketi: 205
```

(heard: 3116 frames, 179 damaged; 262 management of which 1 beacon, 48 probe
and 207 action frames; 2211 control; 643 data; 13 senders; 205 AWDL.) Only
counts are printed, never network names or addresses. Why only one beacon was
counted has not been looked into.

Output of a run through step 3, shortened (messages are in Turkish):

```text
Firmware: release/core74::3cda2a2c (LMAC 14, UMAC 15, sayfalama 20, phy 0x00330018)
HW_REV 0x00000351 -> 0x354, RF_ID 0x0010a100
52 ms: alim tamponlari bildiriliyor (ALIVE kesmesi geldi)
127 ms: ALIVE mesaji, durum 0xcafe
143 ms: INIT_EXTENDED_CFG cevaplandi (4 bayt)
144 ms: NVM_ACCESS_COMPLETE cevaplandi (0 bayt)
219 ms: INIT_COMPLETE geldi
235 ms: NVM_GET_INFO cevaplandi (468 bayt)
Kart bilgisi: NVM surumu 0x1230, verici anten maskesi 0x3, alici anten maskesi 0x3
Destek: 2.4GHz var, 5GHz var, 802.11n var, ac var, ax var
DMA durdu: evet
SONUC: BASARILI
```

## How it works

* `src/driver.c`: a small UMDF 2 (user-mode) driver bound to the card in place
  of Intel's. It maps the card's register window and forwards register reads and
  writes. When the controlling program's handle closes, also because it crashed,
  the driver stops the card's DMA and resets it.
* DMA memory is allocated by the program itself: one locked 2 MiB block
  (`AllocateUserPhysicalPages2`) for everything that must be physically
  contiguous, and one ordinary locked page per receive buffer.
* `src/fwboot.c`: takes that memory, has the driver installed, builds the boot
  "context information", hands the firmware sections to the card, waits for
  ALIVE and then sends commands through command queue 0.
* `src/listen.h`, `src/radio.h`: tune to a channel, add a listener interface and
  count the frames received.
* `src/transmit.h`: add a transmit queue and send probe requests.

A free 2 MiB block is not always there on a machine that has been up for a long
time. `fwboot` waits up to a minute and gives up before touching Wi-Fi.
Restarting Windows (not "Shut down" with Fast Startup) is the likely cure.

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

Steps 2 to 5: boot the firmware, send commands, then probe three channels and
count what comes back. Radio use is regulated; know your local rules.

```powershell
powershell -ExecutionPolicy Bypass -File .\boot.ps1
```

Give the card back to Intel's driver if something went wrong:

```powershell
powershell -ExecutionPolicy Bypass -File .\restore.ps1
```

`fwboot.exe <firmware> --dry` builds the boot memory in ordinary memory and
`--memory` (elevated) in the real locked memory, both without touching hardware.
`fwinfo.exe <firmware>` lists the firmware sections.

## License

MIT, see [LICENSE](LICENSE). Third-party notices:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This is an independent project, not affiliated with or endorsed by Apple or
Intel. AirDrop is a trademark of Apple Inc.
