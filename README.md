# AXDrop (ax201-userspace)

**AirDrop between an iPhone and a Windows PC, using the PC's own Wi-Fi card.**

AXDrop runs the Intel Wi-Fi 6 **AX201** from ordinary programs, through a small
user-mode driver and no kernel driver of its own. No extra adapter is needed.

[Türkçe](README.tr.md)

**Status (December 2026): a research project that works on the one PC it was
built on.** It is not a finished product, and there is no ready-made download.

## What it does today

Tried on real hardware with a real iPhone:

| | Tried so far |
|---|---|
| **iPhone → PC** | With the installed app: four photos (up to 4.2 MB) and one piece of text, 14 December 2026 |
| **PC → iPhone** | Once: a generated test picture, sent by a test script with Wi-Fi off, 2 December 2026 |
| **Your Wi-Fi** | The app borrows the card only for AirDrop, then gives it back and Windows reconnects |

In daily use it is meant to go like this: open AirDrop on an iPhone next to the
PC, pick the PC, accept on the PC. The file lands in Downloads; text is also
copied to the clipboard.

## What it cannot do (yet)

* **Run on other Wi-Fi cards.** Intel AX201 (`8086:43F0`) only, tested on one
  machine with Windows 11.
* **Keep you online during a transfer.** The internet pauses for about 20 to 50
  seconds each time.
* **Be relied on.** In one attempt the iPhone never connected; the cause is
  unknown.
* **Send from the app with confidence.** The app can send to an iPhone, but that
  has not been verified with a real phone.
* **Go fast.** About 0.3 to 0.6 MB/s from the iPhone in the runs that were timed
  (2.4 GHz, channel 6).
* **Promise a safe machine.** This is research driver code: a blue screen or a
  freeze is possible.

## Try it

Only if your PC has an AX201 and you accept [the risks](#before-you-run-anything).
You build it yourself and then run the installer: see
[Build and install](#build-and-install). These steps have only been run on the
author's PC.

## How it works

1. A Bluetooth listener notices that a nearby iPhone has opened AirDrop.
2. The app takes the card from Intel's Windows driver and gives it to ours.
3. Our program loads Intel's firmware and runs the card. On top of it run an
   AWDL program (AWDL is the Apple wireless link AirDrop uses) and an AirDrop
   engine.
4. After the transfer the card goes back to Intel's driver and Windows
   reconnects. Saved networks are backed up and restored around the switch.

## What was written here and what is reused

* **Written for this project:** the AX201 user-mode driver, the program that
  boots and runs the card (the boot sequence follows OpenBSD's `iwx` driver), a
  Wi-Fi client, the service that borrows the card, and the installer changes and
  app changes that go with them.
* **From [winawdl](https://github.com/raph559/winawdl):** the approach (register
  proxy plus user-mode DMA) and, under its MIT licence, the window app, the
  Python AirDrop engine, the Bluetooth beacon script and the installer this one
  grew from. All adapted where the AX201 needed it.
* **AWDL program:** winawdl's `awdld`, based on OWL (GPL-3.0). It is not in this
  repository; a script fetches it, applies our patch and builds it.

Details: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## How far each part got

All on the same PC, in 2026.

| Part | Result on hardware | When |
|---|---|---|
| Boot Intel's firmware from a user program and send it commands | Works; every later step relies on it | 1 Dec |
| Listen (Apple's AWDL frames included) and transmit | Works | 1 Dec |
| AirDrop with Wi-Fi off | Received a 2 MB photo and sent a test picture, once each | 1-2 Dec |
| Own Wi-Fi client, open network: join, get an address, Windows browses through it (10 Mbit/s) | Works, one run | 2 Dec |
| Own client and AirDrop together, connection kept | Two photos (2.5 and 1.8 MB), two runs | 11 Dec |
| Own client on a WPA2 phone hotspot: web, 15 Mbit/s | One run; the firmware crashed three times at first, then recovered. AirDrop not tried there | 12 Dec |
| Own client on 5 GHz networks | Does not work yet | |
| Installed app that borrows the card | See [above](#what-it-does-today) | 14 Dec |

The installed app does not use the own Wi-Fi client: borrowing the card leaves
your network to Windows. Networks with a school or company sign-in have not been
tried after a switch.

### Tests that need no hardware

`test\run.ps1` checks the frame, network, WPA2 and sign-in code, and the whole
Wi-Fi link against a simulated access point (298 checks). The AirDrop engine has
86 Python tests (`python -m unittest discover -s airdrop/tests`). All passed on
21 December 2026.

## Before you run anything

* **Blue screens, freezes and data loss are possible.** The card writes into
  physical memory under the control of a user-mode program, with nothing of ours
  fencing it. Save your work. Do not run this on a machine you cannot afford to
  reboot or repair.
* Any administrator process using this driver can aim the card at arbitrary
  physical memory. That is inherent in the design.
* Changing the card's driver makes Windows drop saved Wi-Fi networks. The app
  saves and restores them (29 were kept in the tests); still, keep the passwords
  you cannot lose somewhere else.
* Have another way online in case Wi-Fi does not come back.
* Not handled: a crash of the driver host process itself. Sleep or hibernation
  during a transfer has not been tested.
* Radio use is regulated; know your local rules.

## Build and install

Needs the card above (other chip revisions are refused), 64-bit Windows (tested
on Windows 11 build 26300) and:

* Git and the .NET 10 SDK.
* Visual Studio 2022 Build Tools with the Desktop C++ tools, CMake, the
  Spectre-mitigated libraries, Windows 11 SDK 26100 and the Windows Driver Kit
  build tools component.
* Windows Driver Kit 10.0.26100.

```powershell
winget install --id Microsoft.VisualStudio.2022.BuildTools -e --override "--passive --wait --norestart --add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.VC.CMake.Project --add Microsoft.VisualStudio.Component.VC.Runtimes.x86.x64.Spectre --add Microsoft.VisualStudio.Component.Windows11SDK.26100 --add Component.Microsoft.Windows.DriverKit.BuildTools --includeRecommended"
```

```powershell
winget install --id Microsoft.WindowsWDK.10.0.26100 -e
```

```powershell
winget install --id Microsoft.DotNet.SDK.10 -e
```

In the repository folder, build the AWDL program (downloads about 265 MB,
checked against hashes):

```powershell
powershell -ExecutionPolicy Bypass -File .\build-awdld.ps1
```

Build the driver and the app:

```powershell
powershell -ExecutionPolicy Bypass -File .\make-package.ps1
```

Install (it lists its changes and asks first):

```powershell
& "$env:USERPROFILE\axdrop-dist\AXDrop\install.cmd"
```

On the iPhone, set AirDrop to **Everyone for 10 Minutes**, and keep Bluetooth on
both devices.

### What the installer changes

It copies the app to Program Files; downloads Intel's firmware and checks it;
creates a certificate on your PC, signs the driver, adds the certificate to
**Trusted Root** and **Trusted Publishers** and deletes its private key; grants
**Lock pages in memory** to Administrators (you sign out and in once); adds two
firewall rules for link-local addresses, a task that runs the background service
with administrator rights at sign-in, and a task that gives Wi-Fi back after a
crash; starts the app at sign-in and adds it to the Start Menu. It also asks for .NET Desktop Runtime 10
and Python 3.10 or newer. `uninstall.cmd` takes it off again.

### Poking at the hardware without installing

The research scripts take the card, run one test and give it back. Their output
is in Turkish: `SONUC: BASARILI` means success. Read them before running them
with administrator rights. You grant **Lock pages in memory** to
`Administrators` yourself for these (`secpol.msc` → Local Policies → User Rights
Assignment).

| Script | What it does |
|---|---|
| `fetch-firmware.ps1` | Downloads Intel's firmware (not included here) |
| `build.ps1` | Builds the driver and tools; changes nothing on the system |
| `probe.ps1` | Reads the card's identification registers |
| `boot.ps1` | Boots the firmware and probes three channels |
| `restore.ps1` | Gives the card back to Intel's driver if something went wrong |

## More

[Research notes](docs/research-notes.tr.md) (Turkish) ·
[app plan](docs/app-plan.md) · [Wi-Fi client plan](docs/wifi-client-plan.md) ·
[keeping the connection](docs/always-on-plan.md)

## License

MIT, see [LICENSE](LICENSE). Third-party notices:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

This is an independent project, not affiliated with or endorsed by Apple or
Intel. AirDrop is a trademark of Apple Inc.
