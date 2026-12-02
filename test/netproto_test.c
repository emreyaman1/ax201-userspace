/*
 * Checks src\netproto.h on made-up packets. No hardware: build and run with
 *   cl /nologo /W4 /WX netproto_test.c && netproto_test.exe
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "../src/netproto.h"

static int g_failed, g_passed;

#define EXPECT(cond, what) do { \
    if (cond) { g_passed++; } \
    else { g_failed++; printf("FAIL  %s (line %d)\n", what, __LINE__); } \
} while (0)

static const UCHAR mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const UCHAR gateway_mac[6] = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0x01 };
static const UCHAR zero_mac[6] = { 0 };
static const UCHAR ip_us[4] = { 192, 168, 1, 50 };
static const UCHAR ip_gw[4] = { 192, 168, 1, 1 };

static void TestChecksum(void)
{
    /* The example of RFC 1071 section 3. */
    static const UCHAR data[8] = { 0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7 };
    static const UCHAR odd[3] = { 0x12, 0x34, 0x56 };

    EXPECT(NetChecksum(data, 8) == (USHORT)~0xddf2, "checksum of the RFC 1071 example");
    EXPECT(NetChecksum(odd, 3) == (USHORT)~((0x1234 + 0x5600) & 0xffff), "an odd length is padded with a zero byte");
}

static void TestArp(void)
{
    UCHAR packet[40];
    NET_ARP arp;
    ULONG n = NetBuildArp(packet, 1, mac, ip_us, zero_mac, ip_gw);

    EXPECT(n == 28 && packet[0] == 0 && packet[1] == 1 && packet[2] == 8 && packet[3] == 0 && packet[4] == 6 && packet[5] == 4,
           "ARP request fixed fields");
    EXPECT(NetParseArp(packet, n, &arp) && arp.operation == 1 && memcmp(arp.sender_mac, mac, 6) == 0
           && memcmp(arp.target_ip, ip_gw, 4) == 0 && memcmp(arp.sender_ip, ip_us, 4) == 0, "ARP request read back");
    NetBuildArp(packet, 2, gateway_mac, ip_gw, mac, ip_us);
    EXPECT(NetParseArp(packet, 28, &arp) && arp.operation == 2 && memcmp(arp.sender_mac, gateway_mac, 6) == 0, "ARP reply");
    EXPECT(!NetParseArp(packet, 27, &arp), "a short ARP packet is refused");
    packet[1] = 6;
    EXPECT(!NetParseArp(packet, 28, &arp), "a hardware type other than Ethernet is refused");
}

static void TestIcmp(void)
{
    UCHAR icmp[64], ip[128];
    static const UCHAR data[4] = { 'p', 'i', 'n', 'g' };
    NET_IPV4 parsed;
    BOOL reply;
    USHORT id, seq;
    ULONG n = NetBuildIcmpEcho(icmp, FALSE, 0x1234, 7, data, 4);
    ULONG total;

    EXPECT(n == 12 && icmp[0] == 8, "echo request");
    EXPECT(NetParseIcmpEcho(icmp, n, &reply, &id, &seq) && !reply && id == 0x1234 && seq == 7, "echo request read back");
    total = NetBuildIpv4(ip, ip_us, ip_gw, NET_PROTO_ICMP, 99, icmp, n);
    EXPECT(total == 32 && ip[0] == 0x45 && ip[9] == 1 && NetBe16(ip + 2) == 32, "IPv4 header");
    EXPECT(NetParseIpv4(ip, total, &parsed) && parsed.protocol == 1 && parsed.payload_length == 12
           && memcmp(parsed.source, ip_us, 4) == 0 && memcmp(parsed.destination, ip_gw, 4) == 0, "IPv4 packet read back");
    ip[12] ^= 1;
    EXPECT(!NetParseIpv4(ip, total, &parsed), "a damaged IPv4 header is refused");
    ip[12] ^= 1;
    EXPECT(!NetParseIpv4(ip, total - 1, &parsed), "a packet shorter than its length field is refused");
    ip[6] = 0x20;                               /* more fragments */
    NetPutBe16(ip + 10, 0);
    NetPutBe16(ip + 10, NetChecksum(ip, 20));
    EXPECT(!NetParseIpv4(ip, total, &parsed), "a fragment is refused");

    icmp[0] = 0;
    NetPutBe16(icmp + 2, 0);
    NetPutBe16(icmp + 2, NetChecksum(icmp, n));
    EXPECT(NetParseIcmpEcho(icmp, n, &reply, &id, &seq) && reply, "echo reply");
    icmp[8] ^= 1;
    EXPECT(!NetParseIcmpEcho(icmp, n, &reply, &id, &seq), "a damaged echo is refused");
}

static void TestUdp(void)
{
    UCHAR udp[64];
    static const UCHAR data[3] = { 1, 2, 3 };
    USHORT sp, dp;
    const UCHAR *payload;
    ULONG pn;
    ULONG n = NetBuildUdp(udp, 68, 67, data, 3);

    EXPECT(n == 11 && NetBe16(udp + 4) == 11, "UDP length");
    EXPECT(NetParseUdp(udp, n, &sp, &dp, &payload, &pn) && sp == 68 && dp == 67 && pn == 3 && payload[2] == 3, "UDP read back");
    EXPECT(!NetParseUdp(udp, 10, &sp, &dp, &payload, &pn), "a UDP datagram shorter than its length field is refused");
}

/* What a server would answer: our transaction, an address, and options. */
static ULONG MakeReply(UCHAR *p, UCHAR type, ULONG xid)
{
    UCHAR *q;

    memset(p, 0, 240);
    p[0] = 2;
    p[1] = 1;
    p[2] = 6;
    NetPutBe32(p + 4, xid);
    memcpy(p + 16, ip_us, 4);
    memcpy(p + 28, mac, 6);
    NetPutBe32(p + 236, 0x63825363);
    q = p + 240;
    *q++ = 53; *q++ = 1; *q++ = type;
    *q++ = 54; *q++ = 4; memcpy(q, ip_gw, 4); q += 4;
    *q++ = 1; *q++ = 4; *q++ = 255; *q++ = 255; *q++ = 255; *q++ = 0;
    *q++ = 3; *q++ = 4; memcpy(q, ip_gw, 4); q += 4;
    *q++ = 6; *q++ = 8; memcpy(q, ip_gw, 4); q += 4; *q++ = 8; *q++ = 8; *q++ = 8; *q++ = 8;
    *q++ = 51; *q++ = 4; NetPutBe32(q, 86400); q += 4;
    *q++ = 255;
    return (ULONG)(q - p);
}

static void TestDhcp(void)
{
    UCHAR packet[400], reply[400];
    DHCP_REPLY got;
    ULONG n = DhcpBuild(packet, DHCP_DISCOVER, 0xdeadbeef, mac, NULL, NULL);
    ULONG r;

    EXPECT(packet[0] == 1 && NetBe32(packet + 4) == 0xdeadbeef && memcmp(packet + 28, mac, 6) == 0, "DISCOVER header");
    EXPECT(NetBe16(packet + 10) == 0x8000 && NetBe32(packet + 236) == 0x63825363, "broadcast flag and magic cookie");
    EXPECT(packet[240] == 53 && packet[242] == DHCP_DISCOVER && packet[n - 1] == 255, "message type option and end");

    r = MakeReply(reply, DHCP_OFFER, 0xdeadbeef);
    EXPECT(DhcpParse(reply, r, 0xdeadbeef, mac, &got) && got.type == DHCP_OFFER && memcmp(got.your_ip, ip_us, 4) == 0
           && memcmp(got.server_ip, ip_gw, 4) == 0 && memcmp(got.router, ip_gw, 4) == 0 && got.mask[0] == 255 && got.mask[3] == 0
           && got.dns_count == 2 && got.dns[1][0] == 8 && got.lease_seconds == 86400, "OFFER with all its options");
    EXPECT(!DhcpParse(reply, r, 0x11111111, mac, &got), "a reply to another transaction is ignored");
    EXPECT(!DhcpParse(reply, r, 0xdeadbeef, gateway_mac, &got), "a reply to another client is ignored");
    reply[0] = 1;
    EXPECT(!DhcpParse(reply, r, 0xdeadbeef, mac, &got), "a request is not a reply");
    reply[0] = 2;
    EXPECT(!DhcpParse(reply, 200, 0xdeadbeef, mac, &got), "a short reply is refused");

    n = DhcpBuild(packet, DHCP_REQUEST, 0xdeadbeef, mac, ip_us, ip_gw);
    EXPECT(packet[242] == DHCP_REQUEST && packet[243] == 50 && memcmp(packet + 245, ip_us, 4) == 0
           && packet[249] == 54 && memcmp(packet + 251, ip_gw, 4) == 0, "REQUEST names the address and the server");
    r = MakeReply(reply, DHCP_ACK, 0xdeadbeef);
    EXPECT(DhcpParse(reply, r, 0xdeadbeef, mac, &got) && got.type == DHCP_ACK, "ACK");
    EXPECT(n < 300, "a DHCP message fits one small frame");
}

int main(void)
{
    TestChecksum();
    TestArp();
    TestIcmp();
    TestUdp();
    TestDhcp();
    printf("%s: %d passed, %d failed\n", g_failed ? "FAILED" : "ALL PASSED", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
