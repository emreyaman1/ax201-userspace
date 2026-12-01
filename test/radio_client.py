"""A small client of the radio pipe, to check the server without winawdl's AWDL
daemon. It counts what arrives, sends a few probe requests through the pipe and
looks at Apple AWDL frames. Prints counts only, never addresses of others.

Run as administrator while `fwboot --serve-install ...` is serving.
"""
import struct
import sys
import time

PIPE = r"\\.\pipe\winawdl-radio"
HELLO, RX, TX, SET_CHANNEL, SET_BSSID_FILTER, SET_ADDRESS = 1, 2, 3, 4, 5, 6
AWDL_BSSID = bytes([0x00, 0x25, 0x00, 0xFF, 0x94, 0x73])
MY_ADDRESS = bytes([0x02, 0x11, 0x22, 0x33, 0x44, 0x55])


def connect(timeout=120):
    deadline = time.time() + timeout
    while True:
        try:
            return open(PIPE, "r+b", buffering=0)
        except OSError as error:
            if time.time() > deadline:
                raise SystemExit("hat acilamadi: %s" % error)
            time.sleep(0.25)


def read_exact(pipe, count):
    data = b""
    while len(data) < count:
        chunk = pipe.read(count - len(data))
        if not chunk:
            raise EOFError
        data += chunk
    return data


def send(pipe, kind, payload=b""):
    pipe.write(struct.pack("<HHI", kind, 0, len(payload)) + payload)


def probe_request(source, seq, channel):
    rates = bytes([1, 4, 0x82, 0x84, 0x8B, 0x96])
    body = bytes([0, 0]) + rates + bytes([3, 1, channel])
    header = struct.pack("<2sH6s6s6sH", b"\x40\x00", 0, b"\xff" * 6, source,
                         b"\xff" * 6, (seq & 0xFFF) << 4)
    radiotap = struct.pack("<BBHI", 0, 0, 8, 0)
    return radiotap + header + body


def tlvs_end_exactly(body):
    """True if the AWDL TLV list (after the 16-byte header) ends at len(body)."""
    at = 16
    while at < len(body):
        if at + 3 > len(body):
            return False
        length = struct.unpack_from("<H", body, at + 1)[0]
        at += 3 + length
        if at > len(body):
            return False
    return at == len(body)


def awdl_checksum(frame):
    """For an AWDL action frame: 'plain' if its TLV list ends with the frame,
    'minus4' if it does so after dropping 4 bytes (a trailing checksum),
    'neither' otherwise; None if it is not an AWDL action frame."""
    body = frame[24:]
    if len(body) < 16 or body[:5] != b"\x7f\x00\x17\xf2\x08":
        return None
    if tlvs_end_exactly(body):
        return "plain"
    if tlvs_end_exactly(body[:-4]):
        return "minus4"
    return "neither"


class Tally:
    def __init__(self):
        self.frames = 0
        self.awdl = 0
        self.tails = {}
        self.to_me = 0
        self.to_me_retried = 0
        self.types = {0: 0, 1: 0, 2: 0}
        self.strongest = -200

    def add(self, payload, mine):
        rt_len = struct.unpack_from("<H", payload, 2)[0]
        dbm = struct.unpack_from("<b", payload, 9)[0]
        frame = payload[rt_len:]
        if len(frame) < 10:
            return
        self.frames += 1
        self.strongest = max(self.strongest, dbm)
        kind = (frame[0] >> 2) & 3
        self.types[kind] = self.types.get(kind, 0) + 1
        if kind == 0 and frame[0] >> 4 == 13:
            verdict = awdl_checksum(frame)
            if verdict is not None:
                self.awdl += 1
                self.tails[verdict] = self.tails.get(verdict, 0) + 1
        if kind != 1 and len(frame) >= 24 and frame[4:10] == mine:
            self.to_me += 1
            if frame[1] & 0x08:
                self.to_me_retried += 1


def listen(pipe, seconds, tally, mine):
    end = time.time() + seconds
    while time.time() < end:
        header = read_exact(pipe, 8)
        kind, _, length = struct.unpack("<HHI", header)
        payload = read_exact(pipe, length)
        if kind == RX:
            tally.add(payload, mine)


def main():
    pipe = connect()
    kind, _, length = struct.unpack("<HHI", read_exact(pipe, 8))
    hello = read_exact(pipe, length)
    version, channel, width = struct.unpack_from("<IBB", hello)
    print("HELLO: surum %d, kanal %d, genislik %d MHz" % (version, channel, width))

    everything = Tally()
    print("--- 8 saniye: her seyi dinle ---")
    listen(pipe, 8, everything, MY_ADDRESS)
    print("duyulan paket %d (yonetim %d, kontrol %d, veri %d), en guclu %d dBm"
          % (everything.frames, everything.types[0], everything.types[1],
             everything.types[2], everything.strongest))
    print("AWDL paketi %d; bicimler: %s" % (everything.awdl,
                                         everything.tails or "-"))
    print("  (plain = sonunda saglama toplami yok, minus4 = son 4 bayt "
          "saglama toplami)")

    print("--- adres degistir, boru uzerinden 20 arama paketi gonder ---")
    send(pipe, SET_ADDRESS, MY_ADDRESS)
    sent = Tally()
    for seq in range(20):
        send(pipe, TX, probe_request(MY_ADDRESS, seq, channel))
        listen(pipe, 0.25, sent, MY_ADDRESS)
    listen(pipe, 1.0, sent, MY_ADDRESS)
    print("bize adresli paket %d, tekrar isaretli %d" % (sent.to_me,
                                                         sent.to_me_retried))

    print("--- AWDL hucre filtresi: 8 saniye ---")
    send(pipe, SET_BSSID_FILTER, AWDL_BSSID)
    filtered = Tally()
    listen(pipe, 8, filtered, MY_ADDRESS)
    print("suzgecten gecen paket %d, AWDL %d, saglama toplami artigi: %s" %
          (filtered.frames, filtered.awdl, filtered.tails or "-"))
    ok = everything.frames > 0 and sent.to_me > 0
    print("SONUC: %s" % ("BASARILI" if ok else "BASARISIZ"))
    return 0 if ok else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (EOFError, OSError) as error:
        print("hat koptu: %s" % error)
        sys.exit(2)
