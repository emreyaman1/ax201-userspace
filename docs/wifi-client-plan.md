# Plan: normal Wi-Fi and AirDrop on the same card

Problem: with one Wi-Fi chip, AirDrop (AWDL) and the ordinary Wi-Fi connection
cannot both run while Windows' own driver owns the chip and our driver does not
know the ordinary Wi-Fi. Today the app takes the card from Windows, so Wi-Fi is
off while the radio is on. winawdl documents the same limit ("the card does one
or the other"), and OWL (the open AWDL implementation) does not allow a
connection to an access point at the same time.

The way out that needs no second adapter: make our own driver a Wi-Fi client
too. It connects to the access point itself and gives Windows a virtual network
adapter for the internet, and it shares the radio between that connection and
AWDL.

## What has to be built

1. A **station** in the firmware: the card as a client of the access point
   (PHY context, MAC context of type station, binding, station entry for the
   access point, session protection), following OpenBSD's `iwx` (BSD licence),
   which drives this very firmware.
2. **802.11 management** in user space: scan result parsing, open-system
   authentication, association request/response, deauthentication.
3. **WPA2-PSK** in user space: PBKDF2 for the key, the 4-way handshake, group
   key delivery and rekeying, keys installed in the firmware (CCMP in hardware).
   Later: WPA3 (SAE) and protected management frames.
4. A **data path**: DHCP client, ARP, and a Wintun adapter that carries Windows'
   IP packets to and from the access point. IPv4 first, IPv6 later.
5. **Coexistence** with AWDL: the access point is on its own channel (here:
   2.4 GHz channel 11) and AWDL's social channel is 6 (or 149). One radio can be
   on one channel at a time, so the station tells the access point it is asleep
   (null frame with the power-save bit), visits the AWDL channel while an AirDrop
   exchange is going on, and comes back. Internet stutters during an exchange; it
   does not disconnect.
6. **Integration**: the app's Radio switch becomes "AirDrop on"; the Wi-Fi
   password is read from Windows' saved profile (with the user's consent) or
   typed; reconnect on beacon loss; the Windows driver is given back at exit.

## Stages and what proves each one

| Stage | Proof on the hardware |
|---|---|
| W1 hear the access point (done 2026-12-02) | beacons of the chosen network are parsed: name (not logged), channel, security, rates |
| W2 station comes up (done 2026-12-02) | authentication and association with an open network succeed (status 0) |
| W3 data path (done 2026-12-02) | DHCP lease obtained, gateway answers ARP and ping, all from user space |
| W4 Windows uses it (done 2026-12-02: ping, DNS, HTTPS, 10 Mbit/s download through the Wintun adapter) | Windows browses the internet through the virtual adapter, card given back at exit |
| W5 WPA2-PSK | the same on a WPA2 network |
| W6a channel visit (done 2026-12-02) | leave the access point's channel for 6 and come back: the iPhone's AWDL frames are heard there, the router still answers after 25 s away |
| W6 AWDL beside it (first full transfer 2026-12-11 with the access point on AWDL's channel 6; with a channel change the upload started and was cut by the test script) | an AirDrop transfer while the internet connection stays up |
| W7 product | app integration, reconnect, battery, speed (rate control, aggregation), WPA3 |

The test network used while building is open (no password) on 2.4 GHz channel
11, which makes W2 to W4 possible before any cryptography is written.

## Honest risks

* Firmware commands for the station are not exercised yet: an earlier attempt to
  create a station-type MAC context failed (it was not needed then). The OpenBSD
  code is the reference; expect several rounds on the hardware.
* Time-sharing the radio between two channels (W6) is the hardest part and may
  need firmware time-event or quota support we have not looked at.
* Speed: the first version uses fixed legacy rates (tens of Mbit/s). Rate
  control and aggregation come last.
* While our driver owns the card and the station is not yet reliable, a test run
  has no internet. Every run restores the Windows driver when it ends.
* The card's DMA memory needs one free 2 MB block of physical memory. After a
  PC has been up for a while there may be none (error 1450, seen on 2026-12-02
  before the first station run: nothing was touched, Wi-Fi stayed on); a real
  restart (not Fast Startup) frees one. For a product this is not acceptable:
  the radio program should be started at boot, take its memory then, and wait
  for the app (a start-up task or a service).
* Safety and privacy: the network name, addresses and password are never
  written to logs, commits or documents; test output carries counts only.

## Sources

* OpenBSD `sys/dev/pci/if_iwx.c`, `if_iwxreg.h` (ISC/BSD): firmware command
  sequences and structures (see `THIRD_PARTY_NOTICES.md`).
* IEEE 802.11 and WPA2 (IEEE 802.11i) for frame formats and the handshake.
