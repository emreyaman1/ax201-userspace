/*
 * The card as an ordinary Wi-Fi client (a "station") of an access point, with
 * 802.11 authentication and association done by our own code. Included by
 * fwboot.c after transmit.h. The firmware side (PHY context, MAC context of
 * type station, binding, the station entry of the access point, the management
 * queue, session protection) follows iwx_auth of the OpenBSD iwx driver; the
 * frames are made by dot11.h and netproto.h.
 *
 * Experiment (stage W2/W3 of docs\wifi-client-plan.md), for an open network:
 *   1. listen on the network's channel until its beacon is heard,
 *   2. start the card again as a station of that access point,
 *   3. authenticate, associate,
 *   4. ask for an address (DHCP), find the router (ARP) and ping it.
 * Only counts are printed: no network name, no addresses.
 */
#pragma once

#include "dot11.h"
#include "netproto.h"

#define STATION_STA_ID      0       /* the access point's entry in the firmware */
static BOOL g_hop_test;             /* also try leaving the channel and coming back */
static ULONG g_bridge_seconds;      /* more than 0: carry Windows' traffic this long (bridge.h) */
static char g_wintun_path[MAX_PATH];
static const FW_IMAGE *g_st_fw;
/* Where received IPv4 packets and ARP messages go besides being handled here. */
static void (*g_ip_sink)(const UCHAR *packet, ULONG length);
static void (*g_arp_sink)(const UCHAR *ip, const UCHAR *mac);
static void BridgeRun(const BOOT *boot, ULONG seconds);
static void TogetherTick(const BOOT *boot);
static BOOL WaitForAwdlAddress(ULONG seconds);
static ULONG g_filter_override;     /* nonzero: the MAC context's filter, as it is */
/* A station is given only the frames meant for it. While it is away to listen for
 * AWDL it also asks for every management frame (AWDL's are action frames). */
static BOOL g_listen_wide;
#define MAC_TYPE_STATION    5
#define SCAN_NETWORKS       64

static struct {
    /* what the scan hears */
    char want_ssid[33];
    int want_length;
    BSS_INFO target;
    int target_dbm;
    BOOL found;
    ULONG networks, open, wpa2, wpa3, other;
    UCHAR seen[SCAN_NETWORKS][6];       /* only to count; never printed */
    /* the conversation with the access point */
    int auth_status, assoc_status;
    USHORT aid;
    ULONG beacons, data_frames, bytes_in;
    USHORT sequence;
    ULONG mgmt_rate;
    /* the network layer */
    UCHAR ip[4], router[4];
    UCHAR router_mac[6];
    BOOL have_router_mac;
    ULONG xid;
    DHCP_REPLY dhcp;
    BOOL dhcp_seen;
    USHORT echo_replies, echo_id;
    ULONG deauths;                      /* deauthentication frames from the access point */
    BOOL use_tlc;                       /* the firmware chooses the rate of unicast data */
    USHORT ping_seq;
    ULONG to_us_kind[4][16], to_us_retry[4][16];    /* frames addressed to us, by type and subtype */
    USHORT deauth_reason[4];            /* reason codes of the first deauthentications */
    ULONG deauth_ms[4];                 /* ... and when they came, after the association */
    ULONG64 associated_at;
    UCHAR dhcp_server_mac[6];           /* the hardware address the DHCP replies came from */
    ULONG dbg_data, dbg_qos, dbg_htc, dbg_unparsed, dbg_arp, dbg_arp_replies;
    BOOL arp_asked;
    UCHAR arp_from_mac[6], arp_from_ip[4];
} g_st;

/* The card's own hardware address from its registers (the OEM's strap first,
 * then the OTP), as iwx_set_mac_addr_from_csr reads it. Some networks refuse
 * made-up (locally administered) addresses. The address is never printed. */
static BOOL ReadRealMac(UCHAR *out)
{
    static const ULONG bases[2] = { 0x30, 0x380 };
    static const UCHAR reserved[6] = { 0x02, 0xcc, 0xaa, 0xff, 0xee, 0x00 };
    BOOL found = FALSE;
    int b, strap;

    if (!NicLock()) {
        return FALSE;
    }
    for (b = 0; b < 2 && !found; b++) {
        for (strap = 1; strap >= 0 && !found; strap--) {
            ULONG a0 = Rd(bases[b] + (strap ? 8 : 0));
            ULONG a1 = Rd(bases[b] + (strap ? 12 : 4));
            UCHAR mac[6];

            mac[0] = (UCHAR)(a0 >> 24);
            mac[1] = (UCHAR)(a0 >> 16);
            mac[2] = (UCHAR)(a0 >> 8);
            mac[3] = (UCHAR)a0;
            mac[4] = (UCHAR)(a1 >> 8);
            mac[5] = (UCHAR)a1;
            if ((mac[0] & 1) == 0 && memcmp(mac, reserved, 6) != 0 &&
                (mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]) != 0) {
                memcpy(out, mac, 6);
                found = TRUE;
            }
        }
    }
    NicUnlock();
    return found;
}

/* The firmware may put two padding bytes between a frame's header and body. */
static ULONG UnpadFrame(UCHAR *copy, const UCHAR *frame, ULONG length,
                        BOOL padded)
{
    ULONG header = FrameHeaderLength(frame, length);

    memcpy(copy, frame, length);
    if (padded && header != 0 && header + 2 <= length) {
        memmove(copy + header, copy + header + 2, length - header - 2);
        return length - 2;
    }
    return length;
}

/* ---- the scan ---------------------------------------------------------- */

static void ScanSink(const UCHAR *frame, ULONG length, int dbm, BOOL padded)
{
    BSS_INFO bss;
    ULONG i;

    UNREFERENCED_PARAMETER(padded);
    if (!D11ParseBeacon(frame, length, &bss) ||
        (bss.channel != 0 && bss.channel != g_channel)) {
        return;
    }
    for (i = 0; i < g_st.networks; i++) {
        if (memcmp(g_st.seen[i], bss.bssid, 6) == 0) {
            break;
        }
    }
    if (i == g_st.networks && g_st.networks < SCAN_NETWORKS) {
        memcpy(g_st.seen[g_st.networks++], bss.bssid, 6);
        if (!bss.privacy && !bss.rsn && !bss.wpa1) {
            g_st.open++;
        } else if (bss.sae) {
            g_st.wpa3++;
        } else if (bss.rsn && bss.psk) {
            g_st.wpa2++;
        } else {
            g_st.other++;
        }
    }
    if (bss.ssid_length == g_st.want_length &&
        memcmp(bss.ssid, g_st.want_ssid, (size_t)bss.ssid_length) == 0 &&
        (!g_st.found || dbm > g_st.target_dbm)) {
        g_st.target = bss;
        g_st.target_dbm = dbm;
        g_st.found = TRUE;
    }
}

/* ---- what the access point sends once we are a station ------------------ */

static void HandleEthernet(const D11_PAYLOAD *p)
{
    NET_ARP arp;
    NET_IPV4 ip;

    g_st.data_frames++;
    g_st.bytes_in += p->payload_length;
    if (p->ethertype == 0x0806 &&
        NetParseArp(p->payload, p->payload_length, &arp)) {
        if (g_arp_sink != NULL) {
            g_arp_sink(arp.sender_ip, arp.sender_mac);
        }
        g_st.dbg_arp++;
        if (arp.operation == 2) {
            g_st.dbg_arp_replies++;
        }
        if (arp.operation == 2 && g_st.dhcp_seen &&
            memcmp(arp.sender_ip, g_st.router, 4) == 0) {
            memcpy(g_st.router_mac, arp.sender_mac, 6);
            g_st.have_router_mac = TRUE;
        } else if (arp.operation == 1 && g_st.dhcp_seen &&
                   memcmp(arp.target_ip, g_st.ip, 4) == 0) {
            memcpy(g_st.arp_from_mac, arp.sender_mac, 6);
            memcpy(g_st.arp_from_ip, arp.sender_ip, 4);
            g_st.arp_asked = TRUE;
        }
    } else if (p->ethertype == 0x0800 &&
               (g_ip_sink == NULL || (g_ip_sink(p->payload, p->payload_length), TRUE)) &&
               NetParseIpv4(p->payload, p->payload_length, &ip)) {
        if (ip.protocol == NET_PROTO_UDP) {
            USHORT sport, dport;
            const UCHAR *data;
            ULONG n;
            DHCP_REPLY reply;

            if (NetParseUdp(ip.payload, ip.payload_length, &sport, &dport,
                            &data, &n) && dport == 68 &&
                DhcpParse(data, n, g_st.xid, g_own_address, &reply) &&
                (reply.type == DHCP_OFFER || reply.type == DHCP_ACK) &&
                !(g_st.dhcp_seen && g_st.dhcp.type == DHCP_ACK)) {
                g_st.dhcp = reply;
                g_st.dhcp_seen = TRUE;
                memcpy(g_st.dhcp_server_mac, p->source, 6);
            }
        } else if (ip.protocol == NET_PROTO_ICMP) {
            BOOL reply;
            USHORT id, seq;

            if (NetParseIcmpEcho(ip.payload, ip.payload_length, &reply, &id,
                                 &seq) && reply && id == g_st.echo_id) {
                g_st.echo_replies++;
            }
        }
    }
}

static void StationSink(const UCHAR *frame, ULONG length, int dbm, BOOL padded)
{
    UCHAR copy[2400];
    ULONG n;
    D11_PAYLOAD payload;
    USHORT aid = 0;
    int status;

    UNREFERENCED_PARAMETER(dbm);
    if (length < 10 || length > sizeof(copy)) {
        return;
    }
    n = UnpadFrame(copy, frame, length, padded);
    if (n >= 10 && memcmp(copy + 4, g_own_address, 6) == 0) {
        g_st.to_us_kind[(copy[0] >> 2) & 3][copy[0] >> 4]++;
        if (copy[1] & D11_RETRY) {
            g_st.to_us_retry[(copy[0] >> 2) & 3][copy[0] >> 4]++;
        }
    }
    if (copy[0] == D11_BEACON) {
        if (n >= 22 && memcmp(copy + 16, g_st.target.bssid, 6) == 0) {
            g_st.beacons++;
        }
        return;
    }
    if ((copy[0] == D11_DEAUTH || copy[0] == D11_DISASSOC) &&
        memcmp(copy + 16, g_st.target.bssid, 6) == 0) {
        if (g_st.deauths < 4 && n >= D11_HEADER + 2) {
            g_st.deauth_reason[g_st.deauths] = D11Le16(copy + D11_HEADER);
            g_st.deauth_ms[g_st.deauths] = (ULONG)((Microseconds() - g_st.associated_at) / 1000);
        }
        g_st.deauths++;
        return;
    }
    status = D11ParseAuth(copy, n, g_st.target.bssid, g_own_address);
    if (status >= 0) {
        g_st.auth_status = status;
        return;
    }
    status = D11ParseAssocResp(copy, n, g_st.target.bssid, g_own_address,
                               &aid);
    if (status >= 0) {
        g_st.assoc_status = status;
        g_st.aid = aid;
        return;
    }
    {
        BOOL data = (copy[0] & 0x0c) == 0x08 && !(copy[0] & 0x40) && n >= 24 &&
                    (copy[1] & 3) == D11_FROM_DS &&
                    memcmp(copy + 10, g_st.target.bssid, 6) == 0;

        if (data) {
            g_st.dbg_data++;
            if (copy[0] & 0x80) {
                g_st.dbg_qos++;
            }
            if (copy[1] & 0x80) {
                g_st.dbg_htc++;
            }
        }
        if (D11ParseData(copy, n, g_st.target.bssid, &payload)) {
            HandleEthernet(&payload);
        } else if (data) {
            g_st.dbg_unparsed++;
        }
    }
}

/* ---- the firmware's side of being a station ------------------------------ */

/* The rates the firmware may answer at: the network's basic rates, and every
 * mandatory rate below them (as iwx_ack_rates does). */
static void StationAckRates(const BSS_INFO *bss, ULONG *cck_out,
                            ULONG *ofdm_out)
{
    static const UCHAR units[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96,
                                     108 };
    int lowest_cck = -1, lowest_ofdm = -1, k, i;
    ULONG cck = 0, ofdm = 0;

    for (k = 0; k < 12; k++) {
        BOOL basic = FALSE;

        if (k < 4 && g_channel > 14) {
            continue;
        }
        for (i = 0; i < bss->rate_count; i++) {
            if ((bss->rates[i] & 0x7f) == units[k] && (bss->rates[i] & 0x80)) {
                basic = TRUE;
            }
        }
        if (!basic) {
            continue;
        }
        if (k < 4) {
            cck |= 1u << k;
            if (lowest_cck == -1 || lowest_cck > k) {
                lowest_cck = k;
            }
        } else {
            ofdm |= 1u << (k - 4);
            if (lowest_ofdm == -1 || lowest_ofdm > k) {
                lowest_ofdm = k;
            }
        }
    }
    if (8 < lowest_ofdm) {
        ofdm |= 1u << (8 - 4);          /* 24 Mbit/s */
    }
    if (6 < lowest_ofdm) {
        ofdm |= 1u << (6 - 4);          /* 12 Mbit/s */
    }
    ofdm |= 1u;                         /* 6 Mbit/s */
    if (3 < lowest_cck) {
        cck |= 1u << 3;                 /* 11 Mbit/s */
    }
    if (2 < lowest_cck) {
        cck |= 1u << 2;                 /* 5.5 Mbit/s */
    }
    if (1 < lowest_cck) {
        cck |= 1u << 1;                 /* 2 Mbit/s */
    }
    cck |= 1u;                          /* 1 Mbit/s */
    *cck_out = cck;
    *ofdm_out = ofdm;
}

/* What the access point granted, for the MAC context: HT and its protection
 * mode (link.h sets these; the experiments leave them 0). */
static BOOL g_mac_ht;
static UCHAR g_mac_protection;

/* Adds (or changes) the MAC context of type station for this access point. */
static BOOL SendStationMac(const BOOT *boot, ULONG action, BOOL associated)
{
    /* the usual EDCA parameters, in the order background, best effort, video,
     * voice: cw_min, cw_max, aifsn, txop in units of 32 microseconds */
    static const USHORT edca[4][4] = {
        { 15, 1023, 7, 0 }, { 15, 1023, 3, 0 }, { 7, 15, 2, 94 * 32 },
        { 3, 7, 2, 47 * 32 },
    };
    const BSS_INFO *bss = &g_st.target;
    MAC_CONTEXT mac;
    ULONG cck, ofdm;
    int i;

    memset(&mac, 0, sizeof(mac));
    mac.action = action;
    mac.mac_type = MAC_TYPE_STATION;
    memcpy(mac.node_address, g_own_address, 6);
    memcpy(mac.bssid, bss->bssid, 6);
    StationAckRates(bss, &cck, &ofdm);
    mac.cck_rates = cck;
    mac.ofdm_rates = ofdm;
    mac.short_preamble = (bss->capabilities & D11_CAP_SHORT_PRE) ? 0x20 : 0;
    mac.short_slot = (bss->capabilities & D11_CAP_SHORT_SLOT) ? 0x10 : 0;
    for (i = 0; i < 4; i++) {
        mac.ac[i].cw_min = edca[i][0];
        mac.ac[i].cw_max = edca[i][1];
        mac.ac[i].aifsn = (UCHAR)edca[i][2];
        mac.ac[i].fifos = (UCHAR)(1 << i);
        mac.ac[i].txop = edca[i][3];
    }
    mac.filter_flags = 0x4 | ((associated && !g_listen_wide) ? 0 : 0x40) |
                       (g_listen_wide ? 0x2 : 0);   /* group frames; beacons until
                                                       associated; all management
                                                       frames when listening wide */
    if (g_filter_override != 0) {
        mac.filter_flags = g_filter_override;
    }
    if (associated && g_mac_ht) {
        mac.qos_flags = 0x1 | 0x2;          /* update EDCA, HT */
        if (g_mac_protection == 1 || g_mac_protection == 3) {
            /* non-members or non-HT stations around: protect HT frames */
            mac.protection_flags = (1u << 23) | (1u << 24);
        }
    }
    mac.data[0] = associated ? 1 : 0;
    mac.data[4] = bss->beacon_interval;
    mac.data[6] = bss->beacon_interval;                 /* DTIM interval */
    mac.data[8] = 10;                                   /* listen interval */
    mac.data[9] = associated ? g_st.aid : 0;
    return SendCommand(boot, "MAC_CONTEXT", GROUP_LONG, 0x28, &mac,
                       sizeof(mac));
}

/* From "idle" to a station that may send to its access point: iwx_auth. */
static BOOL StartStation(const BOOT *boot, const FW_IMAGE *fw)
{
    ADD_STATION station;
    ULONG binding[7] = { 0 };
    ULONG protect[6] = { 0 };
    int version = FwCommandVersion(fw, GROUP_LONG, 0x08);
    ULONG duration = g_st.target.beacon_interval * 9;

    if (version != 3 && version != 4) {
        printf("Beklenmeyen PHY_CONTEXT surumu: %d\n", version);
        return FALSE;
    }
    if (!SendChannel(boot, fw, CTXT_ADD, 1) ||
        !SendStationMac(boot, CTXT_ADD, FALSE)) {
        return FALSE;
    }
    binding[1] = CTXT_ADD;
    binding[2] = 0;
    binding[3] = 0xffffffff;
    binding[4] = 0xffffffff;
    if (!SendChecked(boot, "BINDING", 0x2b, binding, sizeof(binding), 0)) {
        return FALSE;
    }
    memset(&station, 0, sizeof(station));
    station.sta_id = STATION_STA_ID;
    station.station_type = 0;                           /* a link to an AP */
    memcpy(station.address, g_st.target.bssid, 6);
    station.station_flags_mask = (3u << 26) | (3u << 28);
    if (!SendChecked(boot, "ADD_STA", 0x18, &station, sizeof(station), 1)) {
        return FALSE;
    }
    if (!SendChannel(boot, fw, CTXT_MODIFY,
                     (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2
                                                                       : 1)) {
        return FALSE;
    }
    g_tx_sta = STATION_STA_ID;
    if (!EnableTransmitQueue(boot, fw)) {
        return FALSE;
    }
    /* Keep the card on the channel while we authenticate and associate. */
    protect[0] = 0;                                     /* mac id 0, colour 0 */
    protect[1] = CTXT_ADD;
    protect[2] = 0;                                     /* for association */
    protect[3] = duration != 0 ? duration : 900;
    return SendCommand(boot, "SESSION_PROTECTION", 0x03, 0x05, protect,
                       sizeof(protect));
}

/* Rate control (TLC_MNG_CONFIG): the firmware picks the rate of unicast data
 * from the rates the network supports. A station that is not HT: iwx_rs_init. */
static BOOL SendRateConfig(const BOOT *boot, const FW_IMAGE *fw)
{
    static const UCHAR units[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96,
                                     108 };
    int version = FwCommandVersion(fw, GROUP_DATA_PATH, 0x0f);
    UCHAR cmd[28] = { 0 };
    USHORT bitmap = 0;
    int i, k;

    for (i = 0; i < g_st.target.rate_count; i++) {
        for (k = 0; k < 12; k++) {
            if ((g_st.target.rates[i] & 0x7f) == units[k]) {
                bitmap |= (USHORT)(1u << k);
            }
        }
    }
    if (bitmap == 0 || (version != 3 && version != 4)) {
        printf("Hiz ayari yapilamiyor (surum %d, hiz kumesi 0x%04x).\n", version, bitmap);
        return FALSE;
    }
    cmd[0] = STATION_STA_ID;
    cmd[4] = 0;                         /* 20 MHz */
    cmd[5] = 0;                         /* not HT */
    cmd[6] = 1;                         /* chain A */
    *(USHORT *)(cmd + 10) = bitmap;
    *(USHORT *)(cmd + (version == 4 ? 24 : 20)) = 2352;     /* longest frame */
    return SendCommand(boot, "TLC_MNG_CONFIG", GROUP_DATA_PATH, 0x0f, cmd,
                       sizeof(cmd));
}

/* Starts the card from scratch as a station of g_st.target. */
static BOOL BringUpStation(const FW_IMAGE *fw, BOOT *boot, ULONG hw_rev,
                           ULONG raw_rev)
{
    g_current_block = 0;
    g_used = 0;
    g_command_next = 0;
    g_channel = g_st.target.channel;
    memset(g_block[0].view, 0, BLOCK_BYTES);
    memset(g_pages_view, 0, (size_t)RX_RING_COUNT * RX_BUFFER_BYTES);
    memset(&g_heard, 0, sizeof(g_heard));
    memset(&g_tx, 0, sizeof(g_tx));
    memset(&g_radio, 0, sizeof(g_radio));
    if (!BuildBootMemory(fw, boot, (USHORT)raw_rev)) {
        return FALSE;
    }
    return StartHardware() && KickFirmware(boot, hw_rev, fw->phy_config) &&
           WaitForAlive(boot) && TalkToFirmware(boot) &&
           ConfigureDevice(boot, fw) && StartStation(boot, fw);
}

/* ---- sending ------------------------------------------------------------- */

/* The rate (new notation) of the lowest basic rate: what the access point
 * certainly hears. */
static ULONG LowestBasicRate(const BSS_INFO *bss)
{
    static const UCHAR cck_units[4] = { 2, 4, 11, 22 };
    static const UCHAR ofdm_units[8] = { 12, 18, 24, 36, 48, 72, 96, 108 };
    int best = 255, i, k;

    for (i = 0; i < bss->rate_count; i++) {
        if ((bss->rates[i] & 0x80) && (bss->rates[i] & 0x7f) < best) {
            best = bss->rates[i] & 0x7f;
        }
    }
    if (best == 255) {
        best = g_channel > 14 ? 12 : 2;
    }
    for (k = 0; k < 4; k++) {
        if (cck_units[k] == best && g_channel <= 14) {
            return (1u << 14) | (ULONG)k;
        }
    }
    for (k = 0; k < 8; k++) {
        if (ofdm_units[k] == best) {
            return (1u << 14) | (1u << 8) | (ULONG)k;
        }
    }
    return RATE_OFDM_6M;
}

static BOOL SendManagement(const BOOT *boot, const UCHAR *frame, ULONG length,
                           const char *name)
{
    BOOL ok = SendFrame(boot, frame, length, g_st.mgmt_rate, TRUE);

    printf("  %s gonderildi: %s, firmware durumu 0x%02lx\n", name,
           ok ? "tamam" : "SIRAYA ALINAMADI", g_tx.last_status);
    return ok;
}

static BOOL SendIp(const BOOT *boot, const UCHAR *destination_mac,
                   const UCHAR *source_ip, const UCHAR *destination_ip,
                   UCHAR protocol, const UCHAR *payload, ULONG length)
{
    UCHAR packet[1600], frame[1700];
    ULONG n = NetBuildIpv4(packet, source_ip, destination_ip, protocol,
                           (USHORT)(g_st.sequence * 7), payload, length);
    ULONG total = D11BuildData(frame, g_st.target.bssid, g_own_address,
                               destination_mac, g_st.sequence++, 0x0800,
                               packet, n, 0);

    return SendFrame(boot, frame, total,
                     (g_st.use_tlc && !(destination_mac[0] & 1)) ? 0 : g_st.mgmt_rate,
                     TRUE);
}

static BOOL SendArp(const BOOT *boot, USHORT operation,
                    const UCHAR *destination_mac, const UCHAR *target_mac,
                    const UCHAR *target_ip)
{
    UCHAR packet[28], frame[100];
    ULONG n = NetBuildArp(packet, operation, g_own_address, g_st.ip,
                          target_mac, target_ip);
    ULONG total = D11BuildData(frame, g_st.target.bssid, g_own_address,
                               destination_mac, g_st.sequence++, 0x0806,
                               packet, n, 0);

    return SendFrame(boot, frame, total, g_st.mgmt_rate, TRUE);
}

static BOOL SendDhcp(const BOOT *boot, UCHAR type)
{
    static const UCHAR none[4] = { 0, 0, 0, 0 };
    static const UCHAR everyone[4] = { 255, 255, 255, 255 };
    static const UCHAR broadcast[6] = { 255, 255, 255, 255, 255, 255 };
    UCHAR message[400], udp[420];
    ULONG n = DhcpBuild(message, type, g_st.xid, g_own_address,
                        type == DHCP_REQUEST ? g_st.dhcp.your_ip : NULL,
                        type == DHCP_REQUEST ? g_st.dhcp.server_ip : NULL);
    ULONG u = NetBuildUdp(udp, 68, 67, message, n);

    return SendIp(boot, broadcast, none, everyone, NET_PROTO_UDP, udp, u);
}

/* Handles what the network layer asked of us meanwhile (an ARP for our own
 * address); called whenever we wait. */
static BOOL ServiceStation(const BOOT *boot)
{
    if (g_st.arp_asked && !g_away) {
        UCHAR mac[6], ip[4];

        g_st.arp_asked = FALSE;
        memcpy(mac, g_st.arp_from_mac, 6);
        memcpy(ip, g_st.arp_from_ip, 4);
        return SendArp(boot, 2, mac, mac, ip);
    }
    return TRUE;
}

typedef BOOL (*STATE_TEST)(void);

/* Waits up to `milliseconds` for the test to come true. */
static BOOL WaitUntil(const BOOT *boot, ULONG milliseconds, STATE_TEST test)
{
    ULONG64 end = Microseconds() + (ULONG64)milliseconds * 1000;

    while (!test()) {
        if (!Pump(boot) || !ServiceStation(boot) || Microseconds() > end) {
            return test();
        }
        Sleep(1);
    }
    return TRUE;
}

static BOOL AuthDone(void)       { return g_st.auth_status >= 0; }
static BOOL AssocDone(void)      { return g_st.assoc_status >= 0; }
static BOOL OfferSeen(void)      { return g_st.dhcp_seen; }
static BOOL AckSeen(void)        { return g_st.dhcp_seen && g_st.dhcp.type == DHCP_ACK; }
static BOOL RouterKnown(void)    { return g_st.have_router_mac; }
static ULONG g_echo_target;
static BOOL EchoReached(void)    { return g_st.echo_replies >= g_echo_target; }

/* Pings the router `count` times, 700 ms apart at most; how many were answered. */
static ULONG PingRouter(const BOOT *boot, int count)
{
    static const UCHAR data[8] = { 'a', 'x', 'd', 'r', 'o', 'p', '0', '1' };
    ULONG before = g_st.echo_replies;
    int i;

    for (i = 0; i < count; i++) {
        UCHAR echo[32];
        ULONG e = NetBuildIcmpEcho(echo, FALSE, g_st.echo_id, g_st.ping_seq++,
                                   data, sizeof(data));

        g_echo_target = g_st.echo_replies + 1;
        SendIp(boot, g_st.router_mac, g_st.ip, g_st.router, NET_PROTO_ICMP,
               echo, e);
        WaitUntil(boot, 700, EchoReached);
    }
    return g_st.echo_replies - before;
}

/* The steps after the firmware is ready. TRUE if the network layer works. */
static BOOL JoinAndTalk(const BOOT *boot)
{
    UCHAR frame[600];
    ULONG n;
    int attempt;
    ULONG replies;
    static const UCHAR broadcast[6] = { 255, 255, 255, 255, 255, 255 };
    static const UCHAR zero[6] = { 0 };

    g_st.mgmt_rate = LowestBasicRate(&g_st.target);
    printf("Yonetim cerceveleri icin hiz kodu 0x%04lx\n", g_st.mgmt_rate);
    g_st.auth_status = g_st.assoc_status = -1;
    g_frame_sink = StationSink;
    PumpFor(boot, 300);

    for (attempt = 0; attempt < 5 && !AuthDone(); attempt++) {
        n = D11BuildAuth(frame, g_st.target.bssid, g_own_address,
                         g_st.sequence++);
        SendManagement(boot, frame, n, "kimlik dogrulama istegi");
        WaitUntil(boot, 700, AuthDone);
    }
    printf("Kimlik dogrulama: %s (durum %d), %lu isaret cercevesi duyuldu\n",
           g_st.auth_status == 0 ? "KABUL" : "ALINAMADI", g_st.auth_status,
           g_st.beacons);
    if (g_st.auth_status != 0) {
        return FALSE;
    }
    for (attempt = 0; attempt < 5 && !AssocDone(); attempt++) {
        n = D11BuildAssocReq(frame, g_st.target.bssid, g_own_address,
                             g_st.sequence++, &g_st.target, NULL, 0);
        SendManagement(boot, frame, n, "iliskilendirme istegi");
        WaitUntil(boot, 700, AssocDone);
    }
    printf("Iliskilendirme: %s (durum %d)\n",
           g_st.assoc_status == 0 ? "KABUL" : "ALINAMADI", g_st.assoc_status);
    if (g_st.assoc_status != 0) {
        return FALSE;
    }
    if (!SendStationMac(boot, CTXT_MODIFY, TRUE)) {
        printf("MAC baglami 'iliskili' olarak guncellenemedi.\n");
        return FALSE;
    }
    g_st.associated_at = Microseconds();
    printf("MAC baglami iliskili olarak guncellendi.\n");
    g_st.use_tlc = SendRateConfig(boot, g_st_fw);
    printf("Hiz ayari (firmware secer): %s\n", g_st.use_tlc ? "yapildi" : "YAPILAMADI, sabit hiz");

    /* An address from the network's DHCP server. */
    g_st.xid = (ULONG)(Microseconds() & 0xffffffff);
    for (attempt = 0; attempt < 5 && !OfferSeen(); attempt++) {
        SendDhcp(boot, DHCP_DISCOVER);
        WaitUntil(boot, 1500, OfferSeen);
    }
    printf("DHCP teklifi: %s\n", g_st.dhcp_seen ? "GELDI" : "GELMEDI");
    if (!g_st.dhcp_seen) {
        return FALSE;
    }
    for (attempt = 0; attempt < 4 && !AckSeen(); attempt++) {
        SendDhcp(boot, DHCP_REQUEST);
        WaitUntil(boot, 1500, AckSeen);
    }
    printf("DHCP onayi: %s; kira suresi %lu sn, yonlendirici %s, DNS sayisi %d\n",
           AckSeen() ? "GELDI" : "GELMEDI", g_st.dhcp.lease_seconds,
           (g_st.dhcp.router[0] | g_st.dhcp.router[1] | g_st.dhcp.router[2] |
            g_st.dhcp.router[3]) ? "var" : "yok", g_st.dhcp.dns_count);
    if (!AckSeen()) {
        return FALSE;
    }
    memcpy(g_st.ip, g_st.dhcp.your_ip, 4);
    memcpy(g_st.router, g_st.dhcp.router, 4);

    /* The router's hardware address, then a ping to it. */
    for (attempt = 0; attempt < 5 && !RouterKnown(); attempt++) {
        SendArp(boot, 1, broadcast, zero, g_st.router);
        printf("  ARP istegi gonderildi: firmware durumu 0x%02lx\n", g_tx.last_status);
        WaitUntil(boot, 800, RouterKnown);
    }
    if (!g_st.have_router_mac && memcmp(g_st.dhcp.server_ip, g_st.router, 4) == 0) {
        /* The DHCP server is the router (usual): its replies carry its address. */
        memcpy(g_st.router_mac, g_st.dhcp_server_mac, 6);
        g_st.have_router_mac = TRUE;
        printf("  ARP cevap vermedi; yonlendiricinin adresi DHCP cevabindan alindi.\n");
    }
    if (!g_st.have_router_mac) {
        int t, k;

        printf("  Ayrilma/kimlik kaldirma cercevesi: %lu; ilk nedenler:", g_st.deauths);
        for (t = 0; t < 4 && (ULONG)t < g_st.deauths; t++) {
            printf(" neden %u (%lu ms sonra);", g_st.deauth_reason[t], g_st.deauth_ms[t]);
        }
        printf("\n");
        printf("  Bize adresli cerceveler (tur/alt tur: sayi, tekrar):");
        for (t = 0; t < 4; t++) {
            for (k = 0; k < 16; k++) {
                if (g_st.to_us_kind[t][k] != 0) {
                    printf(" %d/%d: %lu, %lu;", t, k, g_st.to_us_kind[t][k], g_st.to_us_retry[t][k]);
                }
            }
        }
        printf("\n");
    }
    if (!g_st.have_router_mac) {
        printf("  ARP ayrintisi: AP'den %lu veri cercevesi (QoS %lu, HTC %lu, cozulemeyen %lu), "
               "ARP mesaji %lu (cevap %lu), yonlendirici ayni alt agda: %s\n",
               g_st.dbg_data, g_st.dbg_qos, g_st.dbg_htc, g_st.dbg_unparsed,
               g_st.dbg_arp, g_st.dbg_arp_replies,
               ((NetBe32(g_st.router) ^ NetBe32(g_st.ip)) & NetBe32(g_st.dhcp.mask)) == 0 ? "evet" : "HAYIR");
    }
    printf("Yonlendiricinin adresi (ARP): %s\n",
           g_st.have_router_mac ? "ogrenildi" : "OGRENILEMEDI");
    if (!g_st.have_router_mac) {
        return FALSE;
    }
    g_st.echo_id = 0xa201;
    replies = PingRouter(boot, 4);
    PumpFor(boot, 300);
    printf("Ping: 4 paket gonderildi, %lu cevap geldi\n", replies);
    return replies > 0;
}

/* The question behind the whole plan: can the card leave the access point's
 * channel for AWDL's and come back without losing the connection? The access
 * point is told we are asleep before we go and awake when we are back. */
static void HopTest(const FW_IMAGE *fw, const BOOT *boot)
{
    /* The first visit lasts until the iPhone is heard (at most 25 s), the second
     * is a fixed stay about as long as a photo transfer. */
    static const ULONG dwell_ms[2] = { 25000, 8000 };
    const int home = g_channel;
    const int away = home == 6 ? 1 : 6;
    ULONG chains = (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2 : 1;
    int i;

    printf("--- 3. Kanal degistirme denemesi: %d -> %d -> %d ---\n", home, away,
           home);
    for (i = 0; i < 2; i++) {
        UCHAR frame[64];
        ULONG waited;
        ULONG frames = g_heard.frames, awdl = g_heard.awdl;
        ULONG beacons = g_st.beacons, deauths = g_st.deauths;
        ULONG64 t0, t1, t2;
        ULONG replies;

        SendManagement(boot, frame,
                       D11BuildNull(frame, g_st.target.bssid, g_own_address,
                                    g_st.sequence++, TRUE), "uyuyorum bildirimi");
        g_listen_wide = TRUE;
        if (!SendStationMac(boot, CTXT_MODIFY, TRUE)) {
            printf("Filtre genisletilemedi.\n");
            g_listen_wide = FALSE;
            return;
        }
        t0 = Microseconds();
        g_channel = away;
        if (!SendChannel(boot, fw, CTXT_MODIFY, chains)) {
            printf("Kanal %d'ye gecilemedi.\n", away);
            g_channel = home;
            return;
        }
        t1 = Microseconds();
        {
            ULONG64 until = Microseconds() + (ULONG64)dwell_ms[i] * 1000;

            while (Microseconds() < until && Pump(boot)) {
                if (i == 0 && g_heard.awdl - awdl >= 3) {
                    break;
                }
                Sleep(1);
            }
        }
        waited = (ULONG)((Microseconds() - t1) / 1000);
        printf("  %lu ms kanal %d'de kalindi: %lu cerceve duyuldu, bunlardan %lu AWDL; son "
               "cercevenin kanali %d\n", waited, away,
               g_heard.frames - frames, g_heard.awdl - awdl, g_heard.channel);
        frames = g_heard.frames;
        g_channel = home;
        t2 = Microseconds();
        if (!SendChannel(boot, fw, CTXT_MODIFY, chains)) {
            printf("Kanal %d'ye donulemedi.\n", home);
            return;
        }
        g_listen_wide = FALSE;
        SendStationMac(boot, CTXT_MODIFY, TRUE);
        printf("  kanal degistirme komutu: gidis %lu ms, donus %lu ms\n",
               (ULONG)((t1 - t0) / 1000), (ULONG)((Microseconds() - t2) / 1000));
        PumpFor(boot, 300);
        SendManagement(boot, frame,
                       D11BuildNull(frame, g_st.target.bssid, g_own_address,
                                    g_st.sequence++, FALSE), "uyandim bildirimi");
        replies = PingRouter(boot, 4);
        printf("  donus sonrasi: %lu isaret cercevesi duyuldu, ping %lu/4, "
               "ayrilma cercevesi %lu, ev kanalinda %lu cerceve\n",
               g_st.beacons - beacons, replies, g_st.deauths - deauths,
               g_heard.frames - frames);
    }
}

/* The whole experiment. */
static BOOL StationExperiment(const FW_IMAGE *fw, BOOT *boot, ULONG hw_rev,
                              ULONG raw_rev, const char *ssid, int channel)
{
    ULONG stopped = 0;
    DWORD got = 0;
    ULONG64 end;
    BOOL ok;

    memset(&g_st, 0, sizeof(g_st));
    g_st_fw = fw;
    if (g_together && !WaitForAwdlAddress(120)) {
        return FALSE;
    }
    if (!g_together) {
        UCHAR real[6];

        if (ReadRealMac(real)) {
            memcpy(g_own_address, real, 6);
            printf("Kartin gercek donanim adresi kullaniliyor (yerel olarak yonetilen bit: %s).\n",
                   (real[0] & 2) ? "acik" : "kapali");
        } else {
            printf("Gercek donanim adresi okunamadi; uydurma adres kullaniliyor.\n");
        }
    }
    g_st.want_length = (int)strlen(ssid);
    if (g_st.want_length > 32) {
        printf("Ag adi cok uzun.\n");
        return FALSE;
    }
    memcpy(g_st.want_ssid, ssid, (size_t)g_st.want_length);

    printf("--- 1. Agin isaret cercevesi araniyor (kanal %d) ---\n", channel);
    g_mode = &g_modes[0];
    if (!BringUp(fw, boot, hw_rev, raw_rev, channel)) {
        PrintState("hata aninda", boot);
        return FALSE;
    }
    g_frame_sink = ScanSink;
    end = Microseconds() + 12000000;
    while (Microseconds() < end && (!g_st.found || Microseconds() + 11000000 > end)) {
        if (!Pump(boot)) {
            break;
        }
        Sleep(1);
    }
    g_frame_sink = NULL;
    DeviceIoControl(g_device, IOCTL_AXPROBE_STOP, NULL, 0, &stopped,
                    sizeof(stopped), &got, NULL);
    printf("Bu kanalda %lu erisim noktasi duyuldu (acik %lu, WPA2 %lu, WPA3 %lu, "
           "diger %lu).\n", g_st.networks, g_st.open, g_st.wpa2, g_st.wpa3,
           g_st.other);
    if (!g_st.found) {
        printf("Aranan ag bu kanalda duyulmadi.\n");
        return FALSE;
    }
    printf("Aranan ag bulundu: %s, hiz sayisi %d, HT %s.\n",
           g_st.target.privacy ? "SIFRELI (bu deneme yalniz acik agi destekler)"
                               : "acik",
           g_st.target.rate_count, g_st.target.ht ? "var" : "yok");
    if (g_st.target.privacy || g_st.target.rsn || g_st.target.wpa1) {
        return FALSE;
    }

    printf("--- 2. Kart istasyon olarak yeniden baslatiliyor ---\n");
    g_channel = g_st.target.channel != 0 ? g_st.target.channel : channel;
    g_st.target.channel = g_channel;
    ok = BringUpStation(fw, boot, hw_rev, raw_rev);
    if (!ok) {
        PrintState("hata aninda", boot);
    } else {
        ok = JoinAndTalk(boot);
        if (ok && g_hop_test) {
            HopTest(fw, boot);
        }
        if (ok && g_bridge_seconds > 0) {
            BridgeRun(boot, g_bridge_seconds);
        }
        if (g_st.assoc_status == 0) {
            UCHAR frame[64];
            ULONG n = D11BuildDeauth(frame, g_st.target.bssid, g_own_address,
                                     g_st.sequence++, 3);

            SendManagement(boot, frame, n, "ayrilma bildirimi");
        }
    }
    g_frame_sink = NULL;
    printf("Ozet: %lu cerceve duyuldu, bize adresli %lu (tekrar isaretli %lu); "
           "gonderilen %lu, kabul edilen %lu, basarisiz %lu, cevapsiz %lu\n",
           g_heard.frames, g_heard.to_us, g_heard.to_us_retried, g_tx.sent,
           g_tx.succeeded, g_tx.failed, g_tx.silent);
    DeviceIoControl(g_device, IOCTL_AXPROBE_STOP, NULL, 0, &stopped,
                    sizeof(stopped), &got, NULL);
    printf("DMA durdu: %s\n", stopped ? "evet" : "onay gelmedi, sifirlandi");
    return ok;
}
