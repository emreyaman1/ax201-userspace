/*
 * Step 4: set the radio up as a passive listener on one channel and count what
 * it hears. Included by fwboot.c. Command layouts and the order of the
 * commands follow the OpenBSD iwx driver's monitor mode (if_iwx.c,
 * if_iwxreg.h); see THIRD_PARTY_NOTICES.md.
 *
 * Only counts are printed: no network names and no addresses of other devices.
 */
#pragma once

/* How the interface is announced to the firmware. A station-like one gets
 * AWDL's cell address, acknowledgement rates and transmit parameters. */
typedef struct {
    const char *name;
    ULONG mac_type, filter;
    BOOL station_like;
} INTERFACE_MODE;

static const INTERFACE_MODE *g_mode;

/* The 2.4 GHz channel the radio is tuned to. */
static int g_channel = 1;

/* A locally administered address: the card's own is never read. */
static UCHAR g_own_address[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };

/* The transmit queue and the firmware's reports about it. */
#define TX_QUEUE_SIZE_CODE   5     /* log2(256) - 3 */
#define TX_SLOT_BYTES        2048
#define TX_DATA_SLOTS        64    /* frames being sent at once, at most */
#define TX_BODY_AT           128   /* where a slot keeps the frame body */
#define TX_MAX_BODY          (TX_SLOT_BYTES - TX_BODY_AT)

static struct {
    ULONG queue, next, index, rate;
    BOOL answered;
    ULONG status, last_status;
    ULONG succeeded, failed, silent;
    ULONG sent, completed;
    ULONG rejected;             /* any frame the firmware could not send */
} g_tx;

/* Where received frames go besides being counted; NULL for nowhere. */
static void (*g_frame_sink)(const UCHAR *frame, ULONG length, int dbm,
                            BOOL padded);
/* The firmware's status word of the frame being given to the sink: checksum,
 * overrun and decryption (IWX_RX_MPDU_RES_STATUS_*). */
static ULONG g_frame_status;
/* Bytes of check sum (MIC and FCS) the card left at the end of that frame
 * (mac_flags1, IWX_RX_MPDU_MFLG1_MIC_CRC_LEN). */
static ULONG g_frame_trailer;

/* Length of the 802.11 header of a data or management frame, or 0. */
static ULONG FrameHeaderLength(const UCHAR *f, ULONG n)
{
    ULONG type, header = 24;

    if (n < 24) {
        return 0;
    }
    type = (f[0] >> 2) & 3;
    if (type == 1 || type == 3) {
        return 0;
    }
    if ((f[1] & 3) == 3) {
        header += 6;                       /* a fourth address */
    }
    if (type == 2 && (f[0] & 0x80)) {
        header += 2;                       /* quality of service */
    }
    if ((f[1] & 0x80) && (type == 0 || (f[0] & 0x80))) {
        header += 4;                       /* high throughput control */
    }
    return header <= n ? header : 0;
}

#define GROUP_LONG          0x01       /* where the old commands live now */
#define GROUP_SYSTEM        0x02
#define GROUP_PHY_OPS       0x04
#define GROUP_DATA_PATH     0x05

#define CAPA_LAR_SUPPORT            1
#define CAPA_DQA_SUPPORT            12
#define CAPA_LAR_MULTI_MCC          29
#define CAPA_ULTRA_HB_CHANNELS      48
#define CAPA_CT_KILL_BY_FW          74
#define API_WIFI_MCC_UPDATE         9
#define API_REDUCED_SCAN_CONFIG     56

#define CTXT_ADD            1
#define CTXT_MODIFY         2
#define MONITOR_STA_ID      2
#define MAC_TYPE_LISTENER   2
/* promiscuous, control and management, group, CRC32, beacon, probe request */
#define MONITOR_FILTER      (0x1 | 0x2 | 0x4 | 0x40 | 0x800 | 0x1000)

#pragma pack(push, 1)
typedef struct {
    ULONG id_and_color, action, mac_type, tsf_id;
    UCHAR node_address[6];
    USHORT reserved1;
    UCHAR bssid[6];
    USHORT reserved2;
    ULONG cck_rates, ofdm_rates, protection_flags, short_preamble, short_slot;
    ULONG filter_flags, qos_flags;
    struct {
        USHORT cw_min, cw_max;
        UCHAR aifsn, fifos;
        USHORT txop;
    } ac[5];
    ULONG data[12];       /* depends on the type; for a station see below */
} MAC_CONTEXT;

typedef struct {
    UCHAR add_modify, awake_acs;
    USHORT tid_disable_tx;
    ULONG mac_id_and_color;
    UCHAR address[6];
    USHORT reserved1;
    UCHAR sta_id, modify_mask;
    USHORT reserved2;
    ULONG station_flags, station_flags_mask;
    UCHAR add_ba_tid, remove_ba_tid;
    USHORT add_ba_ssn, sleep_tx_count;
    UCHAR sleep_state_flags, station_type;
    USHORT assoc_id, beamform_flags;
    ULONG queue_mask;
    USHORT rx_ba_window;
    UCHAR sp_length, uapsd_acs;
} ADD_STATION;
#pragma pack(pop)
C_ASSERT(sizeof(MAC_CONTEXT) == 148);
C_ASSERT(sizeof(ADD_STATION) == 48);

/* ---- what we hear ----------------------------------------------------- */
#define MAX_SENDERS 1024

static struct {
    ULONG frames, damaged, management, control, data;
    ULONG beacons, probes, actions, awdl;
    ULONG replies;                  /* probe responses addressed to us */
    ULONG to_us, to_us_retried;     /* any non-control frame to us */
    ULONG messages;                 /* of those, how many were distinct */
    UCHAR message[512][8];          /* sender and sequence number */
    ULONG senders;
    UCHAR sender[MAX_SENDERS][6];   /* only to count them; never printed */
    int strongest_dbm;              /* 0 until something is heard */
    int channel;
} g_heard;

static void NoteSender(const UCHAR *address)
{
    ULONG i;

    for (i = 0; i < g_heard.senders; i++) {
        if (memcmp(g_heard.sender[i], address, 6) == 0) {
            return;
        }
    }
    if (g_heard.senders < MAX_SENDERS) {
        memcpy(g_heard.sender[g_heard.senders++], address, 6);
    }
}

/* Counts a frame addressed to us, its repeats and the distinct messages. */
static void NoteForUs(const UCHAR *frame)
{
    UCHAR key[8];
    ULONG i;

    g_heard.to_us++;
    if (frame[1] & 0x08) {
        g_heard.to_us_retried++;
    }
    memcpy(key, frame + 10, 6);
    memcpy(key + 6, frame + 22, 2);
    for (i = 0; i < g_heard.messages; i++) {
        if (memcmp(g_heard.message[i], key, sizeof(key)) == 0) {
            return;
        }
    }
    if (g_heard.messages < 512) {
        memcpy(g_heard.message[g_heard.messages++], key, sizeof(key));
    }
}

/* One received frame: a 48-byte description from the firmware, then the
 * 802.11 frame itself. */
static void HandleFrame(const UCHAR *p, ULONG size)
{
    /* vendor action frame, Apple's identifier, type AWDL */
    static const UCHAR apple_awdl[5] = { 127, 0x00, 0x17, 0xf2, 0x08 };
    const UCHAR *frame;
    ULONG status, length, type, subtype;

    if (size < 48 + 10) {
        return;
    }
    status = FwLe32(p + 12);
    length = p[0] | (p[1] << 8);
    if ((status & 3) != 3) {          /* bad checksum or buffer overrun */
        g_heard.damaged++;
        return;
    }
    if (length < 10 || length > size - 48) {
        return;
    }
    frame = p + 48;
    type = (frame[0] >> 2) & 3;
    subtype = frame[0] >> 4;
    g_heard.frames++;
    g_heard.channel = p[34];
    if (p[32] != 0 && (g_heard.strongest_dbm == 0 ||
                       -(int)p[32] > g_heard.strongest_dbm)) {
        g_heard.strongest_dbm = -(int)p[32];
    }
    if (type == 0) {
        g_heard.management++;
        if (subtype == 8) {
            g_heard.beacons++;
        } else if (subtype == 4 || subtype == 5) {
            g_heard.probes++;
            if (subtype == 5 && memcmp(frame + 4, g_own_address, 6) == 0) {
                g_heard.replies++;
            }
        } else if (subtype == 13) {
            /* The firmware may insert 2 padding bytes after the header. */
            ULONG body = 24 + ((frame[1] & 0x80) ? 4 : 0) +
                         ((p[3] & 0x20) ? 2 : 0);

            g_heard.actions++;
            if (length >= body + 5 &&
                memcmp(frame + body, apple_awdl, 5) == 0) {
                g_heard.awdl++;
            }
        }
    } else if (type == 1) {
        g_heard.control++;
    } else {
        g_heard.data++;
    }
    if (type != 1 && length >= 24 &&
        memcmp(frame + 4, g_own_address, 6) == 0) {
        NoteForUs(frame);
    }
    if (type != 1 && length >= 16) {
        NoteSender(frame + 10);
    }
    if (g_frame_sink != NULL) {
        g_frame_status = status;
        g_frame_trailer = (ULONG)(p[2] & 0xf0) >> 3;
        g_frame_sink(frame, length, p[32] ? -(int)p[32] : -110,
                     (p[3] & 0x20) != 0);
    }
}
