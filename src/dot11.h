/*
 * 802.11 frames as a station sees them: parsing what an access point sends and
 * building what a station sends. Pure functions on byte buffers, no hardware, so
 * that test\dot11_test.c can check them on any machine.
 *
 * Frames here have no checksum at the end: whoever receives a frame from the
 * card removes its trailing 4-byte FCS before calling these.
 */
#pragma once

#define D11_HEADER           24     /* three-address header, no QoS field */

/* First byte of the frame control field (management frames, subtype << 4). */
#define D11_ASSOC_REQ        0x00
#define D11_ASSOC_RESP       0x10
#define D11_PROBE_RESP       0x50
#define D11_BEACON           0x80
#define D11_DISASSOC         0xa0
#define D11_AUTH             0xb0
#define D11_DEAUTH           0xc0
#define D11_DATA             0x08
#define D11_QOS_DATA         0x88
#define D11_PROBE_REQ        0x40
#define D11_ACTION           0xd0

/* Elements. */
#define D11_ELEM_SSID        0
#define D11_ELEM_RATES       1
#define D11_ELEM_DS          3
#define D11_ELEM_HT_CAP      45
#define D11_ELEM_RSN         48
#define D11_ELEM_EXT_RATES   50
#define D11_ELEM_HT_OP       61
#define D11_ELEM_VENDOR      221

/* Second byte of the frame control field. */
#define D11_TO_DS            0x01
#define D11_FROM_DS          0x02
#define D11_RETRY            0x08
#define D11_POWER_MGMT       0x10
#define D11_PROTECTED        0x40

/* Capability information bits. */
#define D11_CAP_ESS          0x0001
#define D11_CAP_PRIVACY      0x0010
#define D11_CAP_SHORT_PRE    0x0020
#define D11_CAP_SHORT_SLOT   0x0400

#define D11_MAX_RATES        16

typedef struct {
    UCHAR bssid[6];
    char ssid[33];
    int ssid_length;
    int channel;                /* from the DS parameter set; 0 if absent */
    USHORT capabilities;
    USHORT beacon_interval;
    BOOL privacy;               /* the capability bit: encryption in use */
    BOOL rsn;                   /* an RSN element (WPA2 or WPA3) */
    BOOL wpa1;                  /* the old vendor WPA element */
    BOOL psk;                   /* the network accepts a pre-shared key */
    BOOL sae;                   /* the network accepts WPA3-SAE */
    BOOL eap;                   /* a user name and password (802.1X) */
    BOOL pmf_required;
    BOOL pmf_capable;
    BOOL ht;                    /* an HT capabilities element */
    BOOL ccmp;                  /* RSN pairwise ciphers include CCMP-128 */
    BOOL group_ccmp;            /* RSN group cipher is CCMP-128 */
    UCHAR rates[D11_MAX_RATES]; /* supported + extended supported, raw bytes */
    int rate_count;
} BSS_INFO;

static USHORT D11Le16(const UCHAR *p)
{
    return (USHORT)(p[0] | (p[1] << 8));
}

/* The element with the given id in a run of elements, or NULL. */
static const UCHAR *D11FindElement(const UCHAR *elements, ULONG length,
                                   UCHAR id, ULONG *found_length)
{
    ULONG at = 0;

    while (at + 2 <= length) {
        ULONG n = elements[at + 1];

        if (at + 2 + n > length) {
            return NULL;
        }
        if (elements[at] == id) {
            *found_length = n;
            return elements + at + 2;
        }
        at += 2 + n;
    }
    return NULL;
}

static void D11ParseRsn(const UCHAR *e, ULONG n, BSS_INFO *bss)
{
    ULONG at = 2;               /* version */
    ULONG count, i;
    USHORT caps;

    bss->rsn = TRUE;
    if (n < 8) {
        return;
    }
    bss->group_ccmp = e[at] == 0x00 && e[at + 1] == 0x0f && e[at + 2] == 0xac &&
                      e[at + 3] == 4;
    at += 4;                    /* group cipher */
    count = D11Le16(e + at);
    at += 2;
    for (i = 0; i < count && at + 4 <= n; i++, at += 4) {
        if (e[at] == 0x00 && e[at + 1] == 0x0f && e[at + 2] == 0xac &&
            e[at + 3] == 4) {
            bss->ccmp = TRUE;
        }
    }
    if (at + 2 > n) {
        return;
    }
    count = D11Le16(e + at);
    at += 2;
    for (i = 0; i < count && at + 4 <= n; i++, at += 4) {
        if (e[at] == 0x00 && e[at + 1] == 0x0f && e[at + 2] == 0xac) {
            if (e[at + 3] == 1) {
                bss->eap = TRUE;
            } else if (e[at + 3] == 2 || e[at + 3] == 6) {
                bss->psk = TRUE;
            } else if (e[at + 3] == 8) {
                bss->sae = TRUE;
            }
        }
    }
    if (at + 2 <= n) {
        caps = D11Le16(e + at);
        bss->pmf_required = (caps & 0x0040) != 0;
        bss->pmf_capable = (caps & 0x0080) != 0;
    }
}

/* Reads a beacon or probe response (without its checksum). */
static BOOL D11ParseBeacon(const UCHAR *frame, ULONG length, BSS_INFO *bss)
{
    const UCHAR *elements;
    const UCHAR *e;
    ULONG n, left;
    ULONG at = 0;

    memset(bss, 0, sizeof(*bss));
    if (length < D11_HEADER + 12 ||
        (frame[0] != D11_BEACON && frame[0] != D11_PROBE_RESP)) {
        return FALSE;
    }
    memcpy(bss->bssid, frame + 16, 6);
    bss->beacon_interval = D11Le16(frame + D11_HEADER + 8);
    bss->capabilities = D11Le16(frame + D11_HEADER + 10);
    bss->privacy = (bss->capabilities & D11_CAP_PRIVACY) != 0;
    elements = frame + D11_HEADER + 12;
    left = length - (D11_HEADER + 12);

    e = D11FindElement(elements, left, 0, &n);
    if (e != NULL && n <= 32) {
        memcpy(bss->ssid, e, n);
        bss->ssid_length = (int)n;
    }
    e = D11FindElement(elements, left, 3, &n);
    if (e != NULL && n == 1) {
        bss->channel = e[0];
    }
    e = D11FindElement(elements, left, 1, &n);
    if (e != NULL) {
        ULONG k;

        for (k = 0; k < n && bss->rate_count < D11_MAX_RATES; k++) {
            bss->rates[bss->rate_count++] = e[k];
        }
    }
    e = D11FindElement(elements, left, 50, &n);
    if (e != NULL) {
        ULONG k;

        for (k = 0; k < n && bss->rate_count < D11_MAX_RATES; k++) {
            bss->rates[bss->rate_count++] = e[k];
        }
    }
    e = D11FindElement(elements, left, 45, &n);
    bss->ht = e != NULL;
    e = D11FindElement(elements, left, 48, &n);
    if (e != NULL) {
        D11ParseRsn(e, n, bss);
    }
    /* The old WPA element is a vendor element, of which there may be several. */
    while (at + 2 <= left) {
        ULONG len = elements[at + 1];

        if (at + 2 + len > left) {
            break;
        }
        if (elements[at] == 221 && len >= 4 &&
            elements[at + 2] == 0x00 && elements[at + 3] == 0x50 &&
            elements[at + 4] == 0xf2 && elements[at + 5] == 1) {
            bss->wpa1 = TRUE;
        }
        at += 2 + len;
    }
    return TRUE;
}

static void D11Header(UCHAR *f, UCHAR type, UCHAR flags, const UCHAR *a1,
                      const UCHAR *a2, const UCHAR *a3, USHORT sequence)
{
    memset(f, 0, D11_HEADER);
    f[0] = type;
    f[1] = flags;
    memcpy(f + 4, a1, 6);
    memcpy(f + 10, a2, 6);
    memcpy(f + 16, a3, 6);
    *(USHORT *)(f + 22) = (USHORT)((sequence & 0xfff) << 4);
}

/* Open-system authentication, first message (or the reply to one). */
static ULONG D11BuildAuth(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                          USHORT sequence)
{
    D11Header(f, D11_AUTH, 0, bssid, self, bssid, sequence);
    *(USHORT *)(f + D11_HEADER) = 0;            /* open system */
    *(USHORT *)(f + D11_HEADER + 2) = 1;        /* transaction 1 */
    *(USHORT *)(f + D11_HEADER + 4) = 0;        /* status */
    return D11_HEADER + 6;
}

/* The status of an authentication reply, or -1 if the frame is not one for us
 * from this access point. */
static int D11ParseAuth(const UCHAR *f, ULONG length, const UCHAR *bssid,
                        const UCHAR *self)
{
    if (length < D11_HEADER + 6 || f[0] != D11_AUTH ||
        memcmp(f + 4, self, 6) != 0 || memcmp(f + 10, bssid, 6) != 0) {
        return -1;
    }
    if (D11Le16(f + D11_HEADER) != 0 || D11Le16(f + D11_HEADER + 2) != 2) {
        return -1;
    }
    return D11Le16(f + D11_HEADER + 4);
}

static UCHAR *D11PutElement(UCHAR *p, UCHAR id, const UCHAR *data, UCHAR n)
{
    *p++ = id;
    *p++ = n;
    memcpy(p, data, n);
    return p + n;
}

/* An association request: the network name, the rates the access point
 * announced, and optionally an RSN element (copied as is, with its header). */
static ULONG D11BuildAssocReq(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                              USHORT sequence, const BSS_INFO *bss,
                              const UCHAR *rsn, ULONG rsn_length)
{
    UCHAR *p = f + D11_HEADER;
    USHORT caps = D11_CAP_ESS | D11_CAP_SHORT_SLOT |
                  (bss->privacy ? D11_CAP_PRIVACY : 0);
    int first = bss->rate_count < 8 ? bss->rate_count : 8;

    D11Header(f, D11_ASSOC_REQ, 0, bssid, self, bssid, sequence);
    *(USHORT *)p = caps;
    p += 2;
    *(USHORT *)p = 10;                          /* listen interval */
    p += 2;
    p = D11PutElement(p, 0, (const UCHAR *)bss->ssid, (UCHAR)bss->ssid_length);
    p = D11PutElement(p, 1, bss->rates, (UCHAR)first);
    if (bss->rate_count > first) {
        p = D11PutElement(p, 50, bss->rates + first,
                          (UCHAR)(bss->rate_count - first));
    }
    if (rsn != NULL && rsn_length > 0) {
        memcpy(p, rsn, rsn_length);
        p += rsn_length;
    }
    return (ULONG)(p - f);
}

/* The status of an association response; -1 if it is not one for us. The
 * association id (without its two top bits) is stored when it is given. */
static int D11ParseAssocResp(const UCHAR *f, ULONG length, const UCHAR *bssid,
                             const UCHAR *self, USHORT *aid)
{
    if (length < D11_HEADER + 6 || f[0] != D11_ASSOC_RESP ||
        memcmp(f + 4, self, 6) != 0 || memcmp(f + 10, bssid, 6) != 0) {
        return -1;
    }
    if (aid != NULL) {
        *aid = (USHORT)(D11Le16(f + D11_HEADER + 4) & 0x3fff);
    }
    return D11Le16(f + D11_HEADER + 2);
}

/* A null data frame to the access point: carries nothing, and tells it with the
 * power-management bit that we are asleep (it then keeps our frames) or awake. */
static ULONG D11BuildNull(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                          USHORT sequence, BOOL asleep)
{
    D11Header(f, 0x48, (UCHAR)(D11_TO_DS | (asleep ? D11_POWER_MGMT : 0)),
              bssid, self, bssid, sequence);
    return D11_HEADER;
}

static ULONG D11BuildDeauth(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                            USHORT sequence, USHORT reason)
{
    D11Header(f, D11_DEAUTH, 0, bssid, self, bssid, sequence);
    *(USHORT *)(f + D11_HEADER) = reason;
    return D11_HEADER + 2;
}

/* A data frame from this station to the access point, carrying one Ethernet
 * payload with its LLC/SNAP header. `flags` may add the power-management bit. */
static ULONG D11BuildData(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                          const UCHAR *destination, USHORT sequence,
                          USHORT ethertype, const UCHAR *payload,
                          ULONG payload_length, UCHAR extra_flags)
{
    UCHAR *p = f + D11_HEADER;

    D11Header(f, D11_DATA, (UCHAR)(D11_TO_DS | extra_flags), bssid, self,
              destination, sequence);
    *p++ = 0xaa;                                /* LLC: SNAP */
    *p++ = 0xaa;
    *p++ = 0x03;
    *p++ = 0x00;                                /* OUI: encapsulated Ethernet */
    *p++ = 0x00;
    *p++ = 0x00;
    *p++ = (UCHAR)(ethertype >> 8);
    *p++ = (UCHAR)ethertype;
    memcpy(p, payload, payload_length);
    return (ULONG)(D11_HEADER + 8 + payload_length);
}

typedef struct {
    UCHAR destination[6];
    UCHAR source[6];
    USHORT ethertype;
    const UCHAR *payload;
    ULONG payload_length;
} D11_PAYLOAD;

/* A frame as the card hands it over, made into the frame that was sent: the two
 * padding bytes it may put after the header (`header` bytes, which includes the
 * CCMP header of a frame it decrypted) are taken out, and so are the `trailer`
 * bytes of check sum it left at the end of a management frame, which would
 * otherwise be read as an element. The card says how many it left; in station
 * mode it may have removed them all already. Returns the new length. */
static ULONG D11TrimReceived(UCHAR *out, const UCHAR *frame, ULONG length,
                             ULONG header, BOOL padded, ULONG trailer)
{
    ULONG n = length;

    memcpy(out, frame, length);
    if (padded && header != 0 && header + 2 <= length) {
        memmove(out + header, out + header + 2, length - header - 2);
        n -= 2;
    }
    /* Data frames carry their own lengths inside. */
    if ((out[0] & 0x0c) == 0 && n >= D11_HEADER + trailer) {
        n -= trailer;
    }
    return n;
}

/* Does the frame end with its own frame check sequence (CRC-32, least byte
 * first)? Whether the card leaves it there depends on its mode. */
static BOOL D11HasFcs(const UCHAR *frame, ULONG length)
{
    static ULONG table[256];
    ULONG crc = 0xffffffff, stored, i;

    if (length < 14) {
        return FALSE;
    }
    if (table[1] == 0) {
        for (i = 0; i < 256; i++) {
            ULONG c = i;
            int k;

            for (k = 0; k < 8; k++) {
                c = (c & 1) ? (c >> 1) ^ 0xedb88320u : c >> 1;
            }
            table[i] = c;
        }
    }
    for (i = 0; i < length - 4; i++) {
        crc = (crc >> 8) ^ table[(crc ^ frame[i]) & 0xff];
    }
    stored = (ULONG)frame[length - 4] | ((ULONG)frame[length - 3] << 8) |
             ((ULONG)frame[length - 2] << 16) |
             ((ULONG)frame[length - 1] << 24);
    return stored == (crc ^ 0xffffffff);
}

/* ---- what the link (link.h) needs beyond the first experiments ---------- */

/* "Is the network `ssid` here?": a probe request to everyone on this channel. */
static ULONG D11BuildProbeReq(UCHAR *f, const UCHAR *self, USHORT sequence,
                              const char *ssid, ULONG ssid_length)
{
    static const UCHAR everyone[6] = { 255, 255, 255, 255, 255, 255 };
    static const UCHAR rates[8] = { 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18,
                                    0x24 };
    static const UCHAR more[4] = { 0x30, 0x48, 0x60, 0x6c };
    UCHAR *p = f + D11_HEADER;

    D11Header(f, D11_PROBE_REQ, 0, everyone, self, everyone, sequence);
    p = D11PutElement(p, D11_ELEM_SSID, (const UCHAR *)ssid,
                      (UCHAR)ssid_length);
    p = D11PutElement(p, D11_ELEM_RATES, rates, sizeof(rates));
    p = D11PutElement(p, D11_ELEM_EXT_RATES, more, sizeof(more));
    return (ULONG)(p - f);
}

/* What we say we can do as an HT (802.11n) station: 20 MHz only, two spatial
 * streams (MCS 0-15), short guard interval, one receive STBC stream, frames of
 * at most 3839 bytes, A-MPDUs up to 64 KiB. */
static UCHAR *D11PutHtCapabilities(UCHAR *p)
{
    UCHAR body[26] = { 0 };

    body[0] = 0x20 | 0x0c;              /* SGI 20; power save of the second
                                           stream: disabled */
    body[1] = 0x01;                     /* one RX STBC stream */
    body[2] = 0x03 | (5 << 2);          /* 64 KiB A-MPDU, 4 us spacing */
    body[3] = 0xff;                     /* MCS 0-7 */
    body[4] = 0xff;                     /* MCS 8-15 */
    return D11PutElement(p, D11_ELEM_HT_CAP, body, sizeof(body));
}

/* The Wi-Fi Multimedia element: without it an access point treats us as a
 * station that has no quality of service, which HT needs. */
static UCHAR *D11PutWmm(UCHAR *p)
{
    static const UCHAR body[7] = { 0x00, 0x50, 0xf2, 0x02, 0x00, 0x01, 0x00 };

    return D11PutElement(p, D11_ELEM_VENDOR, body, sizeof(body));
}

/* An association request that also announces HT and WMM. */
static ULONG D11BuildAssocReqHt(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                                USHORT sequence, const BSS_INFO *bss,
                                const UCHAR *rsn, ULONG rsn_length)
{
    ULONG n = D11BuildAssocReq(f, bssid, self, sequence, bss, rsn, rsn_length);
    UCHAR *p = D11PutHtCapabilities(f + n);

    p = D11PutWmm(p);
    return (ULONG)(p - f);
}

/* What the access point granted. */
typedef struct {
    int status;
    USHORT aid;
    BOOL ht;                    /* it answered with HT capabilities */
    BOOL wmm;
    UCHAR mcs[2];               /* it receives MCS 0-7 and 8-15 */
    BOOL sgi20;
    BOOL stbc;                  /* it receives STBC */
    UCHAR ampdu;                /* its A-MPDU parameters byte */
    UCHAR protection;           /* HT operation: 0 none ... 3 mixed */
} D11_ASSOC;

/* An association response for us from this access point, with the HT parts.
 * FALSE if it is not one. */
static BOOL D11ParseAssocFull(const UCHAR *f, ULONG length, const UCHAR *bssid,
                              const UCHAR *self, D11_ASSOC *out)
{
    USHORT aid = 0;
    int status = D11ParseAssocResp(f, length, bssid, self, &aid);
    const UCHAR *elements, *e;
    ULONG left, n, at = 0;

    if (status < 0) {
        return FALSE;
    }
    memset(out, 0, sizeof(*out));
    out->status = status;
    out->aid = aid;
    elements = f + D11_HEADER + 6;
    left = length - (D11_HEADER + 6);
    e = D11FindElement(elements, left, D11_ELEM_HT_CAP, &n);
    if (e != NULL && n >= 26) {
        out->ht = TRUE;
        out->sgi20 = (e[0] & 0x20) != 0;
        out->stbc = (e[1] & 0x03) != 0;
        out->ampdu = e[2];
        out->mcs[0] = e[3];
        out->mcs[1] = e[4];
    }
    e = D11FindElement(elements, left, D11_ELEM_HT_OP, &n);
    if (e != NULL && n >= 3) {
        out->protection = (UCHAR)(e[2] & 0x03);
    }
    while (at + 2 <= left) {            /* a vendor element: there may be many */
        ULONG len = elements[at + 1];

        if (at + 2 + len > left) {
            break;
        }
        if (elements[at] == D11_ELEM_VENDOR && len >= 5 &&
            elements[at + 2] == 0x00 && elements[at + 3] == 0x50 &&
            elements[at + 4] == 0xf2 && elements[at + 5] == 2) {
            out->wmm = TRUE;
        }
        at += 2 + len;
    }
    return TRUE;
}

/* A QoS data frame (traffic class 0, to be acknowledged) from this station to
 * the access point: what an HT station sends. */
static ULONG D11BuildQosData(UCHAR *f, const UCHAR *bssid, const UCHAR *self,
                             const UCHAR *destination, USHORT sequence,
                             USHORT ethertype, const UCHAR *payload,
                             ULONG payload_length, UCHAR extra_flags)
{
    UCHAR *p = f + D11_HEADER;

    D11Header(f, D11_QOS_DATA, (UCHAR)(D11_TO_DS | extra_flags), bssid, self,
              destination, sequence);
    *p++ = 0;                                   /* traffic class 0 */
    *p++ = 0;
    *p++ = 0xaa;
    *p++ = 0xaa;
    *p++ = 0x03;
    *p++ = 0x00;
    *p++ = 0x00;
    *p++ = 0x00;
    *p++ = (UCHAR)(ethertype >> 8);
    *p++ = (UCHAR)ethertype;
    memcpy(p, payload, payload_length);
    return (ULONG)(D11_HEADER + 2 + 8 + payload_length);
}

/* The answer "no" to an access point that wants to aggregate frames to us: we
 * take them one by one. `request` is the whole action frame; FALSE if it is not
 * an ADDBA request. */
static BOOL D11BuildAddbaDecline(UCHAR *f, ULONG *length, const UCHAR *request,
                                 ULONG request_length, const UCHAR *bssid,
                                 const UCHAR *self, USHORT sequence)
{
    UCHAR *p = f + D11_HEADER;
    const UCHAR *q = request + D11_HEADER;

    if (request_length < D11_HEADER + 9 || request[0] != D11_ACTION ||
        q[0] != 3 || q[1] != 0 || memcmp(request + 4, self, 6) != 0 ||
        memcmp(request + 10, bssid, 6) != 0) {
        return FALSE;
    }
    D11Header(f, D11_ACTION, 0, bssid, self, bssid, sequence);
    *p++ = 3;                                   /* block acknowledgement */
    *p++ = 1;                                   /* ADDBA response */
    *p++ = q[2];                                /* dialog token */
    *p++ = 37;                                  /* status: declined */
    *p++ = 0;
    *p++ = q[3];                                /* the parameters, back */
    *p++ = q[4];
    *p++ = q[5];                                /* timeout */
    *p++ = q[6];
    *length = (ULONG)(p - f);
    return TRUE;
}

/* A data frame from the access point to us (not encrypted) as an Ethernet
 * payload. FALSE if it is anything else (no data, not from the access point,
 * not LLC/SNAP, an aggregate). */
static BOOL D11ParseData(const UCHAR *f, ULONG length, const UCHAR *bssid,
                         D11_PAYLOAD *out)
{
    ULONG at = D11_HEADER;

    if (length < D11_HEADER + 8 || (f[0] & 0x0c) != 0x08 ||
        (f[1] & (D11_TO_DS | D11_FROM_DS)) != D11_FROM_DS ||
        memcmp(f + 10, bssid, 6) != 0) {
        return FALSE;
    }
    if ((f[0] & 0x80) != 0) {                   /* QoS data: two more bytes */
        if (length < D11_HEADER + 10 || (f[D11_HEADER] & 0x80) != 0) {
            return FALSE;                       /* A-MSDU bit */
        }
        at += 2;
    }
    if ((f[0] & 0x40) != 0) {                   /* no data (null) frames */
        return FALSE;
    }
    if (length < at + 8 || f[at] != 0xaa || f[at + 1] != 0xaa ||
        f[at + 2] != 0x03) {
        return FALSE;
    }
    memcpy(out->destination, f + 4, 6);
    memcpy(out->source, f + 16, 6);
    out->ethertype = (USHORT)((f[at + 6] << 8) | f[at + 7]);
    out->payload = f + at + 8;
    out->payload_length = length - (at + 8);
    return TRUE;
}

typedef void (*D11_PAYLOAD_SINK)(void *context, const D11_PAYLOAD *payload);

/* Every Ethernet payload of a data frame from the access point, one for a plain
 * frame, several for an aggregate (A-MSDU). With `decrypted` the card has taken
 * the encryption off but left the 8-byte CCMP header after the frame header
 * (and perhaps the check at the end, which the lengths inside ignore); a
 * protected frame the card did not decrypt is refused. Returns the number of
 * payloads given to `sink`. */
static int D11ForEachPayload(const UCHAR *f, ULONG length, const UCHAR *bssid,
                             BOOL decrypted, D11_PAYLOAD_SINK sink,
                             void *context)
{
    D11_PAYLOAD p;
    ULONG at = D11_HEADER;
    BOOL amsdu = FALSE;
    BOOL protected_frame;
    int count = 0;

    if (length < D11_HEADER + 8 || (f[0] & 0x0c) != 0x08 ||
        (f[0] & 0x40) != 0 ||                   /* no data (null) frames */
        (f[1] & (D11_TO_DS | D11_FROM_DS)) != D11_FROM_DS ||
        memcmp(f + 10, bssid, 6) != 0) {
        return 0;
    }
    protected_frame = (f[1] & D11_PROTECTED) != 0;
    if (protected_frame && !decrypted) {
        return 0;
    }
    if (f[0] & 0x80) {                          /* QoS data */
        if (length < at + 2 + 8) {
            return 0;
        }
        amsdu = (f[at] & 0x80) != 0;
        at += 2;
        if (f[1] & 0x80) {                      /* HT control field */
            at += 4;
        }
    }
    if (protected_frame) {
        at += 8;                                /* CCMP header */
    }
    if (length < at + 8) {
        return 0;
    }
    if (!amsdu || (f[at] == 0xaa && f[at + 1] == 0xaa && f[at + 2] == 0x03)) {
        /* A single frame, or a part of an aggregate the card already split. */
        if (f[at] != 0xaa || f[at + 1] != 0xaa || f[at + 2] != 0x03) {
            return 0;
        }
        memcpy(p.destination, f + 4, 6);
        memcpy(p.source, f + 16, 6);
        p.ethertype = (USHORT)((f[at + 6] << 8) | f[at + 7]);
        p.payload = f + at + 8;
        p.payload_length = length - (at + 8);
        sink(context, &p);
        return 1;
    }
    /* An aggregate: destination, source, length, then LLC/SNAP, each padded to
     * 4 bytes. */
    while (at + 14 + 8 <= length) {
        ULONG n = (ULONG)((f[at + 12] << 8) | f[at + 13]);

        if (n < 8 || at + 14 + n > length || f[at + 14] != 0xaa ||
            f[at + 15] != 0xaa || f[at + 16] != 0x03) {
            break;
        }
        memcpy(p.destination, f + at, 6);
        memcpy(p.source, f + at + 6, 6);
        p.ethertype = (USHORT)((f[at + 20] << 8) | f[at + 21]);
        p.payload = f + at + 14 + 8;
        p.payload_length = n - 8;
        sink(context, &p);
        count++;
        at += (14 + n + 3) & ~3u;
    }
    return count;
}
