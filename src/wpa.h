/*
 * WPA2-Personal (IEEE 802.11i) as a station sees it: the key derivations, the
 * EAPOL-Key messages and the 4-way and group handshakes. Pure functions apart
 * from Windows' CNG library (bcrypt.lib), so test\wpa_test.c can check them on
 * any machine. Only AES-CCMP is handled, with a pre-shared key or with the key
 * of a user-name-and-password login (peap.h); the access point is asked for
 * nothing else.
 *
 * Nothing here prints a name, a key or a passphrase.
 */
#pragma once

#include <bcrypt.h>

#define WPA_PMK_BYTES    32
#define WPA_NONCE_BYTES  32
#define WPA_PTK_BYTES    48      /* KCK 16, KEK 16, TK 16 */
#define WPA_KCK(ptk)     (ptk)
#define WPA_KEK(ptk)     ((ptk) + 16)
#define WPA_TK(ptk)      ((ptk) + 32)
#define WPA_MIC_BYTES    16
#define WPA_GTK_BYTES    16

/* Key information bits of an EAPOL-Key frame. */
#define WPA_KEY_VERSION_AES  0x0002     /* HMAC-SHA1 MIC, AES key wrap */
#define WPA_KEY_PAIRWISE     0x0008
#define WPA_KEY_INSTALL      0x0040
#define WPA_KEY_ACK          0x0080
#define WPA_KEY_MIC          0x0100
#define WPA_KEY_SECURE       0x0200
#define WPA_KEY_ERROR        0x0400
#define WPA_KEY_REQUEST      0x0800
#define WPA_KEY_ENCRYPTED    0x1000

#define EAPOL_HEADER         4
#define EAPOL_KEY_BYTES      (EAPOL_HEADER + 95)    /* without key data */
#define EAPOL_AT_INFO        (EAPOL_HEADER + 1)
#define EAPOL_AT_REPLAY      (EAPOL_HEADER + 5)
#define EAPOL_AT_NONCE       (EAPOL_HEADER + 13)
#define EAPOL_AT_MIC         (EAPOL_HEADER + 77)
#define EAPOL_AT_DATA_LEN    (EAPOL_HEADER + 93)

/* The RSN element we ask to join with: CCMP for the group and for us, a
 * pre-shared key, no management frame protection. The access point checks that
 * message 2 repeats exactly what the association request carried. */
static const UCHAR WPA_RSN_IE[22] = {
    0x30, 0x14, 0x01, 0x00,
    0x00, 0x0f, 0xac, 0x04,                     /* group: CCMP */
    0x01, 0x00, 0x00, 0x0f, 0xac, 0x04,         /* pairwise: CCMP */
    0x01, 0x00, 0x00, 0x0f, 0xac, 0x02,         /* key management: PSK */
    0x00, 0x00                                  /* capabilities */
};

/* The same for a network with a user name and password (802.1X). */
static const UCHAR WPA_RSN_IE_8021X[22] = {
    0x30, 0x14, 0x01, 0x00,
    0x00, 0x0f, 0xac, 0x04,
    0x01, 0x00, 0x00, 0x0f, 0xac, 0x04,
    0x01, 0x00, 0x00, 0x0f, 0xac, 0x01,         /* key management: 802.1X */
    0x00, 0x00
};

static BOOL WpaRandom(UCHAR *out, ULONG length)
{
    return BCryptGenRandom(NULL, out, length,
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
}

static BOOL WpaHmacSha1(const UCHAR *key, ULONG key_length, const UCHAR *data,
                        ULONG length, UCHAR out[20])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BOOL ok = FALSE;

    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, NULL,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) {
        return FALSE;
    }
    ok = BCryptHash(alg, (PUCHAR)key, key_length, (PUCHAR)data, length, out,
                    20) == 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* Is `text` 64 hexadecimal digits, a pre-shared key given raw? */
static BOOL WpaIsRawKey(const char *text)
{
    int i;

    for (i = 0; i < 64; i++) {
        char c = text[i];

        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) {
            return FALSE;
        }
    }
    return text[64] == '\0';
}

static UCHAR WpaHexValue(char c)
{
    if (c <= '9') {
        return (UCHAR)(c - '0');
    }
    return (UCHAR)((c | 0x20) - 'a' + 10);
}

/* The pairwise master key: PBKDF2-SHA1 of the passphrase salted with the
 * network name, 4096 rounds; or the 64 hex digits themselves. */
static BOOL WpaPmk(const char *passphrase, const UCHAR *ssid, ULONG ssid_length,
                   UCHAR pmk[WPA_PMK_BYTES])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    size_t length = strlen(passphrase);
    BOOL ok;
    int i;

    if (WpaIsRawKey(passphrase)) {
        for (i = 0; i < WPA_PMK_BYTES; i++) {
            pmk[i] = (UCHAR)((WpaHexValue(passphrase[2 * i]) << 4) |
                             WpaHexValue(passphrase[2 * i + 1]));
        }
        return TRUE;
    }
    if (length < 8 || length > 63 || ssid_length > 32) {
        return FALSE;
    }
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, NULL,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) {
        return FALSE;
    }
    ok = BCryptDeriveKeyPBKDF2(alg, (PUCHAR)passphrase, (ULONG)length,
                               (PUCHAR)ssid, ssid_length, 4096, pmk,
                               WPA_PMK_BYTES, 0) == 0;
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* The 802.11 pseudo-random function: HMAC-SHA1 over label, 0, data, counter. */
static BOOL WpaPrf(const UCHAR *key, ULONG key_length, const char *label,
                   const UCHAR *data, ULONG data_length, UCHAR *out,
                   ULONG out_length)
{
    UCHAR input[200], digest[20];
    size_t label_length = strlen(label);
    ULONG at = 0, n = 0;
    UCHAR counter = 0;

    if (label_length + 1 + data_length + 1 > sizeof(input)) {
        return FALSE;
    }
    memcpy(input, label, label_length);
    n = (ULONG)label_length;
    input[n++] = 0;
    memcpy(input + n, data, data_length);
    n += data_length;
    while (at < out_length) {
        ULONG take = out_length - at < 20 ? out_length - at : 20;

        input[n] = counter++;
        if (!WpaHmacSha1(key, key_length, input, n + 1, digest)) {
            return FALSE;
        }
        memcpy(out + at, digest, take);
        at += take;
    }
    return TRUE;
}

/* The pairwise transient key of access point `aa` and station `spa`. */
static BOOL WpaPtk(const UCHAR pmk[WPA_PMK_BYTES], const UCHAR aa[6],
                   const UCHAR spa[6], const UCHAR anonce[WPA_NONCE_BYTES],
                   const UCHAR snonce[WPA_NONCE_BYTES],
                   UCHAR ptk[WPA_PTK_BYTES])
{
    UCHAR data[2 * 6 + 2 * WPA_NONCE_BYTES];
    BOOL aa_first = memcmp(aa, spa, 6) < 0;
    BOOL a_first = memcmp(anonce, snonce, WPA_NONCE_BYTES) < 0;

    memcpy(data, aa_first ? aa : spa, 6);
    memcpy(data + 6, aa_first ? spa : aa, 6);
    memcpy(data + 12, a_first ? anonce : snonce, WPA_NONCE_BYTES);
    memcpy(data + 12 + WPA_NONCE_BYTES, a_first ? snonce : anonce,
           WPA_NONCE_BYTES);
    return WpaPrf(pmk, WPA_PMK_BYTES, "Pairwise key expansion", data,
                  sizeof(data), ptk, WPA_PTK_BYTES);
}

/* One AES block, decrypted (ECB). */
static BOOL WpaAesDecryptBlock(BCRYPT_KEY_HANDLE key, const UCHAR in[16],
                               UCHAR out[16])
{
    ULONG got = 0;

    return BCryptDecrypt(key, (PUCHAR)in, 16, NULL, NULL, 0, out, 16, &got,
                         0) == 0 && got == 16;
}

/* AES key unwrap (RFC 3394) with a 128-bit key: `wrapped_length` bytes (a
 * multiple of 8, at least 24) give wrapped_length - 8 bytes. */
static BOOL WpaKeyUnwrap(const UCHAR kek[16], const UCHAR *wrapped,
                         ULONG wrapped_length, UCHAR *out, ULONG *out_length)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE key = NULL;
    UCHAR a[8], block[16], plain[16];
    ULONG n, i;
    int j, k;
    BOOL ok = FALSE;

    if (wrapped_length < 24 || wrapped_length % 8 != 0 ||
        wrapped_length > 1024) {
        return FALSE;
    }
    n = wrapped_length / 8 - 1;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, NULL, 0) != 0) {
        return FALSE;
    }
    if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE,
                          (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                          sizeof(BCRYPT_CHAIN_MODE_ECB), 0) != 0 ||
        BCryptGenerateSymmetricKey(alg, &key, NULL, 0, (PUCHAR)kek, 16,
                                   0) != 0) {
        goto done;
    }
    memcpy(a, wrapped, 8);
    memcpy(out, wrapped + 8, n * 8);
    for (j = 5; j >= 0; j--) {
        for (i = n; i >= 1; i--) {
            ULONG64 t = (ULONG64)n * (ULONG64)j + i;

            memcpy(block, a, 8);
            for (k = 7; k >= 0; k--, t >>= 8) {
                block[k] ^= (UCHAR)(t & 0xff);
            }
            memcpy(block + 8, out + (i - 1) * 8, 8);
            if (!WpaAesDecryptBlock(key, block, plain)) {
                goto done;
            }
            memcpy(a, plain, 8);
            memcpy(out + (i - 1) * 8, plain + 8, 8);
        }
    }
    ok = TRUE;
    for (k = 0; k < 8; k++) {
        ok = ok && a[k] == 0xa6;
    }
    *out_length = n * 8;
done:
    if (key != NULL) {
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* ---- EAPOL-Key frames -------------------------------------------------- */

typedef struct {
    UCHAR version;              /* of EAPOL itself: 1 or 2 */
    USHORT key_info;
    UCHAR replay[8];
    UCHAR nonce[WPA_NONCE_BYTES];
    UCHAR mic[WPA_MIC_BYTES];
    const UCHAR *data;
    ULONG data_length;
    ULONG total;                /* the whole EAPOL packet */
} EAPOL_KEY;

static BOOL EapolParseKey(const UCHAR *p, ULONG length, EAPOL_KEY *out)
{
    ULONG body, data_length;

    if (length < EAPOL_KEY_BYTES || p[1] != 3 || p[EAPOL_HEADER] != 2) {
        return FALSE;
    }
    body = (ULONG)((p[2] << 8) | p[3]);
    data_length = (ULONG)((p[EAPOL_AT_DATA_LEN] << 8) |
                          p[EAPOL_AT_DATA_LEN + 1]);
    if (body + EAPOL_HEADER > length || body < EAPOL_KEY_BYTES - EAPOL_HEADER ||
        data_length > body - (EAPOL_KEY_BYTES - EAPOL_HEADER)) {
        return FALSE;
    }
    out->version = p[0];
    out->key_info = (USHORT)((p[EAPOL_AT_INFO] << 8) | p[EAPOL_AT_INFO + 1]);
    memcpy(out->replay, p + EAPOL_AT_REPLAY, 8);
    memcpy(out->nonce, p + EAPOL_AT_NONCE, WPA_NONCE_BYTES);
    memcpy(out->mic, p + EAPOL_AT_MIC, WPA_MIC_BYTES);
    out->data = p + EAPOL_KEY_BYTES;
    out->data_length = data_length;
    out->total = body + EAPOL_HEADER;
    return TRUE;
}

/* The MIC of an EAPOL packet as it would be with its MIC field zeroed. */
static BOOL EapolMic(const UCHAR kck[16], const UCHAR *packet, ULONG total,
                     UCHAR mic[WPA_MIC_BYTES])
{
    UCHAR copy[512], digest[20];

    if (total > sizeof(copy) || total < EAPOL_KEY_BYTES) {
        return FALSE;
    }
    memcpy(copy, packet, total);
    memset(copy + EAPOL_AT_MIC, 0, WPA_MIC_BYTES);
    if (!WpaHmacSha1(kck, 16, copy, total, digest)) {
        return FALSE;
    }
    memcpy(mic, digest, WPA_MIC_BYTES);
    return TRUE;
}

/* Writes an EAPOL-Key frame; when key_info asks for a MIC, `kck` signs it. */
static ULONG EapolBuildKey(UCHAR *out, UCHAR version, USHORT key_info,
                           const UCHAR replay[8], const UCHAR *nonce,
                           const UCHAR *data, ULONG data_length,
                           const UCHAR *kck)
{
    ULONG total = EAPOL_KEY_BYTES + data_length;
    ULONG body = total - EAPOL_HEADER;

    memset(out, 0, total);
    out[0] = version;
    out[1] = 3;                                 /* EAPOL-Key */
    out[2] = (UCHAR)(body >> 8);
    out[3] = (UCHAR)body;
    out[EAPOL_HEADER] = 2;                      /* RSN key descriptor */
    out[EAPOL_AT_INFO] = (UCHAR)(key_info >> 8);
    out[EAPOL_AT_INFO + 1] = (UCHAR)key_info;
    memcpy(out + EAPOL_AT_REPLAY, replay, 8);
    if (nonce != NULL) {
        memcpy(out + EAPOL_AT_NONCE, nonce, WPA_NONCE_BYTES);
    }
    out[EAPOL_AT_DATA_LEN] = (UCHAR)(data_length >> 8);
    out[EAPOL_AT_DATA_LEN + 1] = (UCHAR)data_length;
    if (data_length > 0) {
        memcpy(out + EAPOL_KEY_BYTES, data, data_length);
    }
    if (key_info & WPA_KEY_MIC) {
        UCHAR mic[WPA_MIC_BYTES];

        if (!EapolMic(kck, out, total, mic)) {
            return 0;
        }
        memcpy(out + EAPOL_AT_MIC, mic, WPA_MIC_BYTES);
    }
    return total;
}

/* ---- the station's side of the handshakes ------------------------------- */

typedef struct {
    UCHAR pmk[WPA_PMK_BYTES];
    UCHAR aa[6], spa[6];                /* access point, station */
    UCHAR anonce[WPA_NONCE_BYTES], snonce[WPA_NONCE_BYTES];
    UCHAR ptk[WPA_PTK_BYTES];           /* in use: message 3 confirmed it */
    UCHAR tptk[WPA_PTK_BYTES];          /* of a message 1, not yet confirmed */
    BOOL have_tptk, have_ptk;
    UCHAR replay[8];                    /* the newest authenticated one */
    BOOL have_replay;
    UCHAR gtk[WPA_GTK_BYTES];
    int gtk_id;
    BOOL have_gtk;
    BOOL fixed_snonce;                  /* tests: keep snonce as it is */
    BOOL enterprise;                    /* the pmk came from a login */
    ULONG bad_mic;                      /* a wrong passphrase shows here */
} WPA_SUPPLICANT;

/* What a received message asks the caller to do. Order: send the reply, then
 * install the keys. */
typedef struct {
    UCHAR reply[EAPOL_KEY_BYTES + 64];
    ULONG reply_length;
    BOOL install_pairwise;              /* the TK, key id 0 */
    BOOL install_group;                 /* gtk, id gtk_id */
    BOOL complete;                      /* the 4-way handshake is over */
} WPA_STEP;

static void WpaStart(WPA_SUPPLICANT *s, const UCHAR pmk[WPA_PMK_BYTES],
                     const UCHAR aa[6], const UCHAR spa[6])
{
    memset(s, 0, sizeof(*s));
    memcpy(s->pmk, pmk, WPA_PMK_BYTES);
    memcpy(s->aa, aa, 6);
    memcpy(s->spa, spa, 6);
}

static int WpaReplayCompare(const UCHAR a[8], const UCHAR b[8])
{
    return memcmp(a, b, 8);
}

/* The GTK among the key data elements (the KDE 00-0f-ac:1). */
static BOOL WpaFindGtk(const UCHAR *data, ULONG length, UCHAR gtk[WPA_GTK_BYTES],
                       int *id)
{
    ULONG at = 0;

    while (at + 2 <= length) {
        ULONG n = data[at + 1];

        if (data[at] == 0xdd && n == 0) {
            break;                              /* padding */
        }
        if (at + 2 + n > length) {
            return FALSE;
        }
        if (data[at] == 0xdd && n >= 6 + WPA_GTK_BYTES &&
            data[at + 2] == 0x00 && data[at + 3] == 0x0f &&
            data[at + 4] == 0xac && data[at + 5] == 1) {
            if (n - 6 != WPA_GTK_BYTES) {
                return FALSE;                   /* not a CCMP key */
            }
            *id = data[at + 6] & 3;
            memcpy(gtk, data + at + 8, WPA_GTK_BYTES);
            return TRUE;
        }
        at += 2 + n;
    }
    return FALSE;
}

/* Reads the GTK out of an encrypted key data field and takes it. */
static BOOL WpaTakeGroupKey(WPA_SUPPLICANT *s, const EAPOL_KEY *key,
                            const UCHAR *kek, BOOL *changed)
{
    UCHAR plain[512], gtk[WPA_GTK_BYTES];
    ULONG length = 0;
    int id = 0;

    *changed = FALSE;
    if (key->data_length > sizeof(plain) ||
        !WpaKeyUnwrap(kek, key->data, key->data_length, plain,
                      &length) ||
        !WpaFindGtk(plain, length, gtk, &id)) {
        return FALSE;
    }
    *changed = !s->have_gtk || s->gtk_id != id ||
               memcmp(s->gtk, gtk, WPA_GTK_BYTES) != 0;
    memcpy(s->gtk, gtk, WPA_GTK_BYTES);
    s->gtk_id = id;
    s->have_gtk = TRUE;
    return TRUE;
}

static BOOL WpaMicIs(const UCHAR kck[16], const UCHAR *packet,
                     const EAPOL_KEY *key)
{
    UCHAR mic[WPA_MIC_BYTES];

    return EapolMic(kck, packet, key->total, mic) &&
           memcmp(mic, key->mic, WPA_MIC_BYTES) == 0;
}

/* One EAPOL packet from the access point. FALSE: not ours, forged or not
 * understood; nothing was changed and nothing is to be sent. */
static BOOL WpaOnEapol(WPA_SUPPLICANT *s, const UCHAR *packet, ULONG length,
                       WPA_STEP *step)
{
    EAPOL_KEY key;
    BOOL pairwise;

    memset(step, 0, sizeof(*step));
    if (!EapolParseKey(packet, length, &key) ||
        (key.key_info & 7) != WPA_KEY_VERSION_AES ||
        !(key.key_info & WPA_KEY_ACK) ||
        (key.key_info & (WPA_KEY_REQUEST | WPA_KEY_ERROR))) {
        return FALSE;
    }
    pairwise = (key.key_info & WPA_KEY_PAIRWISE) != 0;

    /* Nothing older than the last signed message is believed. */
    if (s->have_replay && WpaReplayCompare(key.replay, s->replay) <= 0) {
        return FALSE;
    }

    if (pairwise && !(key.key_info & WPA_KEY_MIC)) {            /* 1 of 4 */
        /* Not signed: its keys are used only once message 3 confirms them.
         * A repeat keeps our nonce, so that message 3 matches whichever copy
         * of message 2 the access point got. */
        if (!s->fixed_snonce &&
            (!s->have_tptk ||
             memcmp(key.nonce, s->anonce, WPA_NONCE_BYTES) != 0) &&
            !WpaRandom(s->snonce, WPA_NONCE_BYTES)) {
            return FALSE;
        }
        if (!WpaPtk(s->pmk, s->aa, s->spa, key.nonce, s->snonce, s->tptk)) {
            return FALSE;
        }
        memcpy(s->anonce, key.nonce, WPA_NONCE_BYTES);
        s->have_tptk = TRUE;
        step->reply_length = EapolBuildKey(
            step->reply, key.version,
            WPA_KEY_VERSION_AES | WPA_KEY_PAIRWISE | WPA_KEY_MIC, key.replay,
            s->snonce, s->enterprise ? WPA_RSN_IE_8021X : WPA_RSN_IE,
            sizeof(WPA_RSN_IE), WPA_KCK(s->tptk));
        return step->reply_length != 0;
    }

    /* Everything else is signed, and encrypted when it carries keys. */
    if (!(key.key_info & WPA_KEY_MIC) || !(key.key_info & WPA_KEY_ENCRYPTED)) {
        return FALSE;
    }

    if (pairwise) {                                             /* 3 of 4 */
        BOOL changed = FALSE;
        BOOL confirms = s->have_tptk &&
                        memcmp(key.nonce, s->anonce, WPA_NONCE_BYTES) == 0 &&
                        WpaMicIs(WPA_KCK(s->tptk), packet, &key);
        const UCHAR *ptk = confirms ? s->tptk : s->ptk;
        BOOL install;

        if (!(key.key_info & WPA_KEY_INSTALL)) {
            return FALSE;
        }
        if (!confirms && (!s->have_ptk ||
                          !WpaMicIs(WPA_KCK(s->ptk), packet, &key))) {
            s->bad_mic++;
            return FALSE;
        }
        if (!WpaTakeGroupKey(s, &key, WPA_KEK(ptk), &changed)) {
            return FALSE;
        }
        /* A repeat of message 3 gets message 4 again but must not install the
         * keys again: that would restart their counters. */
        install = confirms && (!s->have_ptk ||
                               memcmp(WPA_TK(s->tptk), WPA_TK(s->ptk), 16) != 0);
        if (confirms) {
            memcpy(s->ptk, s->tptk, WPA_PTK_BYTES);
            s->have_ptk = TRUE;
            s->have_tptk = FALSE;
        }
        memcpy(s->replay, key.replay, 8);
        s->have_replay = TRUE;
        step->reply_length = EapolBuildKey(
            step->reply, key.version,
            WPA_KEY_VERSION_AES | WPA_KEY_PAIRWISE | WPA_KEY_MIC |
                WPA_KEY_SECURE,
            key.replay, NULL, NULL, 0, WPA_KCK(s->ptk));
        step->install_pairwise = install;
        step->install_group = changed;
        step->complete = TRUE;
        return step->reply_length != 0;
    }

    {                                                   /* group key: 1 of 2 */
        BOOL changed = FALSE;

        if (!s->have_ptk || !(key.key_info & WPA_KEY_SECURE)) {
            return FALSE;
        }
        if (!WpaMicIs(WPA_KCK(s->ptk), packet, &key)) {
            s->bad_mic++;
            return FALSE;
        }
        if (!WpaTakeGroupKey(s, &key, WPA_KEK(s->ptk), &changed)) {
            return FALSE;
        }
        memcpy(s->replay, key.replay, 8);
        s->have_replay = TRUE;
        step->reply_length = EapolBuildKey(
            step->reply, key.version,
            WPA_KEY_VERSION_AES | WPA_KEY_MIC | WPA_KEY_SECURE, key.replay,
            NULL, NULL, 0, WPA_KCK(s->ptk));
        step->install_group = changed;
        return step->reply_length != 0;
    }
}
