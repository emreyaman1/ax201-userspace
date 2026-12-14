/*
 * The link: the whole life of the card's own Wi-Fi connection, from looking for
 * the network to keeping the address alive, as plain code over a small interface
 * to the radio and to Windows (docs\always-on-plan.md). Nothing here touches
 * hardware, so that test\link_test.c can run it against a simulated access point
 * with a clock of its own.
 *
 * The caller gives the time in milliseconds to every function, feeds received
 * 802.11 frames (without their checksum) to LinkReceive and Windows' IPv4
 * packets to LinkSendIp, and calls LinkTick often. Nothing blocks except what
 * the radio itself does.
 *
 * Nothing here prints a network name, an address or a key.
 */
#pragma once

#include "dot11.h"
#include "netproto.h"
#include "wpa.h"
#include "peap.h"

/* How a frame is to be sent. */
#define LINK_SEND_MANAGEMENT 0      /* management and null frames: lowest rate */
#define LINK_SEND_DATA       1      /* to a station: the firmware picks the rate */
#define LINK_SEND_GROUP      2      /* data for everyone: lowest rate */
#define LINK_SEND_HANDSHAKE  3      /* like management; wait for the verdict */

#define LINK_AWDL_CHANNEL    6
#define LINK_SHARED_DBM      (-75)  /* an access point on channel 6 this loud is
                                       preferred */
#define LINK_MAX_AWAY_MS     240000
#define LINK_AWAY_QUIET_MS   5000   /* AWDL silence that ends a visit */
#define LINK_SILENCE_MS      12000  /* of the access point: the link is lost */
#define LINK_KEEPALIVE_MS    3000
#define LINK_ARP_ENTRIES     32

enum {
    LINK_IDLE,                      /* not started, or waiting to try again */
    LINK_SCANNING,
    LINK_AUTHENTICATING,
    LINK_ASSOCIATING,
    LINK_LOGIN,                     /* user name and password (802.1X) */
    LINK_KEYING,                    /* the 4-way handshake */
    LINK_ADDRESSING,                /* DHCP */
    LINK_ROUTING,                   /* the router's hardware address */
    LINK_ONLINE
};

/* What the host is told about. */
enum { LINK_SAYS_CONNECTING, LINK_SAYS_ONLINE, LINK_SAYS_OFFLINE,
       LINK_SAYS_FAILED };

typedef struct {
    void *context;
    /* Listen on `channel` (a receiver, not a station) and send the probe. */
    BOOL (*scan)(void *context, int channel, const UCHAR *probe, ULONG length);
    /* Start the card again as a station of `bss`, with address `own`. */
    BOOL (*join)(void *context, const BSS_INFO *bss, const UCHAR *own);
    /* The association was granted: tell the firmware, set the rates. */
    BOOL (*associated)(void *context, const BSS_INFO *bss,
                       const D11_ASSOC *assoc);
    /* Install a CCMP key: ours (pairwise, id 0) or the group's. */
    BOOL (*set_key)(void *context, BOOL pairwise, int key_id, const UCHAR *key);
    BOOL (*send)(void *context, const UCHAR *frame, ULONG length, int kind,
                 BOOL protect);
    /* Go to `channel` and hear everything there; come back; hear everything on
     * the station's own channel too. */
    BOOL (*away)(void *context, int channel);
    BOOL (*home)(void *context);
    BOOL (*share)(void *context, BOOL on);
    /* Stop the card; the next join or scan starts it again. */
    void (*leave)(void *context);
} LINK_RADIO;

typedef struct {
    void *context;
    /* A lease (again): give Windows the address, route and name servers. */
    void (*address)(void *context, const DHCP_REPLY *lease);
    /* An IPv4 packet for Windows. */
    void (*deliver)(void *context, const UCHAR *packet, ULONG length);
    void (*state)(void *context, int state, const char *detail);
} LINK_HOST;

typedef struct {
    char ssid[33];
    ULONG ssid_length;
    BOOL secured;                   /* WPA2 expected, else open */
    UCHAR pmk[WPA_PMK_BYTES];       /* WPA2-Personal */
    BOOL enterprise;                /* WPA2 with a login instead of a key */
    PEAP_LOGIN login;
    PEAP_TRUST trust;
    UCHAR own[6];
    int hint_channel;               /* where Windows was; 0 if unknown */
    int extra_channels[8], extra_count; /* where it hears the network */
    int only_channel;               /* tests: join only there; 0: anywhere */
} LINK_CONFIG;

typedef struct {
    LINK_RADIO radio;
    LINK_HOST host;
    LINK_CONFIG config;
    int state;
    BOOL started;                   /* between LinkStart and LinkStop */
    BOOL fresh;                     /* the step's clock has not started yet */
    ULONG64 now;                    /* of the call being served */
    ULONG64 state_since, resend_at, retry_at;
    int tries;                      /* of the current step */
    int failures;                   /* attempts in a row that did not get online */

    /* scanning */
    int channels[32], channel_count, scan_index;
    BSS_INFO best, best_shared;
    int best_dbm, shared_dbm;
    BOOL have_best, have_shared;
    ULONG heard_networks, incompatible;

    /* the access point and what was agreed */
    BSS_INFO bss;
    D11_ASSOC assoc;
    BOOL offered_ht, ht_failed;
    BOOL shared, away, keys;
    /* Away on a visit, but spending a while at home: nobody is on AWDL's
     * channel just now. */
    BOOL peeking;
    ULONG64 away_since, away_until, awdl_at;
    ULONG peeks;                    /* returns home during this visit */
    ULONG64 peek_at, peek_ms;       /* time spent at home during it */
    USHORT sequence;
    WPA_SUPPLICANT wpa;
    PEAP peap;
    BOOL logging_in;                /* a login is under way */
    BOOL login_heard;               /* the access point has spoken EAP */
    BOOL plain;                     /* the frame being read was not encrypted */
    ULONG64 pn_unicast[16], pn_group[4];
    USHORT last_seq[17];            /* open networks: repeats */
    BOOL have_seq[17];

    /* the network */
    DHCP_REPLY lease;
    BOOL have_lease, renewing;
    ULONG xid;
    ULONG64 renew_at, expire_at;
    UCHAR router_mac[6], server_mac[6];
    BOOL have_router;
    ULONG64 heard_at, keepalive_at;
    struct {
        UCHAR ip[4], mac[6];
        BOOL used;
    } arp[LINK_ARP_ENTRIES];
    ULONG arp_next;

    USHORT last_reason;             /* of the last deauthentication */
    ULONG up_packets, down_packets, dropped, reconnects, visits;
} LINK;

static const UCHAR LINK_BROADCAST[6] = { 255, 255, 255, 255, 255, 255 };

static void LinkInit(LINK *l, const LINK_RADIO *radio, const LINK_HOST *host)
{
    memset(l, 0, sizeof(*l));
    l->radio = *radio;
    l->host = *host;
}

static BOOL LinkOnline(const LINK *l)
{
    return l->started && l->state == LINK_ONLINE;
}

static void LinkEnter(LINK *l, int state)
{
    l->state = state;
    l->state_since = l->now;
    l->resend_at = l->now;
    l->tries = 0;
    l->fresh = TRUE;
}

static void LinkSay(LINK *l, int what, const char *detail)
{
    if (l->host.state != NULL) {
        l->host.state(l->host.context, what, detail);
    }
}

/* Management and null frames go out at the lowest rate, never encrypted. */
static void LinkSendFrame(LINK *l, const UCHAR *frame, ULONG length, int kind,
                          BOOL protect)
{
    l->radio.send(l->radio.context, frame, length, kind, protect);
}

/* Whether the radio is on AWDL's channel instead of the access point's. */
static BOOL LinkElsewhere(const LINK *l)
{
    return l->away && !l->peeking;
}

static void LinkNull(LINK *l, BOOL asleep)
{
    UCHAR frame[32];
    ULONG n = D11BuildNull(frame, l->bss.bssid, l->config.own, l->sequence++,
                           asleep);

    LinkSendFrame(l, frame, n, LINK_SEND_MANAGEMENT, FALSE);
}

/* An Ethernet payload to `destination` through the access point, encrypted when
 * `protect` says so. */
static void LinkSendProtected(LINK *l, const UCHAR *destination,
                              USHORT ethertype, const UCHAR *payload,
                              ULONG length, int kind, BOOL protect)
{
    UCHAR frame[2400];
    ULONG n;

    if (length + 64 > sizeof(frame)) {
        l->dropped++;
        return;
    }
    if (l->assoc.ht) {
        n = D11BuildQosData(frame, l->bss.bssid, l->config.own, destination,
                            l->sequence++, ethertype, payload, length,
                            protect ? D11_PROTECTED : 0);
    } else {
        n = D11BuildData(frame, l->bss.bssid, l->config.own, destination,
                         l->sequence++, ethertype, payload, length,
                         protect ? D11_PROTECTED : 0);
    }
    if (destination[0] & 1) {
        kind = kind == LINK_SEND_DATA ? LINK_SEND_GROUP : kind;
    }
    LinkSendFrame(l, frame, n, kind, protect);
}

/* The same, encrypted once the keys are installed. */
static void LinkSendEthernet(LINK *l, const UCHAR *destination,
                             USHORT ethertype, const UCHAR *payload,
                             ULONG length, int kind)
{
    LinkSendProtected(l, destination, ethertype, payload, length, kind,
                      l->keys);
}

static void LinkSendArp(LINK *l, USHORT operation, const UCHAR *ethernet_to,
                        const UCHAR *target_mac, const UCHAR *target_ip)
{
    UCHAR packet[28];
    static const UCHAR no_ip[4] = { 0, 0, 0, 0 };
    ULONG n = NetBuildArp(packet, operation, l->config.own,
                          l->have_lease ? l->lease.your_ip : no_ip,
                          target_mac, target_ip);

    LinkSendEthernet(l, ethernet_to, 0x0806, packet, n,
                     (ethernet_to[0] & 1) ? LINK_SEND_GROUP : LINK_SEND_DATA);
}

/* ---- starting over ------------------------------------------------------ */

/* The channels to look on, in order: AWDL's, where Windows was, then the
 * others of 2.4 GHz. */
static void LinkChannelList(LINK *l)
{
    static const int all[13] = { 6, 1, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13 };
    int i, k;

    l->channel_count = 0;
    if (l->config.only_channel > 0) {
        l->channels[l->channel_count++] = l->config.only_channel;
        return;
    }
    l->channels[l->channel_count++] = LINK_AWDL_CHANNEL;
    /* Where Windows is, also on 5 GHz (36 to 165): some networks have no
     * 2.4 GHz side. */
    if (((l->config.hint_channel >= 1 && l->config.hint_channel <= 13) ||
         (l->config.hint_channel >= 36 && l->config.hint_channel <= 165)) &&
        l->config.hint_channel != LINK_AWDL_CHANNEL) {
        l->channels[l->channel_count++] = l->config.hint_channel;
    }
    for (i = 0; i < l->config.extra_count && i < 8; i++) {
        int channel = l->config.extra_channels[i];
        BOOL listed = !((channel >= 1 && channel <= 13) ||
                        (channel >= 36 && channel <= 165));

        for (k = 0; k < l->channel_count; k++) {
            listed = listed || l->channels[k] == channel;
        }
        if (!listed) {
            l->channels[l->channel_count++] = channel;
        }
    }
    for (i = 0; i < 13; i++) {
        BOOL listed = FALSE;

        for (k = 0; k < l->channel_count; k++) {
            listed = listed || l->channels[k] == all[i];
        }
        if (!listed && l->channel_count < 32) {
            l->channels[l->channel_count++] = all[i];
        }
    }
}

static void LinkScanChannel(LINK *l)
{
    UCHAR probe[128];
    ULONG n = D11BuildProbeReq(probe, l->config.own, l->sequence++,
                               l->config.ssid, l->config.ssid_length);

    l->radio.scan(l->radio.context, l->channels[l->scan_index], probe, n);
    l->state_since = l->now;
    l->resend_at = l->now + 100;
    l->fresh = TRUE;
}

static void LinkScan(LINK *l)
{
    l->have_best = l->have_shared = FALSE;
    l->heard_networks = l->incompatible = 0;
    l->shared = l->away = l->keys = FALSE;
    l->assoc.ht = FALSE;
    LinkChannelList(l);
    l->scan_index = 0;
    LinkEnter(l, LINK_SCANNING);
    LinkSay(l, LINK_SAYS_CONNECTING, "scanning");
    LinkScanChannel(l);
}

/* Gives up the connection and tries again after a pause. */
static void LinkFail(LINK *l, const char *why)
{
    BOOL was_online = l->state == LINK_ONLINE;
    /* A login the server turned down: asking again and again could get the
     * account locked. */
    BOOL refused = l->config.enterprise &&
                   (strcmp(why, "wrong password") == 0 ||
                    strcmp(why, "login refused") == 0 ||
                    strcmp(why, "server certificate not trusted") == 0 ||
                    strcmp(why, "the server does not know the password") == 0);

    /* A fresh connection that does not hold, or gets no address, with HT may
     * be HT's fault: the next try goes without. */
    if (l->assoc.ht &&
        (l->state == LINK_ADDRESSING || l->state == LINK_ROUTING ||
         (was_online && l->now - l->state_since < 60000))) {
        l->ht_failed = TRUE;
    }
    l->radio.leave(l->radio.context);
    l->away = FALSE;
    l->shared = FALSE;
    l->keys = FALSE;
    l->logging_in = FALSE;
    PeapEnd(&l->peap);
    l->failures = was_online ? 0 : l->failures + 1;
    l->reconnects++;
    LinkEnter(l, LINK_IDLE);
    if (refused) {
        l->failures = 3;
    }
    l->retry_at = l->now + (refused ? 600000 : l->failures >= 3 ? 10000 : 1000);
    if (was_online) {
        LinkSay(l, LINK_SAYS_OFFLINE, why);
    } else {
        LinkSay(l, l->failures >= 3 ? LINK_SAYS_FAILED : LINK_SAYS_CONNECTING,
                why);
    }
}

static void LinkStart(LINK *l, const LINK_CONFIG *config, ULONG64 now)
{
    l->config = *config;
    l->now = now;
    l->started = TRUE;
    l->failures = 0;
    l->ht_failed = FALSE;
    l->have_lease = FALSE;
    l->have_router = FALSE;
    l->xid = (ULONG)(now * 2654435761u) | 1;
    memset(l->arp, 0, sizeof(l->arp));
    l->arp_next = 0;
    LinkScan(l);
}

static void LinkStop(LINK *l, ULONG64 now)
{
    l->now = now;
    if (l->started && l->state >= LINK_ASSOCIATING) {
        UCHAR frame[64];
        ULONG n;

        if (l->away) {
            if (!l->peeking) {
                l->radio.home(l->radio.context);
            }
            l->away = l->peeking = FALSE;
        }
        n = D11BuildDeauth(frame, l->bss.bssid, l->config.own, l->sequence++,
                           3);
        /* Without management frame protection, never encrypted. */
        LinkSendFrame(l, frame, n, LINK_SEND_HANDSHAKE, FALSE);
    }
    if (l->started) {
        l->radio.leave(l->radio.context);
    }
    l->started = FALSE;
    l->keys = l->away = l->shared = l->logging_in = FALSE;
    PeapEnd(&l->peap);
    LinkEnter(l, LINK_IDLE);
}

/* The station's address changed (the AWDL program picked another): start over. */
static void LinkSetAddress(LINK *l, const UCHAR *own, ULONG64 now)
{
    LINK_CONFIG config = l->config;

    if (memcmp(config.own, own, 6) == 0) {
        return;
    }
    memcpy(config.own, own, 6);
    if (l->started) {
        LinkStop(l, now);
        LinkStart(l, &config, now);
    } else {
        l->config = config;
    }
}

/* ---- the steps ---------------------------------------------------------- */

static BOOL LinkCompatible(const LINK *l, const BSS_INFO *bss)
{
    if (l->config.secured) {
        return bss->rsn && (l->config.enterprise ? bss->eap : bss->psk) &&
               bss->ccmp && bss->group_ccmp && !bss->pmf_required;
    }
    return !bss->privacy && !bss->rsn && !bss->wpa1;
}

static void LinkNoteNetwork(LINK *l, const BSS_INFO *found, int dbm)
{
    BSS_INFO bss = *found;

    if (bss.ssid_length != (int)l->config.ssid_length ||
        memcmp(bss.ssid, l->config.ssid, l->config.ssid_length) != 0) {
        return;
    }
    if (bss.channel == 0) {
        bss.channel = l->channels[l->scan_index];
    }
    if (bss.channel > 165 || (bss.channel > 13 && bss.channel < 36) ||
        (l->config.only_channel > 0 &&
         bss.channel != l->config.only_channel)) {
        return;
    }
    l->heard_networks++;
    if (!LinkCompatible(l, &bss)) {
        l->incompatible++;
        return;
    }
    if (!l->have_best || dbm > l->best_dbm) {
        l->best = bss;
        l->best_dbm = dbm;
        l->have_best = TRUE;
    }
    if (bss.channel == LINK_AWDL_CHANNEL &&
        (!l->have_shared || dbm > l->shared_dbm)) {
        l->best_shared = bss;
        l->shared_dbm = dbm;
        l->have_shared = TRUE;
    }
}

static void LinkJoin(LINK *l, const BSS_INFO *bss)
{
    UCHAR frame[64];
    ULONG n;

    l->bss = *bss;
    l->assoc.ht = FALSE;
    l->keys = FALSE;
    memset(l->pn_unicast, 0, sizeof(l->pn_unicast));
    memset(l->pn_group, 0, sizeof(l->pn_group));
    memset(l->have_seq, 0, sizeof(l->have_seq));
    if (!l->radio.join(l->radio.context, &l->bss, l->config.own)) {
        LinkFail(l, "the card did not start");
        return;
    }
    LinkEnter(l, LINK_AUTHENTICATING);
    n = D11BuildAuth(frame, l->bss.bssid, l->config.own, l->sequence++);
    LinkSendFrame(l, frame, n, LINK_SEND_MANAGEMENT, FALSE);
    l->resend_at = l->now + 300;
}

static void LinkChoose(LINK *l)
{
    if (l->have_shared && l->shared_dbm >= LINK_SHARED_DBM) {
        LinkJoin(l, &l->best_shared);
    } else if (l->have_best) {
        LinkJoin(l, &l->best);
    }
}

static void LinkAssociate(LINK *l)
{
    UCHAR frame[600];
    const UCHAR *rsn = !l->config.secured ? NULL
                       : l->config.enterprise ? WPA_RSN_IE_8021X : WPA_RSN_IE;
    ULONG rsn_length = l->config.secured ? sizeof(WPA_RSN_IE) : 0;
    ULONG n;

    l->offered_ht = l->bss.ht && !l->ht_failed;
    n = l->offered_ht
            ? D11BuildAssocReqHt(frame, l->bss.bssid, l->config.own,
                                 l->sequence++, &l->bss, rsn, rsn_length)
            : D11BuildAssocReq(frame, l->bss.bssid, l->config.own,
                               l->sequence++, &l->bss, rsn, rsn_length);
    LinkSendFrame(l, frame, n, LINK_SEND_MANAGEMENT, FALSE);
    l->resend_at = l->now + 300;
}

static void LinkDiscover(LINK *l, BOOL request)
{
    UCHAR message[400], udp[420], packet[460];
    static const UCHAR none[4] = { 0, 0, 0, 0 };
    static const UCHAR everyone[4] = { 255, 255, 255, 255 };
    ULONG n = DhcpBuild(message, request ? DHCP_REQUEST : DHCP_DISCOVER,
                        l->xid, l->config.own,
                        request ? l->lease.your_ip : NULL,
                        request ? l->lease.server_ip : NULL);
    ULONG u = NetBuildUdp(udp, 68, 67, message, n);
    ULONG p = NetBuildIpv4(packet, none, everyone, NET_PROTO_UDP, l->sequence,
                           udp, u);

    LinkSendEthernet(l, LINK_BROADCAST, 0x0800, packet, p, LINK_SEND_GROUP);
}

static void LinkRenew(LINK *l)
{
    UCHAR message[400], udp[420], packet[460];
    ULONG n = DhcpBuildRenew(message, l->xid, l->config.own, l->lease.your_ip);
    ULONG u = NetBuildUdp(udp, 68, 67, message, n);
    ULONG p = NetBuildIpv4(packet, l->lease.your_ip, l->lease.server_ip,
                           NET_PROTO_UDP, l->sequence, udp, u);
    const UCHAR *to = memcmp(l->lease.server_ip, l->lease.router, 4) == 0 ||
                      !l->have_router
                          ? l->router_mac
                          : l->server_mac;

    LinkSendEthernet(l, to, 0x0800, packet, p, LINK_SEND_DATA);
}

static void LinkLease(LINK *l, const DHCP_REPLY *reply)
{
    ULONG64 seconds = reply->lease_seconds != 0 ? reply->lease_seconds : 3600;

    if (seconds < 60) {
        seconds = 60;
    }
    l->lease = *reply;
    l->have_lease = TRUE;
    l->renewing = FALSE;
    l->renew_at = l->now + seconds * 1000 / 2;
    l->expire_at = l->now + seconds * 1000;
}

static void LinkAskRouter(LINK *l)
{
    static const UCHAR zero[6] = { 0 };

    LinkSendArp(l, 1, LINK_BROADCAST, zero, l->lease.router);
}

static BOOL LinkHasRouter(const DHCP_REPLY *lease)
{
    return (lease->router[0] | lease->router[1] | lease->router[2] |
            lease->router[3]) != 0;
}

static void LinkGoOnline(LINK *l)
{
    LinkEnter(l, LINK_ONLINE);
    l->failures = 0;
    l->heard_at = l->now;
    l->keepalive_at = l->now + LINK_KEEPALIVE_MS;
    if (l->host.address != NULL) {
        l->host.address(l->host.context, &l->lease);
    }
    LinkSay(l, LINK_SAYS_ONLINE, l->shared ? "shared" : "split");
}

static void LinkRoute(LINK *l)
{
    LinkEnter(l, LINK_ROUTING);
    if (!LinkHasRouter(&l->lease)) {
        memcpy(l->lease.router, l->lease.server_ip, 4);
    }
    LinkAskRouter(l);
    l->resend_at = l->now + 500;
}

static void LinkAssociated(LINK *l)
{
    if (!l->radio.associated(l->radio.context, &l->bss, &l->assoc)) {
        if (l->assoc.ht) {
            l->ht_failed = TRUE;
        }
        LinkFail(l, "the card refused the association settings");
        return;
    }
    l->heard_at = l->now;
    if (l->bss.channel == LINK_AWDL_CHANNEL) {
        l->shared = l->radio.share(l->radio.context, TRUE);
    }
    if (l->config.enterprise) {
        memset(&l->wpa, 0, sizeof(l->wpa));
        PeapStart(&l->peap, &l->config.login, &l->config.trust);
        l->logging_in = TRUE;
        l->login_heard = FALSE;
        LinkEnter(l, LINK_LOGIN);
    } else if (l->config.secured) {
        LinkEnter(l, LINK_KEYING);
        WpaStart(&l->wpa, l->config.pmk, l->bss.bssid, l->config.own);
    } else {
        l->have_lease = FALSE;
        LinkEnter(l, LINK_ADDRESSING);
        LinkDiscover(l, FALSE);
        l->resend_at = l->now + 1000;
    }
}

/* An EAPOL frame around the `length` bytes already at frame + 4. */
static void LinkSendEapol(LINK *l, UCHAR *frame, UCHAR type, ULONG length)
{
    frame[0] = 1;
    frame[1] = type;
    frame[2] = (UCHAR)(length >> 8);
    frame[3] = (UCHAR)length;
    LinkSendProtected(l, l->bss.bssid, 0x888e, frame, 4 + length,
                      LINK_SEND_HANDSHAKE, l->keys && !l->plain);
}

/* An EAP packet: the login, at first and whenever the access point asks for it
 * again. */
static void LinkEap(LINK *l, const UCHAR *data, ULONG length)
{
    UCHAR frame[4 + PEAP_PACKET];
    ULONG body, n = 0;
    int step;

    if (!l->config.enterprise || l->state < LINK_LOGIN || length < 8) {
        return;
    }
    body = (ULONG)((data[2] << 8) | data[3]);
    if (body < 4 || body > length - 4) {
        return;
    }
    if (!l->logging_in) {
        if (data[4] != EAP_REQUEST || body < 5 ||
            data[8] != EAP_TYPE_IDENTITY) {
            return;
        }
        PeapStart(&l->peap, &l->config.login, &l->config.trust);
        l->logging_in = TRUE;
    }
    l->login_heard = TRUE;
    step = PeapFeed(&l->peap, data + 4, body, frame + 4, &n);
    if (step == PEAP_SEND && n > 0) {
        LinkSendEapol(l, frame, 0, n);
    } else if (step == PEAP_DONE) {
        /* The first half of the login's key is the pairwise master key. */
        l->logging_in = FALSE;
        WpaStart(&l->wpa, l->peap.msk, l->bss.bssid, l->config.own);
        l->wpa.enterprise = TRUE;
        if (l->state == LINK_LOGIN) {
            LinkEnter(l, LINK_KEYING);
        }
    } else if (step == PEAP_FAILED) {
        l->logging_in = FALSE;
        if (l->state == LINK_LOGIN) {
            LinkFail(l, l->peap.why);
        }
    }
}

static void LinkEapol(LINK *l, const UCHAR *data, ULONG length)
{
    WPA_STEP step;

    if (length >= 4 && data[1] == 0) {
        LinkEap(l, data, length);
        return;
    }
    if (!l->config.secured || l->state < LINK_KEYING ||
        !WpaOnEapol(&l->wpa, data, length, &step)) {
        return;
    }
    if (step.reply_length > 0) {
        /* A message that came unencrypted is answered the same way: an access
         * point that missed message 4 has no key to read an encrypted one. */
        LinkSendProtected(l, l->bss.bssid, 0x888e, step.reply,
                          step.reply_length, LINK_SEND_HANDSHAKE,
                          l->keys && !l->plain);
    }
    if (step.install_pairwise) {
        if (!l->radio.set_key(l->radio.context, TRUE, 0, WPA_TK(l->wpa.ptk))) {
            LinkFail(l, "the card refused the key");
            return;
        }
        memset(l->pn_unicast, 0, sizeof(l->pn_unicast));
        l->keys = TRUE;
    }
    if (step.install_group) {
        if (!l->radio.set_key(l->radio.context, FALSE, l->wpa.gtk_id,
                              l->wpa.gtk)) {
            LinkFail(l, "the card refused the group key");
            return;
        }
        l->pn_group[l->wpa.gtk_id & 3] = 0;
    }
    if (step.complete && l->state == LINK_KEYING) {
        l->have_lease = FALSE;
        LinkEnter(l, LINK_ADDRESSING);
        LinkDiscover(l, FALSE);
        l->resend_at = l->now + 1000;
    }
}

/* ---- receiving ----------------------------------------------------------- */

static void LinkLearn(LINK *l, const UCHAR *ip, const UCHAR *mac)
{
    ULONG i;

    for (i = 0; i < LINK_ARP_ENTRIES; i++) {
        if (l->arp[i].used && memcmp(l->arp[i].ip, ip, 4) == 0) {
            memcpy(l->arp[i].mac, mac, 6);
            return;
        }
    }
    i = l->arp_next++ % LINK_ARP_ENTRIES;
    memcpy(l->arp[i].ip, ip, 4);
    memcpy(l->arp[i].mac, mac, 6);
    l->arp[i].used = TRUE;
}

static const UCHAR *LinkLookup(const LINK *l, const UCHAR *ip)
{
    ULONG i;

    for (i = 0; i < LINK_ARP_ENTRIES; i++) {
        if (l->arp[i].used && memcmp(l->arp[i].ip, ip, 4) == 0) {
            return l->arp[i].mac;
        }
    }
    return NULL;
}

static void LinkArpReceived(LINK *l, const D11_PAYLOAD *p)
{
    NET_ARP arp;

    if (!NetParseArp(p->payload, p->payload_length, &arp)) {
        return;
    }
    if (!l->have_lease) {
        return;
    }
    LinkLearn(l, arp.sender_ip, arp.sender_mac);
    if (memcmp(arp.sender_ip, l->lease.router, 4) == 0) {
        memcpy(l->router_mac, arp.sender_mac, 6);
        l->have_router = TRUE;
        if (l->state == LINK_ROUTING) {
            LinkGoOnline(l);
        }
    }
    if (arp.operation == 1 && l->state == LINK_ONLINE && !LinkElsewhere(l) &&
        memcmp(arp.target_ip, l->lease.your_ip, 4) == 0) {
        LinkSendArp(l, 2, arp.sender_mac, arp.sender_mac, arp.sender_ip);
    }
}

/* An answer that leaves something out keeps what was said before. */
static void LinkFill(DHCP_REPLY *reply, const DHCP_REPLY *before)
{
    if (reply->your_ip[0] == 0) {
        memcpy(reply->your_ip, before->your_ip, 4);
    }
    if ((reply->router[0] | reply->router[1] | reply->router[2] |
         reply->router[3]) == 0) {
        memcpy(reply->router, before->router, 4);
    }
    if (reply->mask[0] == 0) {
        memcpy(reply->mask, before->mask, 4);
    }
    if (reply->dns_count == 0) {
        memcpy(reply->dns, before->dns, sizeof(reply->dns));
        reply->dns_count = before->dns_count;
    }
    if (reply->server_ip[0] == 0) {
        memcpy(reply->server_ip, before->server_ip, 4);
    }
}

static BOOL LinkDhcpReceived(LINK *l, const D11_PAYLOAD *p)
{
    NET_IPV4 ip;
    USHORT sport, dport;
    const UCHAR *data;
    ULONG n;
    DHCP_REPLY reply;

    if (!NetParseIpv4(p->payload, p->payload_length, &ip) ||
        ip.protocol != NET_PROTO_UDP ||
        !NetParseUdp(ip.payload, ip.payload_length, &sport, &dport, &data,
                     &n) ||
        dport != 68 || sport != 67 ||
        !DhcpParse(data, n, l->xid, l->config.own, &reply)) {
        return FALSE;
    }
    if (l->state == LINK_ADDRESSING) {
        if (reply.type == DHCP_OFFER && l->tries == 0) {
            l->lease = reply;
            l->tries = 1;           /* now requesting it */
            LinkDiscover(l, TRUE);
            l->resend_at = l->now + 1000;
        } else if (reply.type == DHCP_ACK && l->tries > 0) {
            memcpy(l->server_mac, p->source, 6);
            LinkFill(&reply, &l->lease);        /* the offer */
            LinkLease(l, &reply);
            LinkRoute(l);
        } else if (reply.type == DHCP_NAK) {
            l->tries = 0;
            l->xid++;
            LinkDiscover(l, FALSE);
            l->resend_at = l->now + 1000;
        }
    } else if (l->state == LINK_ONLINE && l->renewing) {
        if (reply.type == DHCP_ACK) {
            BOOL changed = memcmp(reply.your_ip, l->lease.your_ip, 4) != 0 &&
                           reply.your_ip[0] != 0;

            LinkFill(&reply, &l->lease);
            LinkLease(l, &reply);
            if (changed && l->host.address != NULL) {
                l->host.address(l->host.context, &l->lease);
            }
        } else if (reply.type == DHCP_NAK) {
            l->have_lease = FALSE;
            l->renewing = FALSE;
            LinkEnter(l, LINK_ADDRESSING);
            l->xid++;
            LinkDiscover(l, FALSE);
            l->resend_at = l->now + 1000;
        }
    }
    return TRUE;
}

static void LinkPayload(void *context, const D11_PAYLOAD *p)
{
    LINK *l = (LINK *)context;

    if (p->ethertype == 0x888e) {
        LinkEapol(l, p->payload, p->payload_length);
        return;
    }
    if (l->keys && l->plain) {
        return;                     /* only encrypted data after the keys */
    }
    if (p->ethertype == 0x0806) {
        LinkArpReceived(l, p);
        return;
    }
    if (p->ethertype != 0x0800 || p->payload_length < 20) {
        return;
    }
    if (LinkDhcpReceived(l, p)) {
        return;
    }
    if (l->state == LINK_ONLINE && l->host.deliver != NULL) {
        ULONG total = NetBe16(p->payload + 2);

        if (total >= 20 && total <= p->payload_length &&
            (p->payload[0] >> 4) == 4) {
            l->down_packets++;
            l->host.deliver(l->host.context, p->payload, total);
        }
    }
}

/* Is this data frame new? Encrypted ones are checked by their packet number,
 * open ones by the retry bit and the sequence number. */
static BOOL LinkFreshData(LINK *l, const UCHAR *f, ULONG length)
{
    ULONG at = D11_HEADER;
    ULONG tid = 16;
    USHORT seq = (USHORT)(D11Le16(f + 22) >> 4);

    if (f[0] & 0x80) {
        if (length < at + 2) {
            return FALSE;
        }
        tid = f[at] & 0x0f;
        at += 2;
        if (f[1] & 0x80) {
            at += 4;
        }
    }
    if (f[1] & D11_PROTECTED) {
        const UCHAR *iv = f + at;
        ULONG64 pn, *last;

        if (length < at + 8 || !(iv[3] & 0x20)) {
            return FALSE;
        }
        pn = (ULONG64)iv[0] | ((ULONG64)iv[1] << 8) | ((ULONG64)iv[4] << 16) |
             ((ULONG64)iv[5] << 24) | ((ULONG64)iv[6] << 32) |
             ((ULONG64)iv[7] << 40);
        last = (f[4] & 1) ? &l->pn_group[iv[3] >> 6]
                          : &l->pn_unicast[tid & 15];
        if (pn <= *last) {
            return FALSE;
        }
        *last = pn;
        return TRUE;
    }
    if ((f[1] & D11_RETRY) && l->have_seq[tid] && l->last_seq[tid] == seq) {
        return FALSE;
    }
    l->last_seq[tid] = seq;
    l->have_seq[tid] = TRUE;
    return TRUE;
}

/* A received frame, without its checksum. `decrypted`: the card has taken the
 * encryption of this frame off (it is meaningless for open frames). */
static void LinkReceive(LINK *l, const UCHAR *f, ULONG length, int dbm,
                        BOOL decrypted, ULONG64 now)
{
    BSS_INFO bss;
    D11_ASSOC assoc;

    l->now = now;
    if (!l->started || length < 10 || l->state == LINK_IDLE) {
        return;
    }
    if (l->state == LINK_SCANNING) {
        if (D11ParseBeacon(f, length, &bss)) {
            LinkNoteNetwork(l, &bss, dbm);
        }
        return;
    }
    if (length < D11_HEADER || memcmp(f + 10, l->bss.bssid, 6) != 0) {
        return;
    }
    if (!LinkElsewhere(l)) {
        l->heard_at = now;
    }
    if (f[0] == D11_DEAUTH || f[0] == D11_DISASSOC) {
        if ((memcmp(f + 4, l->config.own, 6) != 0 && !(f[4] & 1)) ||
            length < D11_HEADER + 2) {
            return;
        }
        if ((f[1] & D11_PROTECTED) && !decrypted) {
            return;
        }
        l->last_reason = D11Le16(f + D11_HEADER);
        LinkFail(l, l->state == LINK_KEYING && !l->config.enterprise &&
                         (l->last_reason == 2 || l->last_reason == 15 ||
                          l->last_reason == 23)
                     ? "wrong password"
                 : l->state == LINK_LOGIN && l->last_reason == 23
                     ? "login refused"
                     : "the access point let go of us");
        return;
    }
    if (f[0] == D11_AUTH) {
        int status = D11ParseAuth(f, length, l->bss.bssid, l->config.own);

        if (status < 0 || l->state != LINK_AUTHENTICATING) {
            return;
        }
        if (status != 0) {
            LinkFail(l, "the access point refused authentication");
            return;
        }
        LinkEnter(l, LINK_ASSOCIATING);
        LinkAssociate(l);
        return;
    }
    if (f[0] == D11_ASSOC_RESP) {
        if (l->state != LINK_ASSOCIATING ||
            !D11ParseAssocFull(f, length, l->bss.bssid, l->config.own,
                               &assoc)) {
            return;
        }
        if (assoc.status != 0) {
            if (l->offered_ht) {
                l->ht_failed = TRUE;    /* some refuse our HT: try without */
                LinkEnter(l, LINK_ASSOCIATING);
                LinkAssociate(l);
                return;
            }
            LinkFail(l, "the access point refused association");
            return;
        }
        l->assoc = assoc;
        l->assoc.ht = assoc.ht && l->offered_ht;
        LinkAssociated(l);
        return;
    }
    if (f[0] == D11_ACTION) {
        UCHAR reply[64];
        ULONG n = 0;

        if (l->state >= LINK_LOGIN && !LinkElsewhere(l) &&
            D11BuildAddbaDecline(reply, &n, f, length, l->bss.bssid,
                                 l->config.own, l->sequence)) {
            l->sequence++;
            LinkSendFrame(l, reply, n, LINK_SEND_MANAGEMENT, FALSE);
        }
        return;
    }
    if (f[0] == D11_BEACON) {
        return;                         /* counted as heard above */
    }
    if (l->state < LINK_LOGIN || length < D11_HEADER + 8 ||
        (f[0] & 0x0c) != 0x08 || (f[0] & 0x40) != 0 ||
        ((memcmp(f + 4, l->config.own, 6) != 0) && !(f[4] & 1))) {
        return;
    }
    l->plain = (f[1] & D11_PROTECTED) == 0;
    if (!l->plain && !decrypted) {
        return;
    }
    if (!LinkFreshData(l, f, length)) {
        return;
    }
    D11ForEachPayload(f, length, l->bss.bssid, decrypted, LinkPayload, l);
}

/* ---- Windows' packets ----------------------------------------------------- */

static void LinkSendIp(LINK *l, const UCHAR *packet, ULONG size, ULONG64 now)
{
    UCHAR mac[6], dst[4], masked_dst[4], masked_ip[4];
    static const UCHAR zero[6] = { 0 };
    const UCHAR *known;
    BOOL broadcast = TRUE;
    ULONG i;

    l->now = now;
    if (!LinkOnline(l) || LinkElsewhere(l) || size < 20 || (packet[0] >> 4) != 4 ||
        size > 1500) {
        l->dropped++;
        return;
    }
    memcpy(dst, packet + 16, 4);
    for (i = 0; i < 4; i++) {
        masked_dst[i] = (UCHAR)(dst[i] & l->lease.mask[i]);
        masked_ip[i] = (UCHAR)(l->lease.your_ip[i] & l->lease.mask[i]);
        /* Every host bit set: that is the broadcast of the subnet. */
        broadcast = broadcast && (dst[i] | l->lease.mask[i]) == 255;
    }
    if (memcmp(dst, "\xff\xff\xff\xff", 4) == 0 ||
        (broadcast && memcmp(masked_dst, masked_ip, 4) == 0)) {
        memcpy(mac, LINK_BROADCAST, 6);
    } else if (dst[0] >= 224 && dst[0] <= 239) {
        mac[0] = 0x01;
        mac[1] = 0x00;
        mac[2] = 0x5e;
        mac[3] = (UCHAR)(dst[1] & 0x7f);
        mac[4] = dst[2];
        mac[5] = dst[3];
    } else if (memcmp(masked_dst, masked_ip, 4) == 0) {
        known = LinkLookup(l, dst);
        if (known == NULL) {
            LinkSendArp(l, 1, LINK_BROADCAST, zero, dst);
            l->dropped++;
            return;
        }
        memcpy(mac, known, 6);
    } else {
        memcpy(mac, l->router_mac, 6);
    }
    l->up_packets++;
    LinkSendEthernet(l, mac, 0x0800, packet, size, LINK_SEND_DATA);
}

/* ---- AirDrop's visits (split mode) ----------------------------------------- */

/* An iPhone wants AirDrop: be on AWDL's channel for at least `seconds`. */
static void LinkWake(LINK *l, ULONG seconds, ULONG64 now)
{
    ULONG64 until = now + (ULONG64)seconds * 1000;

    l->now = now;
    if (!LinkOnline(l) || l->shared) {
        return;                     /* shared: we hear it where we are */
    }
    if (l->away) {
        l->away_until = until > l->away_until ? until : l->away_until;
        return;
    }
    LinkNull(l, TRUE);
    if (!l->radio.away(l->radio.context, LINK_AWDL_CHANNEL)) {
        LinkNull(l, FALSE);
        return;
    }
    l->away = TRUE;
    l->peeking = FALSE;
    l->away_since = now;
    l->away_until = until;
    l->awdl_at = 0;
    l->peeks = 0;
    l->peek_ms = 0;
    l->visits++;
}

/* AWDL data for us has been seen: the exchange is still going on. */
static void LinkAwdlSeen(LINK *l, ULONG64 now)
{
    l->awdl_at = now;
}

/* During a visit, nobody may be on AWDL's channel for a while (the iPhone is
 * there only part of the time; the AWDL program says when). Spending that time
 * at home keeps the internet going while a file comes in. */
static void LinkPeek(LINK *l, BOOL home, ULONG64 now)
{
    l->now = now;
    if (!l->away || l->peeking == home) {
        return;
    }
    if (home) {
        if (!l->radio.home(l->radio.context)) {
            LinkFail(l, "the card did not come back");
            return;
        }
        l->peeking = TRUE;
        l->peeks++;
        l->peek_at = now;
        l->heard_at = now;
        LinkNull(l, FALSE);         /* the access point sends what it kept */
    } else {
        LinkNull(l, TRUE);
        if (!l->radio.away(l->radio.context, LINK_AWDL_CHANNEL)) {
            LinkNull(l, FALSE);     /* stay at home until the next time */
            return;
        }
        l->peeking = FALSE;
        l->peek_ms += now - l->peek_at;
    }
}

static void LinkComeHome(LINK *l)
{
    BOOL there = LinkElsewhere(l);

    if (l->peeking) {
        l->peek_ms += l->now - l->peek_at;
    }
    l->away = l->peeking = FALSE;
    if (there) {
        if (!l->radio.home(l->radio.context)) {
            LinkFail(l, "the card did not come back");
            return;
        }
        LinkNull(l, FALSE);
    }
    l->heard_at = l->now;
    l->keepalive_at = l->now;
}

/* ---- time ----------------------------------------------------------------- */

static void LinkTickScanning(LINK *l)
{
    ULONG dwell = l->scan_index < 4 ? 250 : 120;
    UCHAR probe[128];
    ULONG n;

    if (l->now - l->state_since < dwell) {
        if (l->now >= l->resend_at && l->tries == 0) {
            l->tries = 1;           /* a second probe on this channel */
            n = D11BuildProbeReq(probe, l->config.own, l->sequence++,
                                 l->config.ssid, l->config.ssid_length);
            LinkSendFrame(l, probe, n, LINK_SEND_MANAGEMENT, FALSE);
        }
        return;
    }
    if (l->have_shared && l->shared_dbm >= LINK_SHARED_DBM) {
        LinkChoose(l);
        return;
    }
    l->scan_index++;
    if (l->have_best && (l->scan_index >= 4 ||
                         l->scan_index >= l->channel_count)) {
        LinkChoose(l);
        return;
    }
    if (l->scan_index >= l->channel_count) {
        LinkFail(l, l->incompatible > 0 ? "the network's security is not supported"
                                        : "the network was not heard on 2.4 GHz");
        return;
    }
    l->tries = 0;
    LinkScanChannel(l);
}

static void LinkTickOnline(LINK *l)
{
    if (l->away) {
        if (l->now - l->away_since > LINK_MAX_AWAY_MS ||
            (l->now > l->away_until &&
             (l->awdl_at == 0 || l->now - l->awdl_at > LINK_AWAY_QUIET_MS))) {
            LinkComeHome(l);
            return;
        }
        if (!l->peeking) {
            return;
        }
    }
    if (l->now - l->heard_at > LINK_SILENCE_MS) {
        LinkFail(l, "the access point stopped answering");
        return;
    }
    if (l->now >= l->keepalive_at) {
        l->keepalive_at = l->now + LINK_KEEPALIVE_MS;
        LinkSendArp(l, 1, l->router_mac, l->router_mac, l->lease.router);
    }
    if (l->now >= l->expire_at) {
        l->have_lease = FALSE;
        l->renewing = FALSE;
        LinkEnter(l, LINK_ADDRESSING);
        l->xid++;
        LinkDiscover(l, FALSE);
        l->resend_at = l->now + 1000;
    } else if (l->now >= l->renew_at) {
        l->renewing = TRUE;
        l->renew_at = l->now + 30000;
        l->xid++;
        LinkRenew(l);
    }
}

/* Moves the link on; call often (every few milliseconds). */
static void LinkTick(LINK *l, ULONG64 now)
{
    l->now = now;
    if (!l->started) {
        return;
    }
    if (l->fresh) {
        /* A step's clock starts once the radio has done its part: switching
         * to a channel or starting the card takes a while. */
        l->resend_at += now - l->state_since;
        l->state_since = now;
        l->fresh = FALSE;
    }
    switch (l->state) {
    case LINK_IDLE:
        if (now >= l->retry_at) {
            LinkScan(l);
        }
        break;
    case LINK_SCANNING:
        LinkTickScanning(l);
        break;
    case LINK_AUTHENTICATING:
    case LINK_ASSOCIATING:
        if (now < l->resend_at) {
            break;
        }
        if (++l->tries > 6) {
            LinkFail(l, "no answer from the access point");
            break;
        }
        if (l->state == LINK_AUTHENTICATING) {
            UCHAR frame[64];
            ULONG n = D11BuildAuth(frame, l->bss.bssid, l->config.own,
                                   l->sequence++);

            LinkSendFrame(l, frame, n, LINK_SEND_MANAGEMENT, FALSE);
            l->resend_at = now + 300;
        } else {
            if (l->tries > 3 && l->offered_ht) {
                l->ht_failed = TRUE;
            }
            LinkAssociate(l);
        }
        break;
    case LINK_LOGIN:
        if (now - l->state_since > 30000) {
            LinkFail(l, l->login_heard ? "the login did not finish"
                                       : "no login from the access point");
        } else if (!l->login_heard && now >= l->resend_at && l->tries < 4) {
            UCHAR start[4];

            l->tries++;
            l->resend_at = now + 2000;
            LinkSendEapol(l, start, 1, 0);          /* EAPOL-Start */
        }
        break;
    case LINK_KEYING:
        if (now - l->state_since > 8000) {
            /* The access point goes silent after a message 2 it cannot check. */
            LinkFail(l, !l->wpa.have_tptk
                            ? "no key exchange from the access point"
                        : l->config.enterprise
                            ? "the access point did not accept the keys"
                            : "wrong password");
        }
        break;
    case LINK_ADDRESSING:
        if (now - l->state_since > 12000) {
            LinkFail(l, "no address from the network");
            break;
        }
        if (now >= l->resend_at) {
            if (l->tries > 0) {
                l->tries++;
                if (l->tries > 4) {
                    l->tries = 0;
                    l->xid++;
                }
            }
            LinkDiscover(l, l->tries > 0);
            l->resend_at = now + 1500;
        }
        break;
    case LINK_ROUTING:
        if (now >= l->resend_at) {
            if (++l->tries > 8) {
                /* A router that does not answer ARP: its replies to DHCP carry
                 * its address, when it is the server too. */
                if (memcmp(l->lease.server_ip, l->lease.router, 4) == 0) {
                    memcpy(l->router_mac, l->server_mac, 6);
                    l->have_router = TRUE;
                    LinkGoOnline(l);
                } else {
                    LinkFail(l, "the router does not answer");
                }
                break;
            }
            LinkAskRouter(l);
            l->resend_at = now + 500;
        }
        break;
    case LINK_ONLINE:
        LinkTickOnline(l);
        break;
    default:
        break;
    }
}
