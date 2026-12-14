/*
 * The card behind the link (link.h): its LINK_RADIO, made of the commands the
 * experiments proved (listening, station, channel, transmit) plus the keys and
 * the HT settings. Included by fwboot.c after station.h, bridge.h and serve.h.
 * Keys, HT station settings and HT rates follow the OpenBSD iwx driver
 * (iwx_add_sta_key, iwx_add_sta_cmd, iwx_rs_init).
 *
 * Received frames are queued, not handled where they arrive: handling one may
 * send a frame or a command, which itself reads from the card.
 */
#pragma once

#define LINK_QUEUE        256
#define LINK_FRAME_BYTES  2400

static const UCHAR AWDL_CELL[6] = { 0x00, 0x25, 0x00, 0xff, 0x94, 0x73 };

typedef struct {
    UCHAR frame[LINK_FRAME_BYTES];
    ULONG length;
    int dbm;
    BOOL decrypted;
} LINK_FRAME;

static struct {
    LINK link;
    const FW_IMAGE *fw;
    BOOT *boot;
    ULONG hw_rev, raw_rev;
    BOOL listening;                 /* the card is a receiver (a scan) */
    BOOL station;                   /* the card is a station */
    int home_channel;
    LINK_FRAME queue[LINK_QUEUE];
    ULONG head, tail, overflow;
    ULONG rx_told, tx_told;         /* diagnostic lines of this attempt */
    ULONG64 last_traffic;           /* GetTickCount64 */
} g_ln;

static BOOL LinkCardUp(void)
{
    return g_ln.listening || g_ln.station;
}

static ULONG LinkChains(void)
{
    return (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2 : 1;
}

/* Called for every frame the card hands over, from inside Pump. */
static void LinkSink(const UCHAR *frame, ULONG length, int dbm, BOOL padded)
{
    LINK_FRAME *slot;
    ULONG header;
    BOOL decrypted;

    if (length < 10 || length > LINK_FRAME_BYTES) {
        return;
    }
    /* AWDL's program wants every frame while we hear AWDL's channel. */
    if (g_ln.station && (LinkElsewhere(&g_ln.link) || g_ln.link.shared)) {
        ForwardFrame(frame, length, dbm, padded);
        if ((frame[0] & 0x0c) == 0x08 && length >= D11_HEADER &&
            memcmp(frame + 4, g_own_address, 6) == 0 &&
            memcmp(frame + 16, AWDL_CELL, 6) == 0) {
            LinkAwdlSeen(&g_ln.link, GetTickCount64());
        }
    }
    /* Only what the link reads is queued: on a busy channel everything else
     * would push our own frames out. */
    if (length < D11_HEADER || (frame[0] & 0x0c) == 0x04) {
        return;
    }
    if (g_ln.station) {
        if (memcmp(frame + 10, g_st.target.bssid, 6) != 0 ||
            (!(frame[4] & 1) && memcmp(frame + 4, g_own_address, 6) != 0)) {
            return;
        }
    } else if (frame[0] != D11_BEACON && frame[0] != D11_PROBE_RESP) {
        return;
    }
    if ((g_ln.tail + 1) % LINK_QUEUE == g_ln.head) {
        g_ln.overflow++;
        return;
    }
    slot = &g_ln.queue[g_ln.tail];
    header = FrameHeaderLength(frame, length);
    decrypted = length >= 2 && (frame[1] & D11_PROTECTED) != 0 &&
                (g_frame_status & (7u << 8)) == (2u << 8) &&     /* CCMP */
                (g_frame_status & (1u << 11)) != 0 &&            /* done */
                (g_frame_status & (1u << 6)) != 0;               /* MIC ok */
    if (decrypted && header != 0) {
        header += 8;                /* the CCMP header comes before padding */
    }
    slot->length = D11TrimReceived(slot->frame, frame, length, header, padded,
                                   g_frame_trailer);
    /* The first management frames of a joining attempt, for the log: no
     * addresses, only what kind and how the card delivered it. */
    if (g_ln.station && (frame[0] & 0x0c) == 0 && frame[0] != D11_BEACON &&
        g_ln.rx_told < 16) {
        ULONG whole = padded && header != 0 && header + 2 <= length
                          ? length - 2
                          : length;

        g_ln.rx_told++;
        printf("  alindi: yonetim alt turu %u, %lu bayt, kalinti %lu, FCS %s\n",
               frame[0] >> 4, length, g_frame_trailer,
               D11HasFcs(slot->frame, whole) ? "duruyor" : "yok");
    }
    slot->dbm = dbm;
    slot->decrypted = decrypted;
    g_ln.tail = (g_ln.tail + 1) % LINK_QUEUE;
}

/* Gives the link the frames that have arrived. */
static void LinkDrain(void)
{
    while (g_ln.head != g_ln.tail) {
        static LINK_FRAME frame;

        frame = g_ln.queue[g_ln.head];
        g_ln.head = (g_ln.head + 1) % LINK_QUEUE;
        LinkReceive(&g_ln.link, frame.frame, frame.length, frame.dbm,
                    frame.decrypted, GetTickCount64());
    }
}

static void LinkStopCard(void)
{
    ULONG stopped = 0;
    DWORD got = 0;

    g_frame_sink = NULL;
    if (g_ln.station) {
        printf("  istasyon ozeti: %lu cerceve duyuldu, bize %lu; gonderilen "
               "%lu, kabul %lu, basarisiz %lu, cevapsiz %lu, reddedilen %lu; "
               "sira tasmasi %lu\n", g_heard.frames, g_heard.to_us, g_tx.sent,
               g_tx.succeeded, g_tx.failed, g_tx.silent, g_tx.rejected,
               g_ln.overflow);
    }
    /* Even when a start failed halfway: the card may still be writing. */
    if (g_device != INVALID_HANDLE_VALUE) {
        DeviceIoControl(g_device, IOCTL_AXPROBE_STOP, NULL, 0, &stopped,
                        sizeof(stopped), &got, NULL);
    }
    g_ln.listening = g_ln.station = FALSE;
    g_ln.head = g_ln.tail = 0;
    g_filter_override = 0;
    g_listen_wide = FALSE;
    g_mac_ht = FALSE;
}

static BOOL LinkRadioScan(void *context, int channel, const UCHAR *probe,
                          ULONG length)
{
    UNREFERENCED_PARAMETER(context);
    if (!g_ln.listening) {
        LinkStopCard();
        g_mode = &g_modes[0];
        g_tx_sta = MONITOR_STA_ID;  /* a station's queue was left otherwise */
        if (!BringUp(g_ln.fw, g_ln.boot, g_ln.hw_rev, g_ln.raw_rev,
                     channel)) {
            PrintState("tarama baslatilirken", g_ln.boot);
            return FALSE;
        }
        g_ln.listening = TRUE;
        g_frame_sink = LinkSink;
    } else if (g_channel != channel) {
        g_channel = channel;
        if (!SendChannel(g_ln.boot, g_ln.fw, CTXT_MODIFY, LinkChains())) {
            return FALSE;
        }
    }
    return SendFrame(g_ln.boot, probe, length, g_tx.rate, TRUE);
}

static BOOL LinkRadioJoin(void *context, const BSS_INFO *bss, const UCHAR *own)
{
    UNREFERENCED_PARAMETER(context);
    LinkStopCard();
    memset(&g_st, 0, sizeof(g_st));
    g_st_fw = g_ln.fw;
    g_st.target = *bss;
    memcpy(g_own_address, own, 6);
    g_st.mgmt_rate = LowestBasicRate(bss);
    if (!BringUpStation(g_ln.fw, g_ln.boot, g_ln.hw_rev, g_ln.raw_rev)) {
        PrintState("istasyon baslatilirken", g_ln.boot);
        return FALSE;
    }
    g_ln.station = TRUE;
    g_ln.home_channel = g_channel;
    g_ln.rx_told = g_ln.tx_told = 0;
    g_frame_sink = LinkSink;
    printf("Istasyon: kanal %d, tarama sinyali %d dBm\n", g_channel,
           g_ln.link.have_shared && g_channel == LINK_AWDL_CHANNEL
               ? g_ln.link.shared_dbm
               : g_ln.link.best_dbm);
    return TRUE;
}

/* The station entry's HT settings (MIMO, A-MPDU size and spacing). */
static BOOL LinkStationHt(const D11_ASSOC *assoc)
{
    ADD_STATION station;
    ULONG size = assoc->ampdu & 3, density = (assoc->ampdu >> 2) & 7;

    memset(&station, 0, sizeof(station));
    station.add_modify = 1;
    station.sta_id = STATION_STA_ID;
    station.station_flags_mask = (3u << 26) | (3u << 28) | (0xfu << 19) |
                                 (7u << 23);
    station.station_flags = size << 19;
    if (density >= 4) {
        station.station_flags |= density << 23;
    }
    if (LinkChains() == 2 && assoc->mcs[1] != 0) {
        station.station_flags |= 1u << 28;              /* two streams */
    }
    return SendChecked(g_ln.boot, "ADD_STA (HT)", 0x18, &station,
                       sizeof(station), 1);
}

/* Rate control for an HT station (TLC_MNG_CONFIG versions 3 and 4). */
static BOOL LinkRatesHt(const D11_ASSOC *assoc)
{
    static const UCHAR units[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96,
                                     108 };
    int version = FwCommandVersion(g_ln.fw, GROUP_DATA_PATH, 0x0f);
    UCHAR cmd[28] = { 0 };
    USHORT legacy = 0;
    BOOL two = LinkChains() == 2 && assoc->mcs[1] != 0;
    int i, k;

    for (i = 0; i < g_st.target.rate_count; i++) {
        for (k = 0; k < 12; k++) {
            if ((g_st.target.rates[i] & 0x7f) == units[k]) {
                legacy |= (USHORT)(1u << k);
            }
        }
    }
    if (version != 3 && version != 4) {
        return FALSE;
    }
    cmd[0] = STATION_STA_ID;
    cmd[4] = 0;                                         /* 20 MHz */
    cmd[5] = 1;                                         /* HT */
    cmd[6] = two ? 3 : 1;                               /* chains */
    *(USHORT *)(cmd + 10) = legacy;
    *(USHORT *)(cmd + 12) = assoc->mcs[0];
    if (two) {
        *(USHORT *)(cmd + (version == 4 ? 18 : 16)) = assoc->mcs[1];
    }
    if (version == 4) {
        cmd[7] = assoc->sgi20 ? 1 : 0;
        *(USHORT *)(cmd + 8) = (two && assoc->stbc) ? 1 : 0;
        *(USHORT *)(cmd + 24) = 3839;
    } else {
        cmd[22] = assoc->sgi20 ? 1 : 0;
        *(USHORT *)(cmd + 8) = (two && assoc->stbc) ? 1 : 0;
        *(USHORT *)(cmd + 20) = 3839;
    }
    return SendCommand(g_ln.boot, "TLC_MNG_CONFIG (HT)", GROUP_DATA_PATH, 0x0f,
                       cmd, sizeof(cmd));
}

static BOOL LinkRadioAssociated(void *context, const BSS_INFO *bss,
                                const D11_ASSOC *assoc)
{
    UNREFERENCED_PARAMETER(context);
    g_st.target = *bss;
    g_st.aid = assoc->aid;
    g_mac_ht = assoc->ht;
    g_mac_protection = assoc->protection;
    if (!SendStationMac(g_ln.boot, CTXT_MODIFY, TRUE)) {
        return FALSE;
    }
    if (assoc->ht) {
        /* Refused: the link starts over without HT. */
        if (!LinkStationHt(assoc) || !LinkRatesHt(assoc)) {
            return FALSE;
        }
        g_st.use_tlc = TRUE;
    } else {
        g_st.use_tlc = SendRateConfig(g_ln.boot, g_ln.fw);
    }
    printf("Baglanti ayari: HT %s, hiz ayari %s\n", assoc->ht ? "var" : "yok",
           g_st.use_tlc ? "firmware'de" : "sabit");
    return TRUE;
}

/* SEC_KEY_CMD version 1: add a CCMP key of the station's entry. */
static BOOL LinkRadioSetKey(void *context, BOOL pairwise, int key_id,
                            const UCHAR *key)
{
    ULONG command[20] = { 0 };

    UNREFERENCED_PARAMETER(context);
    if (FwCommandVersion(g_ln.fw, GROUP_DATA_PATH, 0x18) != 1) {
        printf("Bu firmware anahtar komutunu desteklemiyor.\n");
        return FALSE;
    }
    command[0] = CTXT_ADD;
    command[1] = 1u << STATION_STA_ID;
    command[2] = (ULONG)key_id;
    command[3] = 0x02 | (pairwise ? 0 : 0x40);          /* CCMP, group */
    memcpy(&command[4], key, 16);
    return SendCommand(g_ln.boot, pairwise ? "SEC_KEY (bize ozel)"
                                           : "SEC_KEY (grup)",
                       GROUP_DATA_PATH, 0x18, command, sizeof(command));
}

static BOOL LinkRadioSend(void *context, const UCHAR *frame, ULONG length,
                          int kind, BOOL protect)
{
    ULONG rate;
    BOOL wait = kind == LINK_SEND_MANAGEMENT || kind == LINK_SEND_HANDSHAKE;

    UNREFERENCED_PARAMETER(context);
    if (!LinkCardUp()) {
        return FALSE;
    }
    if (g_ln.listening) {
        rate = g_tx.rate;                   /* the scan's probes */
    } else if (kind == LINK_SEND_DATA && g_st.use_tlc) {
        rate = 0;                           /* rate control chooses */
    } else {
        rate = g_st.mgmt_rate;
    }
    g_ln.last_traffic = GetTickCount64();
    {
        ULONG silent = g_tx.silent;
        BOOL ok = SendFrameKeyed(g_ln.boot, frame, length, rate, wait,
                                 protect);

        if (wait && g_ln.station && (frame[0] & 0x0c) == 0 &&
            g_ln.tx_told < 16) {
            g_ln.tx_told++;
            printf("  gonderildi: yonetim alt turu %u, hiz 0x%04lx, %s "
                   "0x%02lx\n", frame[0] >> 4, rate,
                   !ok ? "SIRAYA ALINAMADI" :
                   g_tx.silent != silent ? "rapor yok" : "durum",
                   g_tx.last_status);
        }
        return ok;
    }
}

static BOOL LinkSetFilter(ULONG filter)
{
    g_filter_override = filter;
    return SendStationMac(g_ln.boot, CTXT_MODIFY, TRUE);
}

static BOOL LinkRadioAway(void *context, int channel)
{
    UNREFERENCED_PARAMETER(context);
    if (!LinkSetFilter(MONITOR_FILTER)) {
        g_filter_override = 0;
        return FALSE;
    }
    g_ln.home_channel = g_channel;
    g_channel = channel;
    if (!SendChannel(g_ln.boot, g_ln.fw, CTXT_MODIFY, LinkChains())) {
        g_channel = g_ln.home_channel;
        LinkSetFilter(0);
        return FALSE;
    }
    return TRUE;
}

static BOOL LinkRadioHome(void *context)
{
    BOOL ok;

    UNREFERENCED_PARAMETER(context);
    g_channel = g_ln.home_channel;
    ok = SendChannel(g_ln.boot, g_ln.fw, CTXT_MODIFY, LinkChains());
    return LinkSetFilter(0) && ok;
}

static BOOL LinkRadioShare(void *context, BOOL on)
{
    UNREFERENCED_PARAMETER(context);
    return LinkSetFilter(on ? MONITOR_FILTER : 0);
}

static void LinkRadioLeave(void *context)
{
    UNREFERENCED_PARAMETER(context);
    LinkStopCard();
}

static const LINK_RADIO g_link_radio = {
    NULL, LinkRadioScan, LinkRadioJoin, LinkRadioAssociated, LinkRadioSetKey,
    LinkRadioSend, LinkRadioAway, LinkRadioHome, LinkRadioShare, LinkRadioLeave
};
