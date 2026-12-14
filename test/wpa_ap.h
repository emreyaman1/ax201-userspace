/*
 * A stand-in access point's side of the WPA2 handshakes, for the tests. It uses
 * the primitives of src\wpa.h (which wpa_test.c checks against independent
 * answers) but none of the supplicant's logic.
 */
#pragma once

#include <string.h>

typedef struct {
    UCHAR pmk[32], aa[6], spa[6];
    UCHAR anonce[32], snonce[32], ptk[48];
    UCHAR replay[8];
    UCHAR gtk[16];
    int gtk_id;
    BOOL have_ptk;
    BOOL enterprise;            /* the pmk came from a login */
} WPA_AP;

static void WpaApStart(WPA_AP *a, const UCHAR pmk[32], const UCHAR aa[6],
                       const UCHAR spa[6])
{
    int i;

    memset(a, 0, sizeof(*a));
    memcpy(a->pmk, pmk, 32);
    memcpy(a->aa, aa, 6);
    memcpy(a->spa, spa, 6);
    for (i = 0; i < 32; i++) {
        a->anonce[i] = (UCHAR)(i * 7 + 3);
    }
    for (i = 0; i < 16; i++) {
        a->gtk[i] = (UCHAR)(0x40 + i);
    }
    a->gtk_id = 1;
}

static void WpaApNextReplay(WPA_AP *a)
{
    int i;

    for (i = 7; i >= 0; i--) {
        if (++a->replay[i] != 0) {
            break;
        }
    }
}

static ULONG WpaApMessage1(WPA_AP *a, UCHAR *out)
{
    WpaApNextReplay(a);
    return EapolBuildKey(out, 2, WPA_KEY_VERSION_AES | WPA_KEY_PAIRWISE |
                         WPA_KEY_ACK, a->replay, a->anonce, NULL, 0, NULL);
}

static BOOL WpaApMicOk(const WPA_AP *a, const UCHAR *packet, ULONG length)
{
    EAPOL_KEY key;
    UCHAR mic[16];

    return EapolParseKey(packet, length, &key) &&
           EapolMic(WPA_KCK(a->ptk), packet, key.total, mic) &&
           memcmp(mic, key.mic, 16) == 0 &&
           memcmp(key.replay, a->replay, 8) == 0;
}

static BOOL WpaApCheck2(WPA_AP *a, const UCHAR *packet, ULONG length)
{
    EAPOL_KEY key;

    if (!EapolParseKey(packet, length, &key) ||
        key.key_info != (WPA_KEY_VERSION_AES | WPA_KEY_PAIRWISE | WPA_KEY_MIC)) {
        return FALSE;
    }
    memcpy(a->snonce, key.nonce, 32);
    if (!WpaPtk(a->pmk, a->aa, a->spa, a->anonce, a->snonce, a->ptk)) {
        return FALSE;
    }
    a->have_ptk = TRUE;
    return WpaApMicOk(a, packet, length) &&
           key.data_length == sizeof(WPA_RSN_IE) &&
           memcmp(key.data, a->enterprise ? WPA_RSN_IE_8021X : WPA_RSN_IE,
                  sizeof(WPA_RSN_IE)) == 0;
}

/* Wraps `plain` (a multiple of 8 bytes) with AES key wrap, RFC 3394. */
static ULONG WpaApWrap(const UCHAR kek[16], const UCHAR *plain, ULONG length,
                       UCHAR *out)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE key = NULL;
    ULONG n = length / 8, i, got;
    UCHAR a[8], block[16], cipher[16];
    int j, k;

    BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, NULL, 0);
    BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                      sizeof(BCRYPT_CHAIN_MODE_ECB), 0);
    BCryptGenerateSymmetricKey(alg, &key, NULL, 0, (PUCHAR)kek, 16, 0);
    memset(a, 0xa6, 8);
    memcpy(out + 8, plain, length);
    for (j = 0; j <= 5; j++) {
        for (i = 1; i <= n; i++) {
            ULONG64 t = (ULONG64)n * (ULONG64)j + i;

            memcpy(block, a, 8);
            memcpy(block + 8, out + i * 8, 8);
            BCryptEncrypt(key, block, 16, NULL, NULL, 0, cipher, 16, &got, 0);
            memcpy(a, cipher, 8);
            for (k = 7; k >= 0; k--, t >>= 8) {
                a[k] ^= (UCHAR)(t & 0xff);
            }
            memcpy(out + i * 8, cipher + 8, 8);
        }
    }
    memcpy(out, a, 8);
    BCryptDestroyKey(key);
    BCryptCloseAlgorithmProvider(alg, 0);
    return length + 8;
}

/* The key data of message 3 and of the group message: the group key KDE,
 * padded, wrapped. */
static ULONG WpaApKeyData(WPA_AP *a, UCHAR *out)
{
    UCHAR plain[48] = { 0 };
    ULONG n = 0;

    plain[n++] = 0xdd;
    plain[n++] = 6 + 16;
    plain[n++] = 0x00;
    plain[n++] = 0x0f;
    plain[n++] = 0xac;
    plain[n++] = 0x01;
    plain[n++] = (UCHAR)a->gtk_id;
    plain[n++] = 0;
    memcpy(plain + n, a->gtk, 16);
    n += 16;
    plain[n++] = 0xdd;                      /* padding */
    while (n % 8 != 0) {
        n++;
    }
    return WpaApWrap(WPA_KEK(a->ptk), plain, n, out);
}

static ULONG WpaApMessage3(WPA_AP *a, UCHAR *out)
{
    UCHAR data[64];
    ULONG n = WpaApKeyData(a, data);

    WpaApNextReplay(a);
    return EapolBuildKey(out, 2,
                         WPA_KEY_VERSION_AES | WPA_KEY_PAIRWISE |
                             WPA_KEY_INSTALL | WPA_KEY_ACK | WPA_KEY_MIC |
                             WPA_KEY_SECURE | WPA_KEY_ENCRYPTED,
                         a->replay, a->anonce, data, n, WPA_KCK(a->ptk));
}

static BOOL WpaApCheck4(const WPA_AP *a, const UCHAR *packet, ULONG length)
{
    EAPOL_KEY key;

    return EapolParseKey(packet, length, &key) &&
           key.key_info == (WPA_KEY_VERSION_AES | WPA_KEY_PAIRWISE |
                            WPA_KEY_MIC | WPA_KEY_SECURE) &&
           WpaApMicOk(a, packet, length);
}

static ULONG WpaApGroup1(WPA_AP *a, UCHAR *out)
{
    UCHAR data[64];
    ULONG n = WpaApKeyData(a, data);

    WpaApNextReplay(a);
    return EapolBuildKey(out, 2,
                         WPA_KEY_VERSION_AES | WPA_KEY_ACK | WPA_KEY_MIC |
                             WPA_KEY_SECURE | WPA_KEY_ENCRYPTED,
                         a->replay, NULL, data, n, WPA_KCK(a->ptk));
}

static BOOL WpaApCheckGroup2(const WPA_AP *a, const UCHAR *packet, ULONG length)
{
    EAPOL_KEY key;

    return EapolParseKey(packet, length, &key) &&
           key.key_info == (WPA_KEY_VERSION_AES | WPA_KEY_MIC |
                            WPA_KEY_SECURE) &&
           WpaApMicOk(a, packet, length);
}
