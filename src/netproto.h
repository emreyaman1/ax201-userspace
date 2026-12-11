/*
 * The small amount of IPv4 a Wi-Fi client needs before Windows can take over:
 * ARP, IPv4, UDP, ICMP echo and a DHCP client's messages. Pure functions on byte
 * buffers (network byte order on the wire), checked by test\netproto_test.c.
 */
#pragma once

#define NET_PROTO_ICMP   1
#define NET_PROTO_UDP    17

#define DHCP_DISCOVER    1
#define DHCP_OFFER       2
#define DHCP_REQUEST     3
#define DHCP_ACK         5
#define DHCP_NAK         6

static USHORT NetBe16(const UCHAR *p)
{
    return (USHORT)((p[0] << 8) | p[1]);
}

static void NetPutBe16(UCHAR *p, USHORT v)
{
    p[0] = (UCHAR)(v >> 8);
    p[1] = (UCHAR)v;
}

static ULONG NetBe32(const UCHAR *p)
{
    return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) |
           p[3];
}

static void NetPutBe32(UCHAR *p, ULONG v)
{
    p[0] = (UCHAR)(v >> 24);
    p[1] = (UCHAR)(v >> 16);
    p[2] = (UCHAR)(v >> 8);
    p[3] = (UCHAR)v;
}

/* The Internet checksum (RFC 1071) of a buffer; the result is ready to be
 * stored with NetPutBe16. */
static USHORT NetChecksum(const UCHAR *data, ULONG length)
{
    ULONG sum = 0, i;

    for (i = 0; i + 1 < length; i += 2) {
        sum += (ULONG)((data[i] << 8) | data[i + 1]);
    }
    if (length & 1) {
        sum += (ULONG)(data[length - 1] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return (USHORT)~sum;
}

/* ---- ARP ---- */

typedef struct {
    USHORT operation;               /* 1 request, 2 reply */
    UCHAR sender_mac[6], sender_ip[4];
    UCHAR target_mac[6], target_ip[4];
} NET_ARP;

static ULONG NetBuildArp(UCHAR *out, USHORT operation, const UCHAR *sender_mac,
                         const UCHAR *sender_ip, const UCHAR *target_mac,
                         const UCHAR *target_ip)
{
    NetPutBe16(out, 1);             /* Ethernet */
    NetPutBe16(out + 2, 0x0800);    /* IPv4 */
    out[4] = 6;
    out[5] = 4;
    NetPutBe16(out + 6, operation);
    memcpy(out + 8, sender_mac, 6);
    memcpy(out + 14, sender_ip, 4);
    memcpy(out + 18, target_mac, 6);
    memcpy(out + 24, target_ip, 4);
    return 28;
}

static BOOL NetParseArp(const UCHAR *p, ULONG length, NET_ARP *out)
{
    if (length < 28 || NetBe16(p) != 1 || NetBe16(p + 2) != 0x0800 ||
        p[4] != 6 || p[5] != 4) {
        return FALSE;
    }
    out->operation = NetBe16(p + 6);
    memcpy(out->sender_mac, p + 8, 6);
    memcpy(out->sender_ip, p + 14, 4);
    memcpy(out->target_mac, p + 18, 6);
    memcpy(out->target_ip, p + 24, 4);
    return TRUE;
}

/* ---- IPv4 ---- */

typedef struct {
    UCHAR source[4], destination[4];
    UCHAR protocol;
    const UCHAR *payload;
    ULONG payload_length;
} NET_IPV4;

static ULONG NetBuildIpv4(UCHAR *out, const UCHAR *source,
                          const UCHAR *destination, UCHAR protocol,
                          USHORT identification, const UCHAR *payload,
                          ULONG payload_length)
{
    out[0] = 0x45;
    out[1] = 0;
    NetPutBe16(out + 2, (USHORT)(20 + payload_length));
    NetPutBe16(out + 4, identification);
    NetPutBe16(out + 6, 0x4000);    /* do not fragment */
    out[8] = 64;
    out[9] = protocol;
    NetPutBe16(out + 10, 0);
    memcpy(out + 12, source, 4);
    memcpy(out + 16, destination, 4);
    NetPutBe16(out + 10, NetChecksum(out, 20));
    memcpy(out + 20, payload, payload_length);
    return 20 + payload_length;
}

/* An IPv4 packet with a good header checksum, not fragmented. */
static BOOL NetParseIpv4(const UCHAR *p, ULONG length, NET_IPV4 *out)
{
    ULONG header, total;

    if (length < 20 || (p[0] >> 4) != 4) {
        return FALSE;
    }
    header = (ULONG)(p[0] & 0x0f) * 4;
    total = NetBe16(p + 2);
    if (header < 20 || total < header || total > length ||
        NetChecksum(p, header) != 0 || (NetBe16(p + 6) & 0x3fff) != 0) {
        return FALSE;
    }
    memcpy(out->source, p + 12, 4);
    memcpy(out->destination, p + 16, 4);
    out->protocol = p[9];
    out->payload = p + header;
    out->payload_length = total - header;
    return TRUE;
}

/* ---- UDP (checksum left zero, which IPv4 allows) ---- */

static ULONG NetBuildUdp(UCHAR *out, USHORT source_port, USHORT destination_port,
                         const UCHAR *payload, ULONG payload_length)
{
    NetPutBe16(out, source_port);
    NetPutBe16(out + 2, destination_port);
    NetPutBe16(out + 4, (USHORT)(8 + payload_length));
    NetPutBe16(out + 6, 0);
    memcpy(out + 8, payload, payload_length);
    return 8 + payload_length;
}

static BOOL NetParseUdp(const UCHAR *p, ULONG length, USHORT *source_port,
                        USHORT *destination_port, const UCHAR **payload,
                        ULONG *payload_length)
{
    ULONG total;

    if (length < 8) {
        return FALSE;
    }
    total = NetBe16(p + 4);
    if (total < 8 || total > length) {
        return FALSE;
    }
    *source_port = NetBe16(p);
    *destination_port = NetBe16(p + 2);
    *payload = p + 8;
    *payload_length = total - 8;
    return TRUE;
}

/* ---- ICMP echo ---- */

static ULONG NetBuildIcmpEcho(UCHAR *out, BOOL reply, USHORT identifier,
                              USHORT sequence, const UCHAR *data, ULONG length)
{
    out[0] = reply ? 0 : 8;
    out[1] = 0;
    NetPutBe16(out + 2, 0);
    NetPutBe16(out + 4, identifier);
    NetPutBe16(out + 6, sequence);
    memcpy(out + 8, data, length);
    NetPutBe16(out + 2, NetChecksum(out, 8 + length));
    return 8 + length;
}

/* An echo request or reply with a good checksum. */
static BOOL NetParseIcmpEcho(const UCHAR *p, ULONG length, BOOL *is_reply,
                             USHORT *identifier, USHORT *sequence)
{
    if (length < 8 || (p[0] != 0 && p[0] != 8) || NetChecksum(p, length) != 0) {
        return FALSE;
    }
    *is_reply = p[0] == 0;
    *identifier = NetBe16(p + 4);
    *sequence = NetBe16(p + 6);
    return TRUE;
}

/* ---- DHCP (RFC 2131), the client's side ---- */

typedef struct {
    UCHAR type;                     /* DHCP_OFFER, DHCP_ACK, ... */
    ULONG transaction;
    UCHAR your_ip[4];
    UCHAR server_ip[4];             /* option 54, else zero */
    UCHAR mask[4];
    UCHAR router[4];
    UCHAR dns[4][4];
    int dns_count;
    ULONG lease_seconds;
} DHCP_REPLY;

/* DISCOVER, or REQUEST for the address (and server) of an offer. The reply is
 * asked to be broadcast: the client has no address to be answered at yet. */
static ULONG DhcpBuild(UCHAR *out, UCHAR type, ULONG transaction,
                       const UCHAR *mac, const UCHAR *requested_ip,
                       const UCHAR *server_ip)
{
    static const UCHAR wanted[] = { 55, 4, 1, 3, 6, 51 };
    UCHAR *p;

    memset(out, 0, 240);
    out[0] = 1;                     /* request */
    out[1] = 1;                     /* Ethernet */
    out[2] = 6;
    NetPutBe32(out + 4, transaction);
    NetPutBe16(out + 10, 0x8000);   /* broadcast flag */
    memcpy(out + 28, mac, 6);
    out[236] = 99;                  /* magic cookie */
    out[237] = 130;
    out[238] = 83;
    out[239] = 99;
    p = out + 240;
    *p++ = 53;
    *p++ = 1;
    *p++ = type;
    if (requested_ip != NULL) {
        *p++ = 50;
        *p++ = 4;
        memcpy(p, requested_ip, 4);
        p += 4;
    }
    if (server_ip != NULL) {
        *p++ = 54;
        *p++ = 4;
        memcpy(p, server_ip, 4);
        p += 4;
    }
    memcpy(p, wanted, sizeof(wanted));
    p += sizeof(wanted);
    *p++ = 255;
    return (ULONG)(p - out);
}

/* A REQUEST to renew a lease we hold, sent to the server that gave it: our
 * address in the client field, nothing about the server, no broadcast. */
static ULONG DhcpBuildRenew(UCHAR *out, ULONG transaction, const UCHAR *mac,
                            const UCHAR *ip)
{
    ULONG n = DhcpBuild(out, DHCP_REQUEST, transaction, mac, NULL, NULL);

    NetPutBe16(out + 10, 0);        /* a reply may come straight to us */
    memcpy(out + 12, ip, 4);        /* ciaddr */
    return n;
}

/* A server's reply to our transaction. */
static BOOL DhcpParse(const UCHAR *p, ULONG length, ULONG transaction,
                      const UCHAR *mac, DHCP_REPLY *out)
{
    ULONG at = 240;

    if (length < 241 || p[0] != 2 || NetBe32(p + 4) != transaction ||
        memcmp(p + 28, mac, 6) != 0 || NetBe32(p + 236) != 0x63825363) {
        return FALSE;
    }
    memset(out, 0, sizeof(*out));
    out->transaction = transaction;
    memcpy(out->your_ip, p + 16, 4);
    while (at < length && p[at] != 255) {
        ULONG code = p[at], n;

        if (code == 0) {
            at++;
            continue;
        }
        if (at + 2 > length) {
            break;
        }
        n = p[at + 1];
        if (at + 2 + n > length) {
            break;
        }
        switch (code) {
        case 53:
            if (n == 1) {
                out->type = p[at + 2];
            }
            break;
        case 54:
            if (n == 4) {
                memcpy(out->server_ip, p + at + 2, 4);
            }
            break;
        case 1:
            if (n == 4) {
                memcpy(out->mask, p + at + 2, 4);
            }
            break;
        case 3:
            if (n >= 4) {
                memcpy(out->router, p + at + 2, 4);
            }
            break;
        case 6:
            for (out->dns_count = 0; out->dns_count < 4 &&
                 (ULONG)(out->dns_count + 1) * 4 <= n; out->dns_count++) {
                memcpy(out->dns[out->dns_count],
                       p + at + 2 + out->dns_count * 4, 4);
            }
            break;
        case 51:
            if (n == 4) {
                out->lease_seconds = NetBe32(p + at + 2);
            }
            break;
        default:
            break;
        }
        at += 2 + n;
    }
    return out->type != 0;
}
