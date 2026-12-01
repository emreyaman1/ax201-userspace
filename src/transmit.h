/*
 * Step 5: send frames. Included by fwboot.c after listen.h. The transmit queue
 * set-up, the transmit command and the byte count table follow iwx_enable_txq,
 * iwx_tx and iwx_tx_update_byte_tbl of the OpenBSD iwx driver.
 *
 * The test sends probe requests, the standard "is any network here?" frame
 * every Wi-Fi client sends, from a made-up locally administered address. A
 * probe response addressed to that address proves the request was on the air.
 */
#pragma once

#define TX_QUEUE_SIZE_CODE   5     /* log2(256) - 3 */
#define TX_SLOT_BYTES        256
#define TX_BODY_AT           64    /* where a slot keeps the frame body */
#define PROBES_PER_CHANNEL   5

/* Asks the firmware for a transmit queue for the listener's station. */
static BOOL EnableTransmitQueue(const BOOT *boot, const FW_IMAGE *fw)
{
    ULONG words[9] = { 0 };
    int version = FwCommandVersion(fw, GROUP_DATA_PATH, 0x17);
    ULONG64 ring = boot->tx_ring.physical;
    ULONG64 bytes = boot->tx_bytes.physical;

    printf("Kuyruk komutu surumu: %d\n", version);
    if (version == 3) {
        words[0] = 0;                          /* add */
        words[1] = 1u << MONITOR_STA_ID;
        words[2] = 15;                         /* management traffic */
        words[3] = 0;
        words[4] = TX_QUEUE_SIZE_CODE;
        words[5] = (ULONG)bytes;
        words[6] = (ULONG)(bytes >> 32);
        words[7] = (ULONG)ring;
        words[8] = (ULONG)(ring >> 32);
        if (!SendCommand(boot, "SCD_QUEUE_CONFIG", GROUP_DATA_PATH, 0x17,
                         words, 36)) {
            return FALSE;
        }
    } else if (version <= 0) {
        words[0] = MONITOR_STA_ID | (15u << 8) | (1u << 16);   /* enable */
        words[1] = TX_QUEUE_SIZE_CODE;
        words[2] = (ULONG)bytes;
        words[3] = (ULONG)(bytes >> 32);
        words[4] = (ULONG)ring;
        words[5] = (ULONG)(ring >> 32);
        if (!SendCommand(boot, "SCD_QUEUE_CFG", GROUP_LONG, 0x1d, words, 24)) {
            return FALSE;
        }
    } else {
        printf("Desteklenmeyen kuyruk komutu surumu.\n");
        return FALSE;
    }
    if (g_rx.response_length < 6) {
        printf("Kuyruk cevabi kisa.\n");
        return FALSE;
    }
    g_tx.queue = g_rx.response[0] | (g_rx.response[1] << 8);
    g_tx.next = g_rx.response[4] | (g_rx.response[5] << 8);
    printf("Gonderme kuyrugu %lu acildi (baslangic %lu)\n", g_tx.queue,
           g_tx.next);
    if (g_tx.queue == 0 || g_tx.queue > 0x7f) {
        printf("Beklenmeyen kuyruk numarasi.\n");
        return FALSE;
    }
    /* How the transmit rate is written depends on the firmware. */
    version = FwNotificationVersion(fw, GROUP_LONG, 0x1c);
    g_tx.rate = (version > 6 && version != 99)
                    ? (1u << 14)                          /* antenna A, 1M */
                    : (1u << 14) | (1u << 9) | 10u;
    return TRUE;
}

/* Puts one probe request on the queue and waits for the firmware's verdict. */
static BOOL SendProbe(const BOOT *boot)
{
    ULONG index = g_tx.next % TX_RING_COUNT;
    UCHAR *slot = (UCHAR *)boot->tx_data.view + index * TX_SLOT_BYTES;
    ULONG64 physical = boot->tx_data.physical +
                       (ULONG64)index * TX_SLOT_BYTES;
    UCHAR *frame_header = slot + 24;
    UCHAR *body = slot + TX_BODY_AT;
    const UCHAR rates[6] = { 1, 4, 0x82, 0x84, 0x8b, 0x96 };
    USHORT body_length = 0;
    USHORT total;
    TFD *tfd = (TFD *)boot->tx_ring.view + index;
    ULONG64 end;

    memset(slot, 0, TX_SLOT_BYTES);
    body[body_length++] = 0;            /* network name: any */
    body[body_length++] = 0;
    memcpy(body + body_length, rates, sizeof(rates));
    body_length += sizeof(rates);
    body[body_length++] = 3;            /* channel */
    body[body_length++] = 1;
    body[body_length++] = (UCHAR)g_channel;
    total = (USHORT)(24 + body_length);

    slot[0] = 0x1c;                     /* TX command, short header */
    slot[2] = (UCHAR)index;
    slot[3] = (UCHAR)g_tx.queue;
    *(USHORT *)(slot + 4) = total;
    *(USHORT *)(slot + 6) = 12 << 8;    /* header length in 2-byte words */
    *(ULONG *)(slot + 8) = 1 | 2;       /* use this rate, no encryption */
    *(ULONG *)(slot + 20) = g_tx.rate;

    frame_header[0] = 0x40;             /* probe request */
    memset(frame_header + 4, 0xff, 6);  /* to everyone */
    memcpy(frame_header + 10, g_own_address, 6);
    memset(frame_header + 16, 0xff, 6);
    *(USHORT *)(frame_header + 22) = (USHORT)(index << 4);

    memset(tfd, 0, sizeof(*tfd));
    tfd->buffer_count = 3;
    tfd->tb[0].length = FIRST_TB_BYTES;
    tfd->tb[0].address = physical;
    tfd->tb[1].length = 4 + 20 + 24 - FIRST_TB_BYTES;
    tfd->tb[1].address = physical + FIRST_TB_BYTES;
    tfd->tb[2].length = body_length;
    tfd->tb[2].address = physical + TX_BODY_AT;

    /* Frame length in 4-byte words; the descriptor fits one 64-byte fetch. */
    ((USHORT *)boot->tx_bytes.view)[index] = (USHORT)((total + 3) / 4);

    g_tx.index = index;
    g_tx.answered = FALSE;
    g_tx.next = (g_tx.next + 1) % TX_RING_COUNT;
    MemoryBarrier();
    Wr(HBUS_TARG_WRPTR, (g_tx.queue << 16) | g_tx.next);

    end = Microseconds() + 500000;
    while (!g_tx.answered) {
        if (!Pump(boot)) {
            return FALSE;
        }
        if (Microseconds() > end) {
            g_tx.silent++;
            return TRUE;
        }
        Sleep(1);
    }
    g_tx.last_status = g_tx.status;
    if (g_tx.status == 1 || g_tx.status == 2) {
        g_tx.succeeded++;
    } else {
        g_tx.failed++;
    }
    return TRUE;
}

static BOOL PumpFor(const BOOT *boot, ULONG milliseconds)
{
    ULONG64 end = Microseconds() + (ULONG64)milliseconds * 1000;

    while (Microseconds() < end) {
        if (!Pump(boot)) {
            return FALSE;
        }
        Sleep(1);
    }
    return TRUE;
}

/* Probes on the three usual 2.4 GHz channels. TRUE if anyone answered. */
static BOOL TransmitTest(const BOOT *boot, const FW_IMAGE *fw)
{
    static const int channels[3] = { 1, 6, 11 };
    ULONG chains = (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2 : 1;
    ULONG answered = 0, sent_ok = 0;
    int c, i;

    for (c = 0; c < 3; c++) {
        ULONG frames, replies;

        if (channels[c] != g_channel) {
            g_channel = channels[c];
            if (!SendChannel(boot, fw, CTXT_MODIFY, chains)) {
                return FALSE;
            }
        }
        printf("--- kanal %d: %d arama paketi gonderiliyor ---\n", g_channel,
               PROBES_PER_CHANNEL);
        if (!PumpFor(boot, 500)) {
            return FALSE;
        }
        frames = g_heard.frames;
        replies = g_heard.replies;
        g_tx.succeeded = g_tx.failed = g_tx.silent = 0;
        for (i = 0; i < PROBES_PER_CHANNEL; i++) {
            if (!SendProbe(boot) || !PumpFor(boot, 300)) {
                return FALSE;
            }
        }
        if (!PumpFor(boot, 700)) {
            return FALSE;
        }
        printf("  firmware: %lu gonderildi, %lu hata, %lu cevapsiz (son durum "
               "0x%02lx)\n", g_tx.succeeded, g_tx.failed, g_tx.silent,
               g_tx.last_status);
        printf("  duyulan paket: %lu, BIZE gelen cevap: %lu\n",
               g_heard.frames - frames, g_heard.replies - replies);
        sent_ok += g_tx.succeeded;
        answered += g_heard.replies - replies;
    }
    printf("Toplam: %lu paket gonderildi, bize %lu cevap geldi, %lu AWDL "
           "paketi duyuldu\n", sent_ok, answered, g_heard.awdl);
    return answered > 0;
}
