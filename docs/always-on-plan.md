# Plan: AirDrop always on, with the Wi-Fi connection kept

Goal (owner, 2026-12-11): after signing in, with nothing opened by hand, the
iPhone finds this PC in AirDrop, sends a photo, and the PC's internet does not
drop while it does. A friendly window in Turkish.

What an iPhone cannot do, and nothing here can change: send a photo by itself
the moment it is taken. The person still picks Share, AirDrop, this PC.

## Parts

| Part | Runs as | What it does |
| --- | --- | --- |
| `fwboot --link` (C) | administrator, started by the service | Holds the card's memory, joins the Wi-Fi network as a station (`src/link.h`), gives Windows a Wintun adapter, serves the pipe to the AWDL daemon, keeps both on one card |
| `blewatch.exe` (C++/WinRT) | child of the service | Listens for the AirDrop Bluetooth advertisement an iPhone sends while its share sheet is open |
| `axdrop.exe --service` (C#) | scheduled task at sign-in, highest privileges | Reads what the person wants, takes the card from Windows, starts the two programs above and `awdld`, watches them, gives the card back when anything is wrong |
| `axdrop.exe` (C#) | the person, at sign-in, in the notification area | The window and the AirDrop engine (`airdrop/engine.py`); writes what is wanted, shows what the service says |

## One card, two jobs

AirDrop's radio link (AWDL) is heard on channel 6.

* **Shared** (the access point is on channel 6): the station stays where it is,
  also hears every frame on the channel and passes AWDL's to the daemon. No
  pause at all. When the network has an access point on channel 6 it is
  preferred, if it is heard well enough.
* **Split** (the access point is elsewhere on 2.4 GHz): the station stays home
  until an iPhone's AirDrop advertisement is heard over Bluetooth. Then it tells
  the access point it is asleep, moves to channel 6 and comes back when the
  exchange has been quiet for a few seconds (four minutes at most). The
  connection stays; traffic waits meanwhile.
* 5 GHz access points are not joined (the one tried drops us after 2 s).

## The service's rule: never leave the PC without Wi-Fi

The card is taken only for a network the station can join (open or WPA2-PSK with
CCMP, on 2.4 GHz), after Windows has said which one it is on. It is given back to
Windows when the station does not get online within a minute, stays offline for
45 s, the radio program ends, or the person turns AirDrop off; then another try
is made later (1, 5, 15 minutes). A crash is covered by the existing task that
gives Wi-Fi back at start-up and sign-in. The driver stops the card's DMA when
its handle closes and when the device leaves the working power state.

## Protocol between the service and `fwboot --link`

One line per message. Commands on stdin: `network`, `connect`, `wake <seconds>`,
`release`, `quit` (end of input is `quit`). Events on stdout start with `@`:

| Event | Meaning |
| --- | --- |
| `@memory ready` | the card's memory is held |
| `@network ok <security> <channel>` | Windows is on a network the station can join (name and key kept inside) |
| `@network none` / `@network unsupported <why>` | no card to take |
| `@state connecting` / `online <channel> <shared\|split>` / `offline <why>` / `failed <why>` / `released` | the link |
| `@visit away` / `@visit home` | split mode only |

Everything else on stdout is the log. No network name, address or key is printed.

## Tests

* `test/wpa_test.c`: the key derivations against values computed independently
  in Python (`test/make_wpa_vectors.py`).
* `test/link_test.c`: the whole link, from scan to DHCP renewal, against a
  simulated access point and a virtual clock.
* `axdrop.exe --check`: the service's decisions with a scripted radio and card.
* On the hardware, once the above pass: `hwtest.ps1`.
