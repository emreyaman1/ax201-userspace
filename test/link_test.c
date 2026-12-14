/*
 * Checks src\link.h against simulated access points: the radio and Windows are
 * stand-ins, the clock is the test's own. No hardware: build and run with
 *   cl /nologo /W4 /WX link_test.c bcrypt.lib && link_test.exe
 * or test\run.ps1.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/link.h"
#include "wpa_ap.h"
static void Expect(BOOL ok, const char *what);
#include "peap_server.h"

static int g_failed, g_passed;

#define EXPECT(cond, what) do { \
    if (cond) { g_passed++; } \
    else { g_failed++; printf("FAIL  %s (line %d)\n", what, __LINE__); } \
} while (0)

static void Expect(BOOL ok, const char *what)
{
    if (!ok) {
        g_failed++;
        printf("FAIL  %s (login server)\n", what);
    }
}

#define MAX_APS    3
#define QUEUE      256
#define SENT_MAX   2048

static const UCHAR STATION[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const UCHAR ROUTER_MAC[6] = { 0x02, 0x52, 0x00, 0x00, 0x00, 0x01 };
static const UCHAR HOST_MAC[6] = { 0x02, 0x66, 0x00, 0x00, 0x00, 0x09 };
static const UCHAR ROUTER_IP[4] = { 192, 168, 5, 1 };
static const UCHAR NEIGHBOUR_IP[4] = { 192, 168, 5, 77 };

typedef struct {
    BOOL present;
    UCHAR bssid[6];
    int channel, dbm;
    BOOL secured, ht, refuse_ht, silent, no_arp, no_dhcp, nak_renew;
    char passphrase[64];
    ULONG lease;
    UCHAR address[4];               /* what the DHCP server gives out */
    /* state */
    BOOL associated, keys, asleep;
    WPA_AP wpa;
    ULONG64 pn, group_pn;
    USHORT sequence;
    int msg4_to_drop;               /* message 4s to miss */
    int renews, naks, deauths_received;
    BOOL enterprise;                /* asks for a user name and password */
    BOOL asks_login;                /* waiting for EAPOL-Start */
    int eapol_starts;
} AP;

static SERVER g_server;             /* the login server behind the AP */
static PEAP_LOGIN g_account;        /* what it has on file */
static PEAP_TRUST g_trust;          /* what the station trusts */
static const WCHAR *g_password;     /* what the station types; NULL: none */

typedef struct {
    ULONG64 due;
    UCHAR frame[1600];
    ULONG length;
    int dbm;
    BOOL decrypted;
    int channel;                    /* heard only on this channel */
} FLYING;

static struct {
    ULONG64 now;
    AP ap[MAX_APS];
    FLYING queue[QUEUE];
    int head, tail;
    /* the stand-in radio */
    int channel;
    int joined;                     /* index of the AP, or -1 */
    BOOL listening, station, away, shared;
    BOOL pairwise_set, group_set;
    UCHAR pairwise[16], group[16];
    int group_id;
    int joins, leaves, scans, awdl_wide;
    int radio_dies;                 /* a join that fails, this many times */
    ULONG slow;                     /* ms a scan or a join takes */
    ULONG probe_delay;              /* extra ms before a probe response */
    /* what was sent */
    struct {
        UCHAR frame[1600];
        ULONG length;
        int kind;
        BOOL protect;
        int channel;
        ULONG64 at;
    } sent[SENT_MAX];
    int sent_count;
    /* the host */
    DHCP_REPLY lease;
    int addresses, delivered, online, offline, failed;
    char last_detail[64];
    char failure[64];               /* the detail of the last "failed" */
    UCHAR delivered_dst[4];
    int uplink_seen;                /* IPv4 packets the router got from us */
} w;

static void AddFlying(const UCHAR *frame, ULONG length, int channel, int dbm,
                      BOOL decrypted, ULONG delay)
{
    FLYING *f = &w.queue[w.tail];

    f->due = w.now + delay;
    memcpy(f->frame, frame, length);
    f->length = length;
    f->dbm = dbm;
    f->decrypted = decrypted;
    f->channel = channel;
    w.tail = (w.tail + 1) % QUEUE;
}

/* ---- the access points ------------------------------------------------- */

static void ApBeacon(AP *ap, UCHAR type, UCHAR *f, ULONG *length)
{
    static const UCHAR rates[8] = { 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18,
                                    0x24 };
    static const UCHAR ext[4] = { 0x30, 0x48, 0x60, 0x6c };
    static const UCHAR everyone[6] = { 255, 255, 255, 255, 255, 255 };
    UCHAR *p = f + D11_HEADER + 12;
    UCHAR ds = (UCHAR)ap->channel;

    D11Header(f, type, 0, type == D11_BEACON ? everyone : STATION, ap->bssid,
              ap->bssid, ap->sequence++);
    memset(f + D11_HEADER, 0, 12);
    *(USHORT *)(f + D11_HEADER + 8) = 100;
    *(USHORT *)(f + D11_HEADER + 10) =
        (USHORT)(D11_CAP_ESS | D11_CAP_SHORT_SLOT |
                 (ap->secured ? D11_CAP_PRIVACY : 0));
    p = D11PutElement(p, 0, (const UCHAR *)"lab", 3);
    p = D11PutElement(p, 1, rates, 8);
    p = D11PutElement(p, 3, &ds, 1);
    p = D11PutElement(p, 50, ext, 4);
    if (ap->secured) {
        memcpy(p, ap->enterprise ? WPA_RSN_IE_8021X : WPA_RSN_IE,
               sizeof(WPA_RSN_IE));
        p += sizeof(WPA_RSN_IE);
    }
    if (ap->ht) {
        UCHAR body[26] = { 0 };

        body[3] = 0xff;
        body[4] = 0xff;
        p = D11PutElement(p, 45, body, 26);
    }
    *length = (ULONG)(p - f);
}

/* A data frame from the access point with an Ethernet payload. */
static ULONG ApData(AP *ap, UCHAR *f, const UCHAR *to, const UCHAR *source,
                    USHORT ethertype, const UCHAR *payload, ULONG length,
                    BOOL protect, int key_id)
{
    UCHAR *p = f + D11_HEADER;

    D11Header(f, D11_DATA, (UCHAR)(D11_FROM_DS | (protect ? D11_PROTECTED : 0)),
              to, ap->bssid, source, ap->sequence++);
    if (protect) {
        ULONG64 pn = (to[0] & 1) ? ++ap->group_pn : ++ap->pn;

        *p++ = (UCHAR)pn;
        *p++ = (UCHAR)(pn >> 8);
        *p++ = 0;
        *p++ = (UCHAR)(0x20 | (key_id << 6));
        *p++ = (UCHAR)(pn >> 16);
        *p++ = (UCHAR)(pn >> 24);
        *p++ = (UCHAR)(pn >> 32);
        *p++ = (UCHAR)(pn >> 40);
    }
    *p++ = 0xaa;
    *p++ = 0xaa;
    *p++ = 0x03;
    *p++ = 0;
    *p++ = 0;
    *p++ = 0;
    *p++ = (UCHAR)(ethertype >> 8);
    *p++ = (UCHAR)ethertype;
    memcpy(p, payload, length);
    return (ULONG)(p - f) + length;
}

static void ApSendData(AP *ap, const UCHAR *to, const UCHAR *source,
                       USHORT ethertype, const UCHAR *payload, ULONG length,
                       ULONG delay)
{
    UCHAR f[1600];
    BOOL group = (to[0] & 1) != 0;
    ULONG n = ApData(ap, f, to, source, ethertype, payload, length, ap->keys,
                     group ? ap->wpa.gtk_id : 0);

    AddFlying(f, n, ap->channel, ap->dbm, ap->keys, delay);
}

static void ApSendEapol(AP *ap, const UCHAR *packet, ULONG length, ULONG delay)
{
    ApSendData(ap, STATION, ap->bssid, 0x888e, packet, length, delay);
}

/* An EAP packet from the AP, in its EAPOL wrapping. */
static void ApSendEap(AP *ap, const UCHAR *eap, ULONG length, ULONG delay)
{
    UCHAR frame[600] = { 2, 0 };

    frame[2] = (UCHAR)(length >> 8);
    frame[3] = (UCHAR)length;
    memcpy(frame + 4, eap, length);
    ApSendEapol(ap, frame, 4 + length, delay);
}

/* The station's EAPOL-Start and EAP responses. */
static void ApLogin(AP *ap, const UCHAR *payload, ULONG length)
{
    static const UCHAR identity[5] = { EAP_REQUEST, 1, 0, 5,
                                       EAP_TYPE_IDENTITY };
    static UCHAR next[PEAP_PACKET];
    ULONG n;

    if (length < 4) {
        return;
    }
    if (payload[1] == 1) {                      /* EAPOL-Start */
        ap->eapol_starts++;
        if (ap->asks_login) {
            ap->asks_login = FALSE;
            g_server.id = 1;
            ApSendEap(ap, identity, sizeof(identity), 3);
        }
        return;
    }
    n = ServerStep(&g_server, payload + 4, length - 4, next);
    if (n == 0) {
        return;
    }
    ApSendEap(ap, next, n, 3);
    if (next[0] == EAP_SUCCESS) {
        UCHAR message[300];

        WpaApStart(&ap->wpa, g_server.msk, ap->bssid, STATION);
        ap->wpa.enterprise = TRUE;
        n = WpaApMessage1(&ap->wpa, message);
        ApSendEapol(ap, message, n, 12);
    }
}

static void ApDhcp(AP *ap, const UCHAR *dhcp, ULONG length)
{
    UCHAR reply[400] = { 0 }, udp[420], packet[460];
    UCHAR *p;
    UCHAR type = 0;
    ULONG at = 240, u, n, xid = NetBe32(dhcp + 4);
    BOOL renew = (dhcp[12] | dhcp[13] | dhcp[14] | dhcp[15]) != 0;
    static const UCHAR dns[4] = { 192, 168, 5, 53 };
    static const UCHAR mask[4] = { 255, 255, 255, 0 };
    static const UCHAR broadcast_ip[4] = { 255, 255, 255, 255 };
    static const UCHAR everyone[6] = { 255, 255, 255, 255, 255, 255 };

    while (at < length && dhcp[at] != 255) {
        if (dhcp[at] == 53) {
            type = dhcp[at + 2];
        }
        at += 2 + dhcp[at + 1];
    }
    if (ap->no_dhcp) {
        return;
    }
    reply[0] = 2;
    reply[1] = 1;
    reply[2] = 6;
    NetPutBe32(reply + 4, xid);
    memcpy(reply + 16, ap->address, 4);
    memcpy(reply + 28, STATION, 6);
    memcpy(reply + 28, dhcp + 28, 6);
    NetPutBe32(reply + 236, 0x63825363);
    p = reply + 240;
    *p++ = 53;
    *p++ = 1;
    if (type == DHCP_DISCOVER) {
        *p++ = DHCP_OFFER;
    } else if (renew && ap->nak_renew) {
        *p++ = DHCP_NAK;
        ap->naks++;
    } else {
        *p++ = DHCP_ACK;
        if (renew) {
            ap->renews++;
        }
    }
    *p++ = 54;
    *p++ = 4;
    memcpy(p, ROUTER_IP, 4);
    p += 4;
    *p++ = 1;
    *p++ = 4;
    memcpy(p, mask, 4);
    p += 4;
    *p++ = 3;
    *p++ = 4;
    memcpy(p, ROUTER_IP, 4);
    p += 4;
    *p++ = 6;
    *p++ = 4;
    memcpy(p, dns, 4);
    p += 4;
    *p++ = 51;
    *p++ = 4;
    NetPutBe32(p, ap->lease);
    p += 4;
    *p++ = 255;
    n = (ULONG)(p - reply);
    u = NetBuildUdp(udp, 67, 68, reply, n);
    n = NetBuildIpv4(packet, ROUTER_IP, renew ? dhcp + 12 : broadcast_ip,
                     NET_PROTO_UDP, 1, udp, u);
    ApSendData(ap, renew ? STATION : everyone, ROUTER_MAC, 0x0800, packet, n,
               3);
}

static void ApArp(AP *ap, const UCHAR *source_mac, const UCHAR *p, ULONG length)
{
    NET_ARP arp;
    UCHAR reply[28];
    ULONG n;

    if (!NetParseArp(p, length, &arp) || arp.operation != 1 || ap->no_arp) {
        return;
    }
    if (memcmp(arp.target_ip, ROUTER_IP, 4) == 0) {
        n = NetBuildArp(reply, 2, ROUTER_MAC, ROUTER_IP, source_mac,
                        arp.sender_ip);
        ApSendData(ap, STATION, ROUTER_MAC, 0x0806, reply, n, 2);
    } else if (memcmp(arp.target_ip, NEIGHBOUR_IP, 4) == 0) {
        n = NetBuildArp(reply, 2, HOST_MAC, NEIGHBOUR_IP, source_mac,
                        arp.sender_ip);
        ApSendData(ap, STATION, HOST_MAC, 0x0806, reply, n, 2);
    }
}

/* One frame from the station, heard by the access point. */
static void ApHear(AP *ap, const UCHAR *f, ULONG length, BOOL protect)
{
    static const UCHAR zero[6] = { 0 };
    UCHAR out[600];
    ULONG n;

    UNREFERENCED_PARAMETER(zero);
    if (ap->silent || length < D11_HEADER) {
        return;
    }
    if (f[0] == D11_PROBE_REQ) {
        ApBeacon(ap, D11_PROBE_RESP, out, &n);
        AddFlying(out, n, ap->channel, ap->dbm, FALSE, 5 + w.probe_delay);
        return;
    }
    if (memcmp(f + 4, ap->bssid, 6) != 0) {
        return;
    }
    if (f[0] == D11_AUTH) {
        D11Header(out, D11_AUTH, 0, STATION, ap->bssid, ap->bssid,
                  ap->sequence++);
        *(USHORT *)(out + D11_HEADER) = 0;
        *(USHORT *)(out + D11_HEADER + 2) = 2;
        *(USHORT *)(out + D11_HEADER + 4) = 0;
        AddFlying(out, D11_HEADER + 6, ap->channel, ap->dbm, FALSE, 4);
        return;
    }
    if (f[0] == D11_ASSOC_REQ) {
        ULONG left = length - D11_HEADER - 4;
        ULONG found = 0;
        BOOL asks_ht =
            D11FindElement(f + D11_HEADER + 4, left, 45, &found) != NULL;
        UCHAR *p;

        D11Header(out, D11_ASSOC_RESP, 0, STATION, ap->bssid, ap->bssid,
                  ap->sequence++);
        *(USHORT *)(out + D11_HEADER) = D11_CAP_ESS;
        *(USHORT *)(out + D11_HEADER + 2) =
            (asks_ht && ap->refuse_ht) ? 18 : 0;
        *(USHORT *)(out + D11_HEADER + 4) = 0xc005;
        p = out + D11_HEADER + 6;
        if (ap->ht && asks_ht && !ap->refuse_ht) {
            UCHAR body[26] = { 0 };
            static const UCHAR wmm[7] = { 0x00, 0x50, 0xf2, 0x02, 0x01, 0x01,
                                          0x00 };

            body[0] = 0x20;
            body[2] = 0x17;
            body[3] = 0xff;
            body[4] = 0xff;
            p = D11PutElement(p, 45, body, 26);
            p = D11PutElement(p, 221, wmm, 7);
        }
        AddFlying(out, (ULONG)(p - out), ap->channel, ap->dbm, FALSE, 4);
        if (*(USHORT *)(out + D11_HEADER + 2) == 0) {
            ap->associated = TRUE;
            ap->keys = FALSE;
            ap->pn = ap->group_pn = 0;
            if (ap->enterprise) {
                ap->asks_login = TRUE;
                ServerStop(&g_server);
                ServerStart(&g_server, SERVER_HONEST, &g_account);
            } else if (ap->secured) {
                UCHAR pmk[32];
                UCHAR message[300];

                WpaPmk(ap->passphrase, (const UCHAR *)"lab", 3, pmk);
                WpaApStart(&ap->wpa, pmk, ap->bssid, STATION);
                n = WpaApMessage1(&ap->wpa, message);
                ApSendEapol(ap, message, n, 12);
            }
        }
        return;
    }
    if (f[0] == D11_DEAUTH) {
        ap->associated = FALSE;
        ap->deauths_received++;
        return;
    }
    if (f[0] == 0x48) {                         /* null data */
        ap->asleep = (f[1] & D11_POWER_MGMT) != 0;
        return;
    }
    if ((f[0] & 0x0c) == 0x08 && (f[1] & D11_TO_DS) && !(f[0] & 0x40)) {
        ULONG at = D11_HEADER + ((f[0] & 0x80) ? 2 : 0);
        USHORT ethertype;
        const UCHAR *payload;
        ULONG payload_length;
        const UCHAR *source = f + 10;

        if (length < at + 8 || f[at] != 0xaa) {
            return;
        }
        ethertype = (USHORT)((f[at + 6] << 8) | f[at + 7]);
        payload = f + at + 8;
        payload_length = length - at - 8;
        if (ap->keys && !protect && ethertype != 0x888e) {
            return;                             /* unencrypted data: dropped */
        }
        if (ethertype == 0x888e) {
            if (!ap->keys && protect) {
                return;                         /* it cannot read this */
            }
            if (ap->enterprise && payload_length >= 4 && payload[1] != 3) {
                ApLogin(ap, payload, payload_length);
                return;
            }
            if (WpaApCheck2(&ap->wpa, payload, payload_length)) {
                UCHAR message[300];

                n = WpaApMessage3(&ap->wpa, message);
                ApSendEapol(ap, message, n, 3);
                return;
            }
            if (WpaApCheck4(&ap->wpa, payload, payload_length)) {
                if (ap->msg4_to_drop > 0) {
                    UCHAR message[300];

                    ap->msg4_to_drop--;
                    n = WpaApMessage3(&ap->wpa, message);
                    ApSendEapol(ap, message, n, 100);
                    return;
                }
                ap->keys = TRUE;
                return;
            }
            return;
        }
        if (ethertype == 0x0806) {
            ApArp(ap, source, payload, payload_length);
            return;
        }
        if (ethertype == 0x0800 && payload_length >= 20) {
            if (payload[9] == NET_PROTO_UDP && payload_length >= 28 &&
                NetBe16(payload + 22) == 67) {
                ApDhcp(ap, payload + 28, payload_length - 28);
                return;
            }
            w.uplink_seen++;
        }
    }
}

/* ---- the stand-in radio -------------------------------------------------- */

static void Record(const UCHAR *frame, ULONG length, int kind, BOOL protect)
{
    if (w.sent_count < SENT_MAX && length <= sizeof(w.sent[0].frame)) {
        memcpy(w.sent[w.sent_count].frame, frame, length);
        w.sent[w.sent_count].length = length;
        w.sent[w.sent_count].kind = kind;
        w.sent[w.sent_count].protect = protect;
        w.sent[w.sent_count].channel = w.channel;
        w.sent[w.sent_count].at = w.now;
        w.sent_count++;
    }
}

static BOOL RadioScan(void *context, int channel, const UCHAR *probe,
                      ULONG length)
{
    UNREFERENCED_PARAMETER(context);
    w.now += w.slow;                /* restarting the card takes a while */
    w.channel = channel;
    w.listening = TRUE;
    w.station = FALSE;
    w.joined = -1;
    w.scans++;
    Record(probe, length, LINK_SEND_MANAGEMENT, FALSE);
    {
        int i;

        for (i = 0; i < MAX_APS; i++) {
            if (w.ap[i].present && w.ap[i].channel == channel) {
                ApHear(&w.ap[i], probe, length, FALSE);
            }
        }
    }
    return TRUE;
}

static BOOL RadioJoin(void *context, const BSS_INFO *bss, const UCHAR *own)
{
    int i;

    UNREFERENCED_PARAMETER(context);
    EXPECT(memcmp(own, STATION, 6) == 0 || w.joins > 0, "joins with our address");
    if (w.radio_dies > 0) {
        w.radio_dies--;
        return FALSE;
    }
    w.now += w.slow;
    w.joins++;
    w.joined = -1;
    for (i = 0; i < MAX_APS; i++) {
        if (w.ap[i].present && memcmp(w.ap[i].bssid, bss->bssid, 6) == 0) {
            w.joined = i;
        }
    }
    w.channel = bss->channel;
    w.listening = FALSE;
    w.station = TRUE;
    w.away = w.shared = FALSE;
    w.pairwise_set = w.group_set = FALSE;
    return TRUE;
}

static BOOL RadioAssociated(void *context, const BSS_INFO *bss,
                            const D11_ASSOC *assoc)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(bss);
    UNREFERENCED_PARAMETER(assoc);
    return TRUE;
}

static BOOL RadioSetKey(void *context, BOOL pairwise, int key_id,
                        const UCHAR *key)
{
    UNREFERENCED_PARAMETER(context);
    if (pairwise) {
        w.pairwise_set = TRUE;
        memcpy(w.pairwise, key, 16);
    } else {
        w.group_set = TRUE;
        w.group_id = key_id;
        memcpy(w.group, key, 16);
    }
    return TRUE;
}

static BOOL RadioSend(void *context, const UCHAR *frame, ULONG length, int kind,
                      BOOL protect)
{
    int i;

    UNREFERENCED_PARAMETER(context);
    Record(frame, length, kind, protect);
    if (w.listening) {
        for (i = 0; i < MAX_APS; i++) {
            if (w.ap[i].present && w.ap[i].channel == w.channel) {
                ApHear(&w.ap[i], frame, length, protect);
            }
        }
    } else if (w.joined >= 0 && w.ap[w.joined].channel == w.channel) {
        ApHear(&w.ap[w.joined], frame, length, protect);
    }
    return TRUE;
}

static BOOL RadioAway(void *context, int channel)
{
    UNREFERENCED_PARAMETER(context);
    w.channel = channel;
    w.away = TRUE;
    return TRUE;
}

static BOOL RadioHome(void *context)
{
    UNREFERENCED_PARAMETER(context);
    w.channel = w.ap[w.joined].channel;
    w.away = FALSE;
    return TRUE;
}

static BOOL RadioShare(void *context, BOOL on)
{
    UNREFERENCED_PARAMETER(context);
    w.shared = on;
    return TRUE;
}

static void RadioLeave(void *context)
{
    UNREFERENCED_PARAMETER(context);
    w.leaves++;
    w.station = FALSE;
    w.listening = FALSE;
    w.joined = -1;
}

/* ---- the host ------------------------------------------------------------ */

static void HostAddress(void *context, const DHCP_REPLY *lease)
{
    UNREFERENCED_PARAMETER(context);
    w.lease = *lease;
    w.addresses++;
}

static void HostDeliver(void *context, const UCHAR *packet, ULONG length)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(length);
    memcpy(w.delivered_dst, packet + 16, 4);
    w.delivered++;
}

static void HostState(void *context, int state, const char *detail)
{
    UNREFERENCED_PARAMETER(context);
    strncpy_s(w.last_detail, sizeof(w.last_detail), detail, _TRUNCATE);
    if (state == LINK_SAYS_ONLINE) {
        w.online++;
    } else if (state == LINK_SAYS_OFFLINE) {
        w.offline++;
    } else if (state == LINK_SAYS_FAILED) {
        w.failed++;
        strncpy_s(w.failure, sizeof(w.failure), detail, _TRUNCATE);
    }
}

/* ---- running time -------------------------------------------------------- */

static LINK g_link;

static int g_only_channel;
static int g_hint = 11;
static int g_extra;

static void Start(const char *passphrase)
{
    static const LINK_RADIO radio = { NULL, RadioScan, RadioJoin,
                                      RadioAssociated, RadioSetKey, RadioSend,
                                      RadioAway, RadioHome, RadioShare,
                                      RadioLeave };
    static const LINK_HOST host = { NULL, HostAddress, HostDeliver, HostState };
    LINK_CONFIG config;

    memset(&config, 0, sizeof(config));
    memcpy(config.ssid, "lab", 3);
    config.ssid_length = 3;
    config.secured = passphrase != NULL;
    if (passphrase != NULL) {
        WpaPmk(passphrase, (const UCHAR *)"lab", 3, config.pmk);
    }
    if (g_password != NULL) {
        config.secured = config.enterprise = TRUE;
        Account(&config.login, "student@school.test", g_password);
        config.trust = g_trust;
    }
    memcpy(config.own, STATION, 6);
    config.hint_channel = g_hint;
    if (g_extra != 0) {
        config.extra_channels[config.extra_count++] = g_extra;
    }
    config.only_channel = g_only_channel;
    LinkInit(&g_link, &radio, &host);
    LinkStart(&g_link, &config, w.now);
}

static void Fresh(void)
{
    int i;

    memset(&w, 0, sizeof(w));
    w.now = 100000;
    w.joined = -1;
    for (i = 0; i < MAX_APS; i++) {
        AP *ap = &w.ap[i];
        UCHAR bssid[6] = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0x00 };

        bssid[5] = (UCHAR)(i + 1);
        memcpy(ap->bssid, bssid, 6);
        ap->channel = 6;
        ap->dbm = -50;
        strcpy_s(ap->passphrase, sizeof(ap->passphrase), "correct horse battery");
        ap->lease = 86400;
        ap->address[0] = 192;
        ap->address[1] = 168;
        ap->address[2] = 5;
        ap->address[3] = 40;
    }
}

/* Passes `ms` milliseconds, 5 at a time: frames arrive when they are due, and
 * the station hears only what is on its own channel. */
static void Run(ULONG ms)
{
    ULONG64 end = w.now + ms;
    ULONG64 next_beacon = w.now;

    while (w.now < end) {
        w.now += 5;
        if (w.now >= next_beacon) {
            int i;

            next_beacon = w.now + 100;
            for (i = 0; i < MAX_APS; i++) {
                AP *ap = &w.ap[i];
                UCHAR f[600];
                ULONG n;

                if (ap->present && !ap->silent && ap->channel == w.channel &&
                    (w.listening || w.shared)) {
                    ApBeacon(ap, D11_BEACON, f, &n);
                    AddFlying(f, n, ap->channel, ap->dbm, FALSE, 1);
                }
            }
        }
        while (w.head != w.tail && w.queue[w.head].due <= w.now) {
            FLYING f = w.queue[w.head];

            w.head = (w.head + 1) % QUEUE;
            if (f.channel == w.channel) {
                LinkReceive(&g_link, f.frame, f.length, f.dbm, f.decrypted,
                            w.now);
            }
        }
        LinkTick(&g_link, w.now);
    }
}

static BOOL SentSince(int from, UCHAR type, int *index)
{
    int i;

    for (i = from; i < w.sent_count; i++) {
        if (w.sent[i].frame[0] == type) {
            if (index != NULL) {
                *index = i;
            }
            return TRUE;
        }
    }
    return FALSE;
}

/* An IPv4 packet from Windows to `destination`. */
static void FromWindows(const UCHAR *destination)
{
    UCHAR packet[60], payload[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    ULONG n = NetBuildIpv4(packet, w.lease.your_ip, destination, NET_PROTO_UDP,
                           9, payload, sizeof(payload));

    LinkSendIp(&g_link, packet, n, w.now);
}

/* The last data frame the station sent that carries IPv4. */
static int LastData(void)
{
    int i;

    for (i = w.sent_count - 1; i >= 0; i--) {
        const UCHAR *f = w.sent[i].frame;
        ULONG at = D11_HEADER + ((f[0] & 0x80) ? 2 : 0);

        if ((f[0] & 0x0c) == 0x08 && !(f[0] & 0x40) &&
            w.sent[i].length > at + 8 && f[at + 6] == 0x08 && f[at + 7] == 0) {
            return i;
        }
    }
    return -1;
}

/* ---- the scenarios ------------------------------------------------------- */

static void TestOpenShared(void)
{
    static const UCHAR internet[4] = { 1, 1, 1, 1 };
    static const UCHAR local_all[4] = { 192, 168, 5, 255 };
    static const UCHAR group_ip[4] = { 224, 0, 0, 251 };
    static const UCHAR broadcast_mac[6] = { 255, 255, 255, 255, 255, 255 };
    int i;

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].ht = TRUE;
    Start(NULL);
    Run(3000);
    EXPECT(LinkOnline(&g_link), "an open network on channel 6 is joined");
    EXPECT(g_link.shared && w.shared, "and shared with AWDL: no visits needed");
    EXPECT(w.online == 1 && w.addresses == 1 && w.lease.your_ip[3] == 40 &&
           w.lease.router[3] == 1 && w.lease.dns_count == 1,
           "Windows is given the lease");
    EXPECT(g_link.assoc.ht, "HT was negotiated");
    EXPECT(w.scans == 1, "channel 6 came first and was enough");

    FromWindows(internet);
    i = LastData();
    EXPECT(i >= 0 && memcmp(w.sent[i].frame + 16, ROUTER_MAC, 6) == 0 &&
           w.sent[i].frame[0] == D11_QOS_DATA && !w.sent[i].protect &&
           w.sent[i].kind == LINK_SEND_DATA,
           "a packet to the internet goes to the router, at a chosen rate");
    Run(20);
    EXPECT(w.uplink_seen == 1, "and the access point passes it on");
    FromWindows(local_all);
    i = LastData();
    EXPECT(i >= 0 && memcmp(w.sent[i].frame + 16, broadcast_mac, 6) == 0 &&
           w.sent[i].kind == LINK_SEND_GROUP, "a subnet broadcast is for all");
    FromWindows(group_ip);
    i = LastData();
    EXPECT(i >= 0 && w.sent[i].frame[16] == 0x01 && w.sent[i].frame[18] == 0x5e,
           "multicast goes to its group address");

    /* A neighbour: asked for with ARP first. */
    {
        int before = w.sent_count;
        ULONG dropped = g_link.dropped;

        FromWindows(NEIGHBOUR_IP);
        EXPECT(g_link.dropped == dropped + 1 && w.sent_count == before + 1,
               "the first packet to a neighbour asks for its address");
        Run(50);
        FromWindows(NEIGHBOUR_IP);
        i = LastData();
        EXPECT(i >= 0 && memcmp(w.sent[i].frame + 16, HOST_MAC, 6) == 0,
               "then goes straight to it");
    }

    /* Down: a packet from the internet reaches Windows. */
    {
        UCHAR packet[40], payload[4] = { 9, 9, 9, 9 };
        ULONG n = NetBuildIpv4(packet, internet, w.lease.your_ip, NET_PROTO_UDP,
                               1, payload, 4);

        ApSendData(&w.ap[0], STATION, ROUTER_MAC, 0x0800, packet, n, 1);
        Run(20);
        EXPECT(w.delivered == 1 &&
               memcmp(w.delivered_dst, w.lease.your_ip, 4) == 0,
               "a packet for us is given to Windows");
    }

    /* AirDrop does not need to move anything. */
    {
        int before = w.sent_count;

        LinkWake(&g_link, 30, w.now);
        EXPECT(!g_link.away && w.sent_count == before,
               "shared: a wake changes nothing");
    }

    /* A long quiet stay stays online thanks to the keepalive. */
    Run(60000);
    EXPECT(LinkOnline(&g_link) && w.offline == 0, "still online a minute later");
}

static void TestWpaSplit(void)
{
    static const UCHAR internet[4] = { 8, 8, 8, 8 };
    int i, before;

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].channel = 11;
    w.ap[0].secured = TRUE;
    w.ap[0].ht = TRUE;
    Start("correct horse battery");
    Run(4000);
    EXPECT(LinkOnline(&g_link), "a WPA2 network on channel 11 is joined");
    EXPECT(!g_link.shared && !w.shared, "split: AWDL is elsewhere");
    EXPECT(g_link.keys && w.pairwise_set && w.group_set,
           "both keys are installed");
    EXPECT(memcmp(w.pairwise, WPA_TK(w.ap[0].wpa.ptk), 16) == 0 &&
           memcmp(w.group, w.ap[0].wpa.gtk, 16) == 0 &&
           w.group_id == w.ap[0].wpa.gtk_id, "with the access point's keys");
    EXPECT(w.ap[0].keys, "and the access point accepted message 4");

    FromWindows(internet);
    i = LastData();
    EXPECT(i >= 0 && w.sent[i].protect && (w.sent[i].frame[1] & D11_PROTECTED),
           "data is sent encrypted");
    Run(20);
    EXPECT(w.uplink_seen == 1, "and gets through");

    /* A replayed frame is dropped. */
    {
        UCHAR packet[40], payload[4] = { 9, 9, 9, 9 }, frame[200];
        ULONG n = NetBuildIpv4(packet, internet, w.lease.your_ip, NET_PROTO_UDP,
                               1, payload, 4);
        ULONG f = ApData(&w.ap[0], frame, STATION, ROUTER_MAC, 0x0800, packet,
                         n, TRUE, 0);

        AddFlying(frame, f, 11, -50, TRUE, 1);
        AddFlying(frame, f, 11, -50, TRUE, 3);
        Run(30);
        EXPECT(w.delivered == 1, "the same packet number twice: delivered once");
        AddFlying(frame, f, 11, -50, FALSE, 1);
        Run(30);
        EXPECT(w.delivered == 1, "and an undecrypted one is refused");
    }

    /* A new group key. */
    {
        UCHAR message[300];
        ULONG n;

        w.ap[0].wpa.gtk[3] ^= 0x77;
        w.ap[0].wpa.gtk_id = 2;
        n = WpaApGroup1(&w.ap[0].wpa, message);
        ApSendEapol(&w.ap[0], message, n, 1);
        Run(100);
        EXPECT(w.group_id == 2 && memcmp(w.group, w.ap[0].wpa.gtk, 16) == 0,
               "a group rekey installs the new key");
    }

    /* AirDrop: a visit to channel 6 and back. */
    before = w.sent_count;
    LinkWake(&g_link, 10, w.now);
    EXPECT(g_link.away && w.away && w.channel == 6, "a wake moves to channel 6");
    EXPECT(SentSince(before, 0x48, &i) &&
           (w.sent[i].frame[1] & D11_POWER_MGMT) && w.sent[i].channel == 11,
           "after telling the access point we sleep");

    /* Nobody on AWDL's channel for a while: home, and the internet goes on. */
    {
        int peek = w.sent_count;

        LinkPeek(&g_link, TRUE, w.now);
        EXPECT(g_link.away && !w.away && w.channel == 11,
               "a peek goes home during the visit");
        EXPECT(SentSince(peek, 0x48, &i) &&
               !(w.sent[i].frame[1] & D11_POWER_MGMT), "saying we are awake");
        FromWindows(internet);
        EXPECT(LastData() >= 0 && w.sent[LastData()].channel == 11,
               "Windows' packets go meanwhile");
        peek = w.sent_count;
        LinkPeek(&g_link, FALSE, w.now);
        EXPECT(w.away && w.channel == 6 && SentSince(peek, 0x48, &i) &&
               (w.sent[i].frame[1] & D11_POWER_MGMT),
               "and goes back, asleep again");
    }
    before = w.sent_count;
    FromWindows(internet);
    EXPECT(w.sent_count == before, "nothing goes up while away");
    Run(8000);
    LinkAwdlSeen(&g_link, w.now);
    Run(3000);
    EXPECT(g_link.away, "AWDL still talking keeps us there");
    Run(6000);
    EXPECT(!g_link.away && w.channel == 11, "quiet: back home");
    EXPECT(SentSince(before, 0x48, &i) &&
           !(w.sent[i].frame[1] & D11_POWER_MGMT), "and says we are awake");
    Run(30000);
    EXPECT(LinkOnline(&g_link) && w.offline == 0, "the connection survived");
    FromWindows(internet);
    EXPECT(LastData() >= 0 && w.sent[LastData()].channel == 11,
           "and Windows' packets go again");

    /* However long the AWDL side talks, the visit has an end. */
    LinkWake(&g_link, 10, w.now);
    for (i = 0; i < 100 && g_link.away; i++) {
        Run(3000);
        LinkAwdlSeen(&g_link, w.now);
    }
    EXPECT(!g_link.away && i <= 82, "a visit ends after four minutes at most");

    /* A visit also ends while at home, and there is no peek without one. */
    LinkWake(&g_link, 5, w.now);
    LinkPeek(&g_link, TRUE, w.now);
    Run(30000);
    EXPECT(!g_link.away && !g_link.peeking && w.channel == 11 &&
           LinkOnline(&g_link) && w.offline == 0,
           "a visit that ends at home leaves the connection as it is");
    LinkPeek(&g_link, TRUE, w.now);
    EXPECT(!g_link.away && !g_link.peeking, "no peek without a visit");
}

static void TestMissedMessage4(void)
{
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    w.ap[0].msg4_to_drop = 1;
    Start("correct horse battery");
    Run(5000);
    EXPECT(LinkOnline(&g_link) && w.ap[0].keys,
           "message 4 lost once: message 3 again, answered unencrypted");
}

static void TestWrongPassword(void)
{
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    Start("something else");
    Run(40000);
    EXPECT(!LinkOnline(&g_link) && w.failed >= 1 &&
           strcmp(w.failure, "wrong password") == 0,
           "a wrong password is said to be wrong, after three tries");
}

static void TestNoNetwork(void)
{
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    Start(NULL);
    Run(30000);
    EXPECT(!LinkOnline(&g_link) && w.failed >= 1 &&
           strcmp(w.failure, "the network's security is not supported") == 0,
           "an open connection is never made to a network that wants a key");
    Fresh();
    Start(NULL);
    Run(30000);
    EXPECT(w.failed >= 1 &&
           strcmp(w.failure, "the network was not heard on 2.4 GHz") == 0,
           "no such network");
}

static void TestChoice(void)
{
    Fresh();
    w.ap[0].present = TRUE;     /* channel 6, weaker */
    w.ap[0].dbm = -70;
    w.ap[1].present = TRUE;     /* channel 11, stronger */
    w.ap[1].channel = 11;
    w.ap[1].dbm = -40;
    Start(NULL);
    Run(3000);
    EXPECT(LinkOnline(&g_link) && g_link.bss.channel == 6,
           "a loud enough access point on channel 6 is preferred");

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].dbm = -85;
    w.ap[1].present = TRUE;
    w.ap[1].channel = 11;
    w.ap[1].dbm = -50;
    Start(NULL);
    Run(3000);
    EXPECT(LinkOnline(&g_link) && g_link.bss.channel == 11,
           "a barely heard one on channel 6 is not");

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].channel = 3;
    Start(NULL);
    Run(5000);
    EXPECT(LinkOnline(&g_link) && g_link.bss.channel == 3,
           "an odd channel is found too");

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[1].present = TRUE;
    w.ap[1].channel = 11;
    g_only_channel = 11;
    Start(NULL);
    Run(3000);
    EXPECT(LinkOnline(&g_link) && g_link.bss.channel == 11 && !g_link.shared,
           "a test can insist on one channel");
    g_only_channel = 0;

    /* A network with no 2.4 GHz side, where Windows is. */
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].channel = 44;
    g_hint = 44;
    Start(NULL);
    Run(5000);
    EXPECT(LinkOnline(&g_link) && g_link.bss.channel == 44 && !g_link.shared,
           "a 5 GHz network is joined where Windows is");

    /* Windows did not say where it is, but where it hears the network. */
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].channel = 149;
    g_hint = 0;
    g_extra = 149;
    Start(NULL);
    Run(5000);
    EXPECT(LinkOnline(&g_link) && g_link.bss.channel == 149,
           "and where it hears the network, if it does not know");
    g_hint = 11;
    g_extra = 0;
}

static void TestHtRefused(void)
{
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].ht = TRUE;
    w.ap[0].refuse_ht = TRUE;
    Start(NULL);
    Run(3000);
    EXPECT(LinkOnline(&g_link) && !g_link.assoc.ht,
           "an access point that refuses HT is joined without it");
}

static void TestLostAndBack(void)
{
    int joins;

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    Start("correct horse battery");
    Run(3000);
    EXPECT(LinkOnline(&g_link), "online");

    w.ap[0].silent = TRUE;
    joins = w.joins;
    Run(14000);
    EXPECT(!LinkOnline(&g_link) && w.offline == 1,
           "a silent access point: offline within 14 s");
    w.ap[0].silent = FALSE;
    Run(15000);
    EXPECT(LinkOnline(&g_link) && w.online == 2 && w.joins > joins,
           "it comes back: online again");

    {
        UCHAR frame[64];
        ULONG n;

        D11Header(frame, D11_DEAUTH, 0, STATION, w.ap[0].bssid,
                  w.ap[0].bssid, 5);
        *(USHORT *)(frame + D11_HEADER) = 7;
        n = D11_HEADER + 2;
        AddFlying(frame, n, 6, -50, FALSE, 1);
        Run(20);
        EXPECT(!LinkOnline(&g_link) && w.offline == 2 &&
               g_link.last_reason == 7, "a deauthentication ends it at once");
        Run(5000);
        EXPECT(LinkOnline(&g_link) && w.online == 3, "and it is joined again");
    }

    /* The card failing to start is retried. */
    w.ap[0].silent = TRUE;
    Run(14000);
    w.ap[0].silent = FALSE;
    w.radio_dies = 2;
    Run(20000);
    EXPECT(LinkOnline(&g_link), "two failed starts, then online");
}

static void TestRenew(void)
{
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].lease = 120;
    Start(NULL);
    Run(3000);
    EXPECT(w.addresses == 1, "an address");
    Run(70000);
    EXPECT(w.ap[0].renews >= 1 && LinkOnline(&g_link) && w.addresses == 1,
           "renewed at half the lease without disturbing Windows");
    w.ap[0].address[3] = 41;
    Run(70000);
    EXPECT(w.addresses == 2 && w.lease.your_ip[3] == 41,
           "a new address at renewal: Windows is told");
    w.ap[0].nak_renew = TRUE;
    Run(70000);
    EXPECT(w.ap[0].naks >= 1 && LinkOnline(&g_link) && w.addresses >= 3,
           "refused: a fresh address is asked for, the link stays");
    EXPECT(w.offline == 0, "never offline");
}

static void TestNoRouterArp(void)
{
    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].no_arp = TRUE;
    Start(NULL);
    Run(8000);
    EXPECT(LinkOnline(&g_link),
           "a router that is the DHCP server and ignores ARP is still used");
}

/* The card takes a while to switch channels and to start: no step may time
 * out because of that. */
static void TestSlowRadio(void)
{
    Fresh();
    w.slow = 700;
    w.probe_delay = 40;
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    Start("correct horse battery");
    Run(8000);
    EXPECT(LinkOnline(&g_link) && w.scans == 1,
           "a slow card still hears the first channel it listens on");
}

static void TestStopAndAddress(void)
{
    static const UCHAR other[6] = { 0x02, 0xde, 0xad, 0x00, 0x00, 0x01 };
    int joins;

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    Start("correct horse battery");
    Run(3000);
    joins = w.joins;
    LinkSetAddress(&g_link, other, w.now);
    EXPECT(w.ap[0].deauths_received == 1 && g_link.state == LINK_SCANNING &&
           memcmp(g_link.config.own, other, 6) == 0,
           "a new address: leave, then join again with it");
    UNREFERENCED_PARAMETER(joins);

    LinkStop(&g_link, w.now);
    EXPECT(!g_link.started && w.leaves >= 2, "stopped: the card is let go");
    {
        int before = w.sent_count;

        Run(5000);
        EXPECT(w.sent_count == before, "and nothing more happens");
    }
}

static void TestLogin(void)
{
    DWORD size = 20;

    if (!MakeCertificate()) {
        EXPECT(FALSE, "a test certificate");
        return;
    }
    Account(&g_account, "student@school.test", L"correct horse battery");
    CertGetCertificateContextProperty(g_certificate, CERT_SHA1_HASH_PROP_ID,
                                      g_trust.thumbprint[0], &size);
    g_trust.count = 1;

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = w.ap[0].enterprise = TRUE;
    g_password = L"correct horse battery";
    Start(NULL);
    Run(5000);
    EXPECT(g_link.state == LINK_ONLINE && w.online == 1,
           "a login, the keys, an address: online");
    EXPECT(w.ap[0].keys && w.pairwise_set && w.group_set,
           "with the keys of the login");
    EXPECT(w.ap[0].eapol_starts >= 1, "the station asked for the login");

    Fresh();
    w.ap[0].present = TRUE;
    w.ap[0].secured = w.ap[0].enterprise = TRUE;
    g_password = L"not the password";
    Start(NULL);
    Run(5000);
    EXPECT(w.failed == 1 && strcmp(w.failure, "wrong password") == 0,
           "a refused login is said at once");
    {
        int joins = w.joins;

        Run(60000);
        EXPECT(w.joins == joins,
               "and not tried again soon: the account could be locked");
    }

    Fresh();                                    /* a network with a key only */
    w.ap[0].present = TRUE;
    w.ap[0].secured = TRUE;
    g_password = L"correct horse battery";
    Start(NULL);
    Run(5000);
    EXPECT(g_link.state != LINK_ONLINE && w.joins == 0,
           "a login is not offered to a network that takes a key");

    g_password = NULL;
    ServerStop(&g_server);
    PeapEnd(&g_link.peap);
    DropCertificate();
}

int main(void)
{
    TestOpenShared();
    TestWpaSplit();
    TestMissedMessage4();
    TestWrongPassword();
    TestNoNetwork();
    TestChoice();
    TestHtRefused();
    TestLostAndBack();
    TestRenew();
    TestNoRouterArp();
    TestSlowRadio();
    TestStopAndAddress();
    TestLogin();
    printf("%s: %d passed, %d failed\n", g_failed ? "FAILED" : "ALL PASSED",
           g_passed, g_failed);
    return g_failed != 0;
}
