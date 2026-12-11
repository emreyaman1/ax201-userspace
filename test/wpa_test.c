/*
 * Checks src\wpa.h: the key derivations against published and independently
 * computed answers, and the handshakes against a stand-in access point. Build
 * and run with
 *   cl /nologo /W4 /WX wpa_test.c bcrypt.lib && wpa_test.exe
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../src/wpa.h"
#include "wpa_vectors.h"
#include "wpa_ap.h"

static int g_failed, g_passed;

#define EXPECT(cond, what) do { \
    if (cond) { g_passed++; } \
    else { g_failed++; printf("FAIL  %s (line %d)\n", what, __LINE__); } \
} while (0)

static void FromHex(const char *hex, UCHAR *out)
{
    while (hex[0] && hex[1]) {
        *out++ = (UCHAR)((WpaHexValue(hex[0]) << 4) | WpaHexValue(hex[1]));
        hex += 2;
    }
}

static void TestDerivations(void)
{
    UCHAR pmk[32], expected[64], ptk[48], digest[20], out[64];
    ULONG length = 0;

    /* IEEE 802.11i, annex H: passphrase "password", network "IEEE". */
    EXPECT(WpaPmk("password", (const UCHAR *)"IEEE", 4, pmk), "PMK computed");
    FromHex("f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e",
            expected);
    EXPECT(memcmp(pmk, expected, 32) == 0, "PMK matches the 802.11i vector");

    /* RFC 2202, test case 2. */
    EXPECT(WpaHmacSha1((const UCHAR *)"Jefe", 4,
                       (const UCHAR *)"what do ya want for nothing?", 28,
                       digest), "HMAC computed");
    FromHex("effcdf6ae5eb2fa2d27416d5f184df9c259a7c79", expected);
    EXPECT(memcmp(digest, expected, 20) == 0, "HMAC-SHA1 matches RFC 2202");

    /* A raw key of 64 hex digits is used as it is. */
    EXPECT(WpaPmk("f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e",
                  (const UCHAR *)"x", 1, out) && memcmp(out, pmk, 32) == 0,
           "64 hex digits are the key itself");
    EXPECT(!WpaPmk("short", (const UCHAR *)"IEEE", 4, out),
           "a passphrase under 8 characters is refused");

    /* RFC 3394, 4.1: a 128-bit key wrapped with a 128-bit KEK. */
    {
        UCHAR kek[16], wrapped[24], plain[16];

        FromHex("000102030405060708090a0b0c0d0e0f", kek);
        FromHex("1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5", wrapped);
        FromHex("00112233445566778899aabbccddeeff", plain);
        EXPECT(WpaKeyUnwrap(kek, wrapped, 24, out, &length) && length == 16 &&
               memcmp(out, plain, 16) == 0, "unwraps the RFC 3394 vector");
        wrapped[3] ^= 1;
        EXPECT(!WpaKeyUnwrap(kek, wrapped, 24, out, &length),
               "a damaged wrapped key is refused");
        EXPECT(!WpaKeyUnwrap(kek, wrapped, 16, out, &length),
               "too short to be wrapped");
    }

    EXPECT(WpaPmk(VECTOR_PASSPHRASE, (const UCHAR *)VECTOR_SSID,
                  (ULONG)strlen(VECTOR_SSID), pmk) &&
           memcmp(pmk, VECTOR_PMK, 32) == 0, "PMK matches Python's");
    EXPECT(WpaPtk(pmk, VECTOR_AA, VECTOR_SPA, VECTOR_ANONCE, VECTOR_SNONCE,
                  ptk) && memcmp(ptk, VECTOR_PTK, 48) == 0,
           "PTK matches Python's");
    EXPECT(WpaKeyUnwrap(WPA_KEK(ptk), VECTOR_WRAPPED, sizeof(VECTOR_WRAPPED),
                        out, &length) && length == sizeof(VECTOR_KEY_DATA) &&
           memcmp(out, VECTOR_KEY_DATA, length) == 0,
           "unwraps key data wrapped by Python");
    {
        UCHAR gtk[16];
        int id = -1;

        EXPECT(WpaFindGtk(out, length, gtk, &id) && id == 1 &&
               memcmp(gtk, VECTOR_GTK, 16) == 0, "finds the group key");
    }
}

static void TestHandshake(void)
{
    UCHAR pmk[32], packet[512];
    WPA_SUPPLICANT s;
    WPA_STEP step;
    WPA_AP ap;
    ULONG n;

    WpaPmk("correct horse battery", (const UCHAR *)"lab", 3, pmk);
    WpaApStart(&ap, pmk, VECTOR_AA, VECTOR_SPA);
    WpaStart(&s, pmk, VECTOR_AA, VECTOR_SPA);

    n = WpaApMessage1(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step) && step.reply_length > 0 &&
           !step.install_pairwise && !step.complete, "message 1 is answered");
    EXPECT(WpaApCheck2(&ap, step.reply, step.reply_length),
           "message 2 is signed with the right key and repeats our RSN element");

    n = WpaApMessage3(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step) && step.install_pairwise &&
           step.install_group && step.complete, "message 3 installs both keys");
    EXPECT(WpaApCheck4(&ap, step.reply, step.reply_length),
           "message 4 is signed");
    EXPECT(memcmp(WPA_TK(s.ptk), WPA_TK(ap.ptk), 16) == 0 &&
           memcmp(s.gtk, ap.gtk, 16) == 0 && s.gtk_id == ap.gtk_id,
           "both ends hold the same keys");

    /* The access point did not hear message 4 and sends 3 again. */
    n = WpaApMessage3(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step) && !step.install_pairwise &&
           !step.install_group && step.reply_length > 0 &&
           WpaApCheck4(&ap, step.reply, step.reply_length),
           "a repeated message 3 is answered but installs nothing again");
    EXPECT(!WpaOnEapol(&s, packet, n, &step),
           "the same message 3 once more is a replay and is ignored");

    /* A new group key. */
    ap.gtk[0] ^= 0x5a;
    ap.gtk_id = 2;
    n = WpaApGroup1(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step) && step.install_group &&
           !step.install_pairwise && s.gtk_id == 2 &&
           memcmp(s.gtk, ap.gtk, 16) == 0, "a group rekey brings the new key");
    EXPECT(WpaApCheckGroup2(&ap, step.reply, step.reply_length),
           "and is acknowledged");

    /* Forgeries. */
    n = WpaApGroup1(&ap, packet);
    packet[EAPOL_KEY_BYTES + 1] ^= 1;
    EXPECT(!WpaOnEapol(&s, packet, n, &step) && s.bad_mic == 1,
           "a message with a changed byte is refused");
    EXPECT(!WpaOnEapol(&s, packet, 20, &step), "a truncated message is refused");
}

/* Repeats and forgeries around the exchange. */
static void TestRepeats(void)
{
    UCHAR pmk[32], packet[512], first[256], again[256];
    WPA_SUPPLICANT s;
    WPA_STEP step;
    WPA_AP ap;
    ULONG n, first_length;

    WpaPmk("correct horse battery", (const UCHAR *)"lab", 3, pmk);
    WpaApStart(&ap, pmk, VECTOR_AA, VECTOR_SPA);
    WpaStart(&s, pmk, VECTOR_AA, VECTOR_SPA);

    n = WpaApMessage1(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step), "message 1 is answered");
    first_length = step.reply_length;
    memcpy(first, step.reply, first_length);
    n = WpaApMessage1(&ap, packet);     /* sent again, newer counter */
    EXPECT(WpaOnEapol(&s, packet, n, &step) && step.reply_length == first_length,
           "a repeated message 1 is answered");
    memcpy(again, step.reply, first_length);
    EXPECT(memcmp(first + EAPOL_AT_NONCE, again + EAPOL_AT_NONCE, 32) == 0,
           "with the same nonce of ours");

    /* The access point had read the first answer and now sends 3. */
    EXPECT(WpaApCheck2(&ap, again, first_length), "message 2 checks");
    n = WpaApMessage3(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step) && step.install_pairwise &&
           memcmp(WPA_TK(s.ptk), WPA_TK(ap.ptk), 16) == 0,
           "message 3 installs the key both agree on");

    /* A forged message 1 afterwards must not disturb the keys in use. */
    {
        UCHAR forged[512], anonce[32] = { 0x55 };
        UCHAR replay[8] = { 0, 0, 0, 0, 0, 0, 0, 200 };
        ULONG m = EapolBuildKey(forged, 2, WPA_KEY_VERSION_AES |
                                WPA_KEY_PAIRWISE | WPA_KEY_ACK, replay,
                                anonce, NULL, 0, NULL);

        EXPECT(WpaOnEapol(&s, forged, m, &step) && !step.install_pairwise,
               "an unsigned message 1 is answered, nothing installed");
        ap.gtk[1] ^= 0x33;
        ap.gtk_id = 2;
        n = WpaApGroup1(&ap, packet);
        EXPECT(WpaOnEapol(&s, packet, n, &step) && step.install_group,
               "the next group rekey still verifies");
    }
}

/* A wrong passphrase: message 2 is rejected by the access point and message 3
 * never arrives; a message 3 signed with another key is not believed. */
static void TestWrongPassphrase(void)
{
    UCHAR pmk[32], other[32], packet[512];
    WPA_SUPPLICANT s;
    WPA_STEP step;
    WPA_AP ap;
    ULONG n;

    WpaPmk("correct horse battery", (const UCHAR *)"lab", 3, pmk);
    WpaPmk("incorrect horse", (const UCHAR *)"lab", 3, other);
    WpaApStart(&ap, pmk, VECTOR_AA, VECTOR_SPA);
    WpaStart(&s, other, VECTOR_AA, VECTOR_SPA);
    n = WpaApMessage1(&ap, packet);
    EXPECT(WpaOnEapol(&s, packet, n, &step), "message 1 is answered");
    EXPECT(!WpaApCheck2(&ap, step.reply, step.reply_length),
           "the access point does not accept it");
    n = WpaApMessage3(&ap, packet);
    EXPECT(!WpaOnEapol(&s, packet, n, &step) && s.bad_mic == 1,
           "and a message 3 signed with the other key is refused");
}

int main(void)
{
    TestDerivations();
    TestHandshake();
    TestRepeats();
    TestWrongPassphrase();
    printf("%s: %d passed, %d failed\n", g_failed ? "FAILED" : "ALL PASSED",
           g_passed, g_failed);
    return g_failed != 0;
}
