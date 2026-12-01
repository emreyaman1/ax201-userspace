# Plan: a friendly Windows app on top of this

Goal: someone downloads it from GitHub, installs it, and sends or receives
photos, files and text with an iPhone over AirDrop, from one window, without a
command line. The reason for the project: sending a file to the PC through a
chat app is a chore.

## Honest scope of the first release

* **Intel AX201 only** (PCI `8086:43F0`, firmware family QuZ/HR). The app
  detects the card and declines politely on anything else. Other Intel cards
  need their own bring-up work.
* **Wi-Fi is off while AirDrop is on.** The card is taken from Windows. The app
  turns it on and off with one switch and gives Wi-Fi back when it stops. A PC
  with only Wi-Fi has no internet meanwhile.
* **Research-grade driver path**: a user-mode driver signed on the user's PC and
  DMA from user space. Blue screens are unlikely but possible.
* AirDrop's AWDL runs on channel 6 for now, which is slower than 5 GHz.

## Approach

Fork the WPF app of [winawdl](https://github.com/raph559/winawdl) (MIT; drag and
drop, request cards, tray icon, light and dark theme, settings) and replace
its Realtek-specific radio layer with ours. Its AWDL daemon (`awdld`, GPL-3.0)
and AirDrop engine (Python, MIT) are used as they are, as separate programs.

What changes, by file in the app (`src/Radio`):

| File | Change |
|---|---|
| `WifiCard.cs` | hardware id `PCI\VEN_8086&DEV_43F0`; our driver package (`axprobe`) |
| `RadioSupervisor.cs` | our radio program instead of `winawdl_radio`, channel 6; start it before the card is taken so its memory is secured first |
| radio program (this repo, C) | a service mode: waits for the driver, serves the pipe, exits when the AWDL daemon leaves |

What is new outside the app:

* sign the prebuilt driver package on the user's PC with PowerShell
  (`Set-AuthenticodeSignature`), no driver kit needed there
* installer: grants "Lock pages in memory" to Administrators (asks first; needs
  a sign-out), checks for .NET, Python and the VC runtime, downloads Intel's
  firmware with a hash check, adds a startup task that gives Wi-Fi back after a
  crash
* ship `awdld` built from the pinned winawdl revision, with a link to its source
* a "sending text" path: a text becomes a `.txt` file

## Stages

1. **Build the app as it is** (needs the .NET 10 SDK) and run its checks.
2. **Our radio program** in service mode; test it with the pipe client.
3. **Radio layer** adapted; run the whole thing from the app on this PC.
4. **Installer and uninstaller**, firmware download, startup task.
5. **Polish**: names and icon, accept/decline cards, text sending, error
   messages in plain language, a README for non-technical users.
6. Later: 5 GHz channels, speed, other Intel cards.
