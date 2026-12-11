"""Computes the known answers test\\wpa_test.c checks src\\wpa.h against, with
implementations that share nothing with it: hashlib, hmac and the AES key wrap
of the `cryptography` package. Writes test\\wpa_vectors.h.

    python test\\make_wpa_vectors.py
"""
import hashlib
import hmac
import os
import pathlib

from cryptography.hazmat.primitives.keywrap import aes_key_wrap


def prf(key, label, data, length):
    out = b''
    counter = 0
    while len(out) < length:
        out += hmac.new(key, label.encode() + b'\x00' + data + bytes([counter]), hashlib.sha1).digest()
        counter += 1
    return out[:length]


def pmk(passphrase, ssid):
    return hashlib.pbkdf2_hmac('sha1', passphrase.encode(), ssid.encode(), 4096, 32)


def ptk(key, aa, spa, anonce, snonce):
    data = min(aa, spa) + max(aa, spa) + min(anonce, snonce) + max(anonce, snonce)
    return prf(key, 'Pairwise key expansion', data, 48)


def array(name, value):
    body = ', '.join(f'0x{b:02x}' for b in value)
    return f'static const unsigned char {name}[{len(value)}] = {{\n    {body}\n}};\n'


def main():
    passphrase, ssid = 'correct horse battery', 'AXDrop test network'
    aa = bytes.fromhex('0211223344aa')
    spa = bytes.fromhex('02a1b2c3d4e5')
    anonce = hashlib.sha256(b'anonce').digest()
    snonce = hashlib.sha256(b'snonce').digest()
    gtk = hashlib.sha256(b'gtk').digest()[:16]
    key = pmk(passphrase, ssid)
    transient = ptk(key, aa, spa, anonce, snonce)
    kek = transient[16:32]
    # A message 3 key data field: the access point's RSN element and the GTK KDE,
    # padded to a multiple of 8 as 802.11i says.
    rsn = bytes.fromhex('30140100000fac040100000fac040100000fac020000')
    kde = bytes([0xdd, 6 + 16, 0x00, 0x0f, 0xac, 0x01, 0x01, 0x00]) + gtk
    data = rsn + kde
    if len(data) % 8:
        data += b'\xdd' + b'\x00' * (7 - len(data) % 8)
    wrapped = aes_key_wrap(kek, data)
    out = ['/* Made by test\\make_wpa_vectors.py: do not edit. */',
           f'static const char VECTOR_PASSPHRASE[] = "{passphrase}";',
           f'static const char VECTOR_SSID[] = "{ssid}";']
    out = '\n'.join(out) + '\n\n'
    for name, value in (('VECTOR_AA', aa), ('VECTOR_SPA', spa), ('VECTOR_ANONCE', anonce),
                        ('VECTOR_SNONCE', snonce), ('VECTOR_GTK', gtk), ('VECTOR_PMK', key),
                        ('VECTOR_PTK', transient), ('VECTOR_KEY_DATA', data), ('VECTOR_WRAPPED', wrapped)):
        out += array(name, value)
    path = pathlib.Path(__file__).with_name('wpa_vectors.h')
    path.write_text(out, encoding='ascii', newline='\n')
    print(f'wrote {path} ({os.path.getsize(path)} bytes)')


if __name__ == '__main__':
    main()
