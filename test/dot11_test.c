/*
 * Checks src\dot11.h on made-up frames. No hardware: build and run with
 *   cl /nologo /W4 /WX dot11_test.c && dot11_test.exe
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../src/dot11.h"

static int g_failed, g_passed;

#define EXPECT(cond, what) do { \
    if (cond) { g_passed++; } \
    else { g_failed++; printf("FAIL  %s (line %d)\n", what, __LINE__); } \
} while (0)

static const UCHAR ap[6]   = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0x01 };
static const UCHAR self[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const UCHAR other[6] = { 0x02, 0x99, 0x99, 0x99, 0x99, 0x99 };

/* A beacon of the access point, with the given extra elements at the end. */
static ULONG MakeBeacon(UCHAR *f, const char *ssid, int channel,
                        const UCHAR *extra, ULONG extra_length)
{
    static const UCHAR rates[8] = { 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24 };
    static const UCHAR ext[4] = { 0x30, 0x48, 0x60, 0x6c };
    UCHAR *p = f + D11_HEADER + 12;
    UCHAR ds = (UCHAR)channel;

    D11Header(f, D11_BEACON, 0, (const UCHAR *)"\xff\xff\xff\xff\xff\xff", ap, ap, 7);
    *(USHORT *)(f + D11_HEADER + 8) = 100;
    *(USHORT *)(f + D11_HEADER + 10) = D11_CAP_ESS | D11_CAP_PRIVACY;
    p = D11PutElement(p, 0, (const UCHAR *)ssid, (UCHAR)strlen(ssid));
    p = D11PutElement(p, 1, rates, 8);
    p = D11PutElement(p, 3, &ds, 1);
    p = D11PutElement(p, 50, ext, 4);
    if (extra_length > 0) {
        memcpy(p, extra, extra_length);
        p += extra_length;
    }
    return (ULONG)(p - f);
}

/* An RSN element: CCMP group and pairwise, one key management suite. */
static ULONG MakeRsn(UCHAR *out, UCHAR akm, USHORT caps)
{
    UCHAR body[20] = { 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4,
                       1, 0, 0x00, 0x0f, 0xac, 0, 0, 0 };

    body[17] = akm;
    body[18] = (UCHAR)caps;
    body[19] = (UCHAR)(caps >> 8);
    out[0] = 48;
    out[1] = 20;
    memcpy(out + 2, body, 20);
    return 22;
}

static void TestBeacon(void)
{
    UCHAR frame[400], rsn[32];
    BSS_INFO bss;
    ULONG n, r;
    UCHAR ht[2] = { 0, 0 };

    r = MakeRsn(rsn, 2, 0);
    n = MakeBeacon(frame, "Home", 11, rsn, r);
    EXPECT(D11ParseBeacon(frame, n, &bss), "a beacon is read");
    EXPECT(bss.ssid_length == 4 && memcmp(bss.ssid, "Home", 4) == 0, "network name");
    EXPECT(bss.channel == 11, "channel from the DS parameter set");
    EXPECT(memcmp(bss.bssid, ap, 6) == 0, "bssid");
    EXPECT(bss.beacon_interval == 100 && (bss.capabilities & D11_CAP_ESS), "interval and capabilities");
    EXPECT(bss.rate_count == 12 && bss.rates[0] == 0x82 && bss.rates[11] == 0x6c, "rates, supported then extended");
    EXPECT(bss.rsn && bss.psk && bss.ccmp && !bss.sae && !bss.pmf_required && !bss.wpa1, "WPA2-PSK with CCMP");
    EXPECT(bss.privacy, "privacy bit");
    EXPECT(!bss.ht, "no HT element");

    r = MakeRsn(rsn, 8, 0x00c0);
    n = MakeBeacon(frame, "Mix", 6, rsn, r);
    EXPECT(D11ParseBeacon(frame, n, &bss) && bss.sae && !bss.psk && bss.pmf_required && bss.pmf_capable,
           "WPA3-SAE with protected management frames required");

    n = MakeBeacon(frame, "Cafe", 1, NULL, 0);
    frame[D11_HEADER + 10] = D11_CAP_ESS;       /* privacy off */
    EXPECT(D11ParseBeacon(frame, n, &bss) && !bss.rsn && !bss.privacy && bss.channel == 1,
           "an open network has no RSN element and no privacy bit");

    {
        UCHAR wpa[12] = { 221, 10, 0x00, 0x50, 0xf2, 1, 1, 0, 0, 0, 0, 0 };
        UCHAR both[40];
        UCHAR e45[4];

        e45[0] = 45; e45[1] = 2; e45[2] = ht[0]; e45[3] = ht[1];
        memcpy(both, wpa, 12);
        memcpy(both + 12, e45, 4);
        n = MakeBeacon(frame, "Old", 3, both, 16);
        EXPECT(D11ParseBeacon(frame, n, &bss) && bss.wpa1 && bss.ht && !bss.rsn, "old WPA and HT elements");
    }

    /* Damaged input must be refused, not read past its end. */
    EXPECT(!D11ParseBeacon(frame, 10, &bss), "a short frame is refused");
    n = MakeBeacon(frame, "Cut", 6, NULL, 0);
    frame[D11_HEADER + 12 + 1] = 200;           /* an element longer than the frame */
    EXPECT(D11ParseBeacon(frame, n, &bss) && bss.ssid_length == 0, "an element running past the end is ignored");
    frame[0] = D11_AUTH;
    EXPECT(!D11ParseBeacon(frame, n, &bss), "another kind of frame is refused");
}

static void TestAuthAssoc(void)
{
    UCHAR frame[400], reply[64], rsn[32];
    BSS_INFO bss;
    ULONG n, r;
    USHORT aid = 0;
    int i;

    n = D11BuildAuth(frame, ap, self, 12);
    EXPECT(n == 30 && frame[0] == 0xb0 && memcmp(frame + 4, ap, 6) == 0 && memcmp(frame + 10, self, 6) == 0
           && memcmp(frame + 16, ap, 6) == 0, "authentication request addressed to the access point");
    EXPECT(D11Le16(frame + 22) == (12 << 4) && D11Le16(frame + 24) == 0 && D11Le16(frame + 26) == 1,
           "sequence number, open system, transaction 1");

    memset(reply, 0, sizeof(reply));
    reply[0] = D11_AUTH;
    memcpy(reply + 4, self, 6);
    memcpy(reply + 10, ap, 6);
    memcpy(reply + 16, ap, 6);
    reply[26] = 2;
    EXPECT(D11ParseAuth(reply, 30, ap, self) == 0, "authentication reply, status 0");
    reply[28] = 17;
    EXPECT(D11ParseAuth(reply, 30, ap, self) == 17, "authentication refused, status 17 is reported");
    EXPECT(D11ParseAuth(reply, 30, other, self) == -1 && D11ParseAuth(reply, 30, ap, other) == -1,
           "a reply from or to someone else is not ours");
    reply[26] = 1;
    EXPECT(D11ParseAuth(reply, 30, ap, self) == -1 && D11ParseAuth(reply, 20, ap, self) == -1,
           "wrong transaction number or a short frame");

    r = MakeRsn(rsn, 2, 0);
    n = MakeBeacon(frame, "Home", 11, rsn, r);
    D11ParseBeacon(frame, n, &bss);
    n = D11BuildAssocReq(frame, ap, self, 13, &bss, rsn, r);
    EXPECT(frame[0] == 0x00 && D11Le16(frame + 24) == (D11_CAP_ESS | D11_CAP_SHORT_SLOT | D11_CAP_PRIVACY),
           "association request with the access point's privacy bit");
    EXPECT(frame[28] == 0 && frame[29] == 4 && memcmp(frame + 30, "Home", 4) == 0, "network name element");
    EXPECT(frame[34] == 1 && frame[35] == 8 && frame[36] == 0x82, "first eight rates");
    EXPECT(frame[44] == 50 && frame[45] == 4 && frame[46] == 0x30, "the other rates as extended rates");
    EXPECT(frame[50] == 48 && n == 50 + r, "the RSN element, as given, ends the frame");
    for (i = 0; i < 6; i++) {
        EXPECT(frame[4 + i] == ap[i] && frame[10 + i] == self[i], "association request addresses");
    }

    memset(reply, 0, sizeof(reply));
    reply[0] = D11_ASSOC_RESP;
    memcpy(reply + 4, self, 6);
    memcpy(reply + 10, ap, 6);
    memcpy(reply + 16, ap, 6);
    reply[26] = 0;
    reply[28] = 0x05;
    reply[29] = 0xc0;                           /* association id 5, top bits set */
    EXPECT(D11ParseAssocResp(reply, 30, ap, self, &aid) == 0 && aid == 5, "association response, id 5");
    reply[26] = 1;
    EXPECT(D11ParseAssocResp(reply, 30, ap, self, &aid) == 1, "association refused, status 1");
    EXPECT(D11ParseAssocResp(reply, 29, ap, self, &aid) == -1, "a short response");

    n = D11BuildNull(frame, ap, self, 15, TRUE);
    EXPECT(n == 24 && frame[0] == 0x48 && frame[1] == (D11_TO_DS | D11_POWER_MGMT), "a null frame that says we are asleep");
    n = D11BuildNull(frame, ap, self, 16, FALSE);
    EXPECT(frame[1] == D11_TO_DS && memcmp(frame + 4, ap, 6) == 0 && memcmp(frame + 10, self, 6) == 0, "a null frame that says we are awake");
    n = D11BuildDeauth(frame, ap, self, 14, 3);
    EXPECT(n == 26 && frame[0] == 0xc0 && D11Le16(frame + 24) == 3, "deauthentication with its reason");
}

static void TestData(void)
{
    UCHAR frame[200];
    static const UCHAR payload[5] = { 1, 2, 3, 4, 5 };
    D11_PAYLOAD got;
    ULONG n;

    n = D11BuildData(frame, ap, self, other, 20, 0x0800, payload, 5, 0);
    EXPECT(n == 24 + 8 + 5 && frame[0] == 0x08 && frame[1] == D11_TO_DS, "data frame to the access point");
    EXPECT(memcmp(frame + 4, ap, 6) == 0 && memcmp(frame + 10, self, 6) == 0 && memcmp(frame + 16, other, 6) == 0,
           "address 1 is the access point, 2 us, 3 the final destination");
    EXPECT(frame[24] == 0xaa && frame[26] == 3 && frame[30] == 0x08 && frame[31] == 0x00, "LLC/SNAP with the ethertype");
    n = D11BuildData(frame, ap, self, other, 21, 0x0806, payload, 0, D11_POWER_MGMT);
    EXPECT((frame[1] & D11_POWER_MGMT) != 0 && n == 32, "the power-management bit can be set");

    /* The same frame as the access point would send it to us. */
    n = D11BuildData(frame, ap, self, other, 22, 0x0800, payload, 5, 0);
    frame[1] = D11_FROM_DS;
    memcpy(frame + 4, self, 6);                 /* destination */
    memcpy(frame + 10, ap, 6);                  /* bssid */
    memcpy(frame + 16, other, 6);               /* source */
    EXPECT(D11ParseData(frame, n, ap, &got) && got.ethertype == 0x0800 && got.payload_length == 5
           && memcmp(got.payload, payload, 5) == 0 && memcmp(got.source, other, 6) == 0
           && memcmp(got.destination, self, 6) == 0, "a data frame from the access point is read");
    EXPECT(!D11ParseData(frame, n, other, &got), "a data frame from another bssid is refused");
    frame[1] = D11_TO_DS;
    EXPECT(!D11ParseData(frame, n, ap, &got), "a frame going to the access point is not for us");
    frame[1] = D11_FROM_DS | D11_PROTECTED;
    EXPECT(D11ParseData(frame, n, ap, &got), "the protected bit is the caller's business (decrypted frames keep it)");
    frame[1] = D11_FROM_DS;
    frame[0] = D11_QOS_DATA;
    memmove(frame + 26, frame + 24, n - 24);    /* make room for the QoS control field */
    frame[24] = 0;
    frame[25] = 0;
    EXPECT(D11ParseData(frame, n + 2, ap, &got) && got.payload_length == 5, "a QoS data frame is read past its QoS field");
    frame[24] = 0x80;
    EXPECT(!D11ParseData(frame, n + 2, ap, &got), "an aggregate (A-MSDU) is refused");
    frame[24] = 0;
    frame[0] = 0x48;                            /* null data */
    EXPECT(!D11ParseData(frame, n + 2, ap, &got), "a null data frame carries nothing");
    EXPECT(!D11ParseData(frame, 20, ap, &got), "a short frame is refused");
}

/* What the card hands over: padding after the header, and the check sum at the
 * end only when its mode leaves it there. */
static void TestTrim(void)
{
    UCHAR frame[64], card[80], out[80];
    ULONG n, trimmed;

    /* An authentication reply, as a listening card gives it (with 4 bytes of
     * check sum) and as a station may (without). */
    n = D11BuildAuth(frame, ap, self, 3);
    D11Header(frame, D11_AUTH, 0, self, ap, ap, 3);
    *(USHORT *)(frame + D11_HEADER + 2) = 2;
    memcpy(card, frame, n);
    memset(card + n, 0x5a, 4);
    trimmed = D11TrimReceived(out, card, n + 4, D11_HEADER, FALSE, 4);
    EXPECT(trimmed == n && D11ParseAuth(out, trimmed, ap, self) == 0,
           "the reply with its check sum left on is read");
    trimmed = D11TrimReceived(out, frame, n, D11_HEADER, FALSE, 0);
    EXPECT(trimmed == n && D11ParseAuth(out, trimmed, ap, self) == 0,
           "and the reply whose check sum the card removed is not cut short");

    /* Padding between a QoS header and its body. */
    {
        static const UCHAR body[8] = { 0xaa, 0xaa, 3, 0, 0, 0, 0x08, 0x06 };

        memset(card, 0, sizeof(card));
        D11Header(card, D11_QOS_DATA, D11_FROM_DS, self, ap, other, 4);
        memcpy(card + D11_HEADER + 4, body, sizeof(body));
        trimmed = D11TrimReceived(out, card, D11_HEADER + 4 + 8,
                                  D11_HEADER + 2, TRUE, 4);
        EXPECT(trimmed == D11_HEADER + 2 + 8 &&
               memcmp(out + D11_HEADER + 2, body, 8) == 0,
               "padding is removed and a data frame is not cut");
    }

    /* The check sum itself: CRC-32 of 30 counting bytes, from Python's zlib. */
    {
        int i;

        for (i = 0; i < 30; i++) {
            card[i] = (UCHAR)i;
        }
        card[30] = 0x58;
        card[31] = 0x5f;
        card[32] = 0x66;
        card[33] = 0xc5;
        EXPECT(D11HasFcs(card, 34), "a frame ending in its check sum");
        card[3] ^= 1;
        EXPECT(!D11HasFcs(card, 34), "a frame that does not");
        EXPECT(!D11HasFcs(card, 6), "too short to have one");
    }
}

int main(void)
{
    TestBeacon();
    TestAuthAssoc();
    TestData();
    TestTrim();
    printf("%s: %d passed, %d failed\n", g_failed ? "FAILED" : "ALL PASSED", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
