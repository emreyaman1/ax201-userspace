/*
 * Step 5b: does the card acknowledge frames addressed to it? Included by
 * fwboot.c.
 *
 * A sender that gets no acknowledgement repeats the frame and sets its "retry"
 * bit. So the card is brought up once for each kind of interface, it sends
 * probe requests, and the repeats among the answers are counted. Few repeats
 * mean the answers were acknowledged.
 *
 * The idea of using an ad-hoc cell with AWDL's address so that an Intel card
 * acknowledges comes from Owly (https://github.com/t4t5/owly).
 */
#pragma once

#define PROBES_PER_CHANNEL   10

static const INTERFACE_MODE g_modes[] = {
    /* what steps 4 and 5 used */
    { "dinleyici", MAC_TYPE_LISTENER, MONITOR_FILTER, FALSE },
    /* a station that has not joined a network */
    { "istasyon", 5, 0x4 | 0x40, TRUE },
    /* an ad-hoc cell; last, because the firmware may reject it */
    { "ad-hoc", 4, 0x4 | 0x40 | 0x1000, TRUE },
};
#define MODE_COUNT (sizeof(g_modes) / sizeof(g_modes[0]))

typedef struct {
    BOOL completed;
    ULONG answers, repeated, messages;
} MODE_RESULT;



static BOOL ProbeRound(const BOOT *boot, const FW_IMAGE *fw)
{
    static const int channels[2] = { 11, 1 };
    ULONG chains = (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2 : 1;
    int c, i;

    for (c = 0; c < 2; c++) {
        ULONG answers = g_heard.to_us;

        if (channels[c] != g_channel) {
            g_channel = channels[c];
            if (!SendChannel(boot, fw, CTXT_MODIFY, chains)) {
                return FALSE;
            }
        }
        if (!PumpFor(boot, 500)) {
            return FALSE;
        }
        g_tx.succeeded = g_tx.failed = g_tx.silent = 0;
        for (i = 0; i < PROBES_PER_CHANNEL; i++) {
            if (!SendProbe(boot) || !PumpFor(boot, 300)) {
                return FALSE;
            }
        }
        if (!PumpFor(boot, 800)) {
            return FALSE;
        }
        printf("  kanal %d: %lu gonderildi, %lu hata, %lu cevapsiz; bize "
               "gelen %lu\n", g_channel, g_tx.succeeded, g_tx.failed,
               g_tx.silent, g_heard.to_us - answers);
    }
    return TRUE;
}

/* Starts the card from scratch up to a transmit queue, tuned to a channel. */
static BOOL BringUp(const FW_IMAGE *fw, BOOT *boot, ULONG hw_rev,
                    ULONG raw_rev, int channel)
{
    g_current_block = 0;
    g_used = 0;
    g_command_next = 0;
    g_channel = channel;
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
           ConfigureDevice(boot, fw) && StartListening(boot, fw) &&
           EnableTransmitQueue(boot, fw);
}

/* Boots the card from scratch, measures one kind of interface and stops it. */
static BOOL RunMode(const FW_IMAGE *fw, BOOT *boot, ULONG hw_rev,
                    ULONG raw_rev, MODE_RESULT *result)
{
    ULONG stopped = 0;
    DWORD got = 0;
    BOOL ok;

    ok = BringUp(fw, boot, hw_rev, raw_rev, 11) && ProbeRound(boot, fw);
    if (!ok) {
        PrintState("hata aninda", boot);
    }
    result->completed = ok;
    result->answers = g_heard.to_us;
    result->repeated = g_heard.to_us_retried;
    result->messages = g_heard.messages;
    if (!DeviceIoControl(g_device, IOCTL_AXPROBE_STOP, NULL, 0, &stopped,
                         sizeof(stopped), &got, NULL)) {
        printf("Durdurma istegi basarisiz, hata %lu\n", GetLastError());
        return FALSE;
    }
    printf("DMA durdu: %s\n", stopped ? "evet" : "onay gelmedi, sifirlandi");
    return TRUE;
}

/* TRUE if at least the first mode produced something to count. */
static BOOL AckStudy(const FW_IMAGE *fw, BOOT *boot, ULONG hw_rev,
                     ULONG raw_rev)
{
    MODE_RESULT results[MODE_COUNT] = { 0 };
    size_t m;

    for (m = 0; m < MODE_COUNT; m++) {
        g_mode = &g_modes[m];
        printf("=== ayar %zu/%zu: %s ===\n", m + 1, (size_t)MODE_COUNT,
               g_mode->name);
        if (!RunMode(fw, boot, hw_rev, raw_rev, &results[m])) {
            break;
        }
    }
    printf("=== OZET ===\n");
    for (m = 0; m < MODE_COUNT; m++) {
        const MODE_RESULT *r = &results[m];

        printf("  %-10s %s: bize gelen %lu, tekrar isaretli %lu (yuzde %lu), "
               "farkli mesaj %lu\n", g_modes[m].name,
               r->completed ? "tamamlandi" : "TAMAMLANMADI", r->answers,
               r->repeated,
               r->answers ? r->repeated * 100 / r->answers : 0, r->messages);
    }
    return results[0].completed && results[0].answers > 0;
}
