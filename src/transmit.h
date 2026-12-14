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

/* The firmware's station entry the queue belongs to: the listener's by default,
 * the access point's when this card is a Wi-Fi client (station.h). */
static ULONG g_tx_sta = MONITOR_STA_ID;

/* Asks the firmware for a transmit queue for that station. */
static BOOL EnableTransmitQueue(const BOOT *boot, const FW_IMAGE *fw)
{
    ULONG words[9] = { 0 };
    int version = FwCommandVersion(fw, GROUP_DATA_PATH, 0x17);
    ULONG64 ring = boot->tx_ring.physical;
    ULONG64 bytes = boot->tx_bytes.physical;

    printf("Kuyruk komutu surumu: %d\n", version);
    if (version == 3) {
        words[0] = 0;                          /* add */
        words[1] = 1u << g_tx_sta;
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
        words[0] = g_tx_sta | (15u << 8) | (1u << 16);   /* enable */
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

/* The rate of an OFDM frame at 6 Mbit/s in the newer rate notation. */
#define RATE_OFDM_6M    ((1u << 14) | (1u << 8) | 0u)

/* Puts one 802.11 frame (without its checksum) on the queue. With `wait` it
 * also waits for the firmware's verdict. With `protect` the card encrypts it
 * with the key installed for the queue's station (its Protected bit is set in
 * the frame). FALSE if it could not be queued. */
static BOOL SendFrameKeyed(const BOOT *boot, const UCHAR *frame, ULONG length,
                           ULONG rate, BOOL wait, BOOL protect)
{
    ULONG header = FrameHeaderLength(frame, length);
    ULONG pad, body_length, index, slot_index;
    UCHAR *slot, *body;
    ULONG64 physical, end;
    TFD *tfd;

    if (header == 0 || length - header > TX_MAX_BODY) {
        return FALSE;
    }
    /* Do not run ahead of the firmware: slots are reused after a while. */
    end = Microseconds() + 200000;
    while (g_tx.sent - g_tx.completed >= TX_DATA_SLOTS - 16) {
        if (!Pump(boot)) {
            return FALSE;
        }
        if (Microseconds() > end) {
            /* A report that never came would block sending for good: take the
             * older frames as done, as 200 ms is far longer than they need. */
            g_tx.completed = g_tx.sent - (TX_DATA_SLOTS - 32);
            return FALSE;
        }
        Sleep(1);
    }
    pad = (4 - (header & 3)) & 3;       /* the first buffer is whole words */
    body_length = length - header;
    index = g_tx.next % TX_RING_COUNT;
    slot_index = index % TX_DATA_SLOTS;
    slot = (UCHAR *)boot->tx_data.view + slot_index * TX_SLOT_BYTES;
    physical = boot->tx_data.physical + (ULONG64)slot_index * TX_SLOT_BYTES;
    body = slot + TX_BODY_AT;
    tfd = (TFD *)boot->tx_ring.view + index;

    memset(slot, 0, TX_BODY_AT);
    slot[0] = 0x1c;                     /* TX command, short header */
    slot[2] = (UCHAR)index;
    slot[3] = (UCHAR)g_tx.queue;
    *(USHORT *)(slot + 4) = (USHORT)length;
    *(USHORT *)(slot + 6) = (USHORT)(((header / 2) & 0x1f) << 8 |
                                     (pad ? (1u << 13) : 0));
    /* Use this rate (bit 0) unless it is 0: then the firmware chooses (rate
     * control, station.h). Bit 1: do not encrypt. */
    *(ULONG *)(slot + 8) = (rate != 0 ? 1 : 0) | (protect ? 0 : 2);
    *(ULONG *)(slot + 20) = rate;
    memcpy(slot + 24, frame, header);
    memcpy(body, frame + header, body_length);

    memset(tfd, 0, sizeof(*tfd));
    tfd->tb[0].length = FIRST_TB_BYTES;
    tfd->tb[0].address = physical;
    tfd->tb[1].length = (USHORT)(4 + 20 + header + pad - FIRST_TB_BYTES);
    tfd->tb[1].address = physical + FIRST_TB_BYTES;
    tfd->buffer_count = 2;
    if (body_length > 0) {
        tfd->tb[2].length = (USHORT)body_length;
        tfd->tb[2].address = physical + TX_BODY_AT;
        tfd->buffer_count = 3;
    }

    /* Frame length in 4-byte words; the descriptor fits one 64-byte fetch. */
    ((USHORT *)boot->tx_bytes.view)[index] = (USHORT)((length + 3) / 4);

    g_tx.index = index;
    g_tx.answered = FALSE;
    g_tx.next = (g_tx.next + 1) % TX_RING_COUNT;
    g_tx.sent++;
    MemoryBarrier();
    Wr(HBUS_TARG_WRPTR, (g_tx.queue << 16) | g_tx.next);
    if (!wait) {
        return TRUE;
    }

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

/* The same, never encrypted. */
static BOOL SendFrame(const BOOT *boot, const UCHAR *frame, ULONG length,
                      ULONG rate, BOOL wait)
{
    return SendFrameKeyed(boot, frame, length, rate, wait, FALSE);
}

/* A probe request, the "is any network here?" frame. */
static BOOL SendProbe(const BOOT *boot)
{
    const UCHAR rates[6] = { 1, 4, 0x82, 0x84, 0x8b, 0x96 };
    UCHAR frame[24 + 11] = { 0 };
    ULONG body = 24;

    frame[0] = 0x40;                    /* probe request */
    memset(frame + 4, 0xff, 6);         /* to everyone */
    memcpy(frame + 10, g_own_address, 6);
    memset(frame + 16, 0xff, 6);
    *(USHORT *)(frame + 22) = (USHORT)((g_tx.next % 4096) << 4);
    frame[body++] = 0;                  /* network name: any */
    frame[body++] = 0;
    memcpy(frame + body, rates, sizeof(rates));
    body += sizeof(rates);
    frame[body++] = 3;                  /* channel */
    frame[body++] = 1;
    frame[body++] = (UCHAR)g_channel;
    return SendFrame(boot, frame, sizeof(frame), g_tx.rate, TRUE);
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
