/*
 * Serves the card to another program over a named pipe, in the protocol of
 * radio_link.h (MIT, from https://github.com/raph559/winawdl). A client such as
 * winawdl's AWDL daemon then needs no knowledge of the card: it receives
 * frames and hands frames over to be sent.
 *
 * Included by fwboot.c after ackstudy.h.
 */
#pragma once

#include <sddl.h>
#include <mmsystem.h>
#include "radio_link.h"
#include "dot11.h"

static HANDLE g_pipe = INVALID_HANDLE_VALUE;
static BOOL g_client;
static BOOL g_announced;      /* the "ready" banner has been shown */
static ULONG64 g_connected_at;
static BOOL g_had_client;   /* a client came and has not been cleaned up */
static UCHAR g_bssid_filter[6];
static volatile LONG g_stop;
/* Together with a Wi-Fi connection (together.h): the card is also a station,
 * whose address is the client's; frames may be sent only while away on AWDL's
 * channel. */
static BOOL g_together, g_away, g_address_known;
static BOOL g_exit_on_leave;  /* service mode: end when the client has gone */
/* The long-running link (linkmode.h): the client is told AWDL's channel and may
 * change its address at any time. */
static BOOL g_link_mode;
/* In link mode, told the channel the client asks for: 0 when nobody will be on
 * AWDL's channel for a while. */
static void (*g_on_channel)(int channel);
/* Link mode: the station keeps the address it has (the card's own, for networks
 * that know their devices) and does not take the AWDL program's. */
static BOOL g_keep_address;
static ULONG g_forwarded, g_filtered, g_sent_by_client, g_refused;

static BOOL WINAPI OnBreak(DWORD type)
{
    UNREFERENCED_PARAMETER(type);
    g_stop = 1;
    return TRUE;
}

/* The pipe is open to administrators and the system only. */
static HANDLE CreateRadioPipe(void)
{
    SECURITY_ATTRIBUTES security = { sizeof(security), NULL, FALSE };
    HANDLE pipe;

    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA(
            "D:(A;;GA;;;BA)(A;;GA;;;SY)", SDDL_REVISION_1,
            &security.lpSecurityDescriptor, NULL)) {
        return INVALID_HANDLE_VALUE;
    }
    pipe = CreateNamedPipeA(RADIO_LINK_PIPE_NAME, PIPE_ACCESS_DUPLEX,
                            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT,
                            1, 1 << 20, 1 << 20, 0, &security);
    LocalFree(security.lpSecurityDescriptor);
    return pipe;
}

static void SendToClient(USHORT type, const UCHAR *payload, ULONG length)
{
    static UCHAR message[sizeof(struct radio_link_header) + 4096 + 16];
    struct radio_link_header header = { type, 0, length };
    DWORD put = 0;
    DWORD total = (DWORD)sizeof(header) + length;

    if (!g_client || length > 4096 + 16) {
        return;
    }
    memcpy(message, &header, sizeof(header));
    memcpy(message + sizeof(header), payload, length);
    if (!WriteFile(g_pipe, message, total, &put, NULL) || put != total) {
        g_client = FALSE;
    }
}

/* A received frame on its way to the client, in the form the client expects:
 * a minimal radiotap header (flags, signal) and the frame without padding. */
static void ForwardFrame(const UCHAR *frame, ULONG length, int dbm,
                         BOOL padded)
{
    static UCHAR out[10 + 4096];
    ULONG header = FrameHeaderLength(frame, length);
    ULONG n = length;
    static const UCHAR zero[6] = { 0 };

    if (!g_client || length > 4096) {
        return;
    }
    if (memcmp(g_bssid_filter, zero, 6) != 0 &&
        (length < 22 || memcmp(frame + 16, g_bssid_filter, 6) != 0)) {
        g_filtered++;
        return;
    }
    out[0] = out[1] = 0;
    out[2] = 10;
    out[3] = 0;
    out[4] = 0x22;                      /* present: flags, signal strength */
    out[5] = out[6] = out[7] = 0;
    out[9] = (UCHAR)(signed char)dbm;
    if (padded && header > 0 && length >= header + 2) {
        memcpy(out + 10, frame, header);
        memcpy(out + 10 + header, frame + header + 2, length - header - 2);
        n = length - 2;
    } else {
        memcpy(out + 10, frame, length);
    }
    /* A listening card hands over every frame with its 4-byte checksum at the
     * end (measured on AWDL frames: all 187 of them), a station may not. The
     * flag tells the client to remove it, so it is checked, not assumed. */
    out[8] = D11HasFcs(out + 10, n) ? 0x10 : 0;
    SendToClient(RADIO_LINK_RX, out, 10 + n);
    g_forwarded++;
}

static void HandleClientMessage(const BOOT *boot, USHORT type,
                                const UCHAR *payload, ULONG length)
{
    switch (type) {
    case RADIO_LINK_TX: {
        ULONG radiotap = length >= 4 ? payload[2] | (payload[3] << 8) : length;

        if (g_together && !g_away) {
            g_refused++;        /* wrong channel: the frame would be of no use */
            break;
        }
        if (radiotap >= length ||
            !SendFrame(boot, payload + radiotap, length - radiotap,
                       RATE_OFDM_6M, FALSE)) {
            g_refused++;
        } else {
            g_sent_by_client++;
        }
        break;
    }
    case RADIO_LINK_SET_ADDRESS:
        if (length == 6 && g_link_mode) {
            if (!g_keep_address) {
                memcpy(g_own_address, payload, 6);  /* the link follows */
            }
            g_address_known = TRUE;
        } else if (length == 6 && g_together) {
            /* The station is (or will be) on this address already. */
            if (g_address_known && memcmp(g_own_address, payload, 6) != 0) {
                printf("UYARI: AWDL programi adresini degistirdi; onay calismaz.\n");
            } else {
                memcpy(g_own_address, payload, 6);
            }
            g_address_known = TRUE;
        } else if (length == 6) {
            memcpy(g_own_address, payload, 6);
            /* The card acknowledges frames sent to its own address. */
            if (!SendMacContext(boot, CTXT_MODIFY)) {
                printf("Adres degistirilemedi.\n");
            }
        }
        break;
    case RADIO_LINK_SET_BSSID_FILTER:
        if (length == 6) {
            memcpy(g_bssid_filter, payload, 6);
        }
        break;
    case RADIO_LINK_SET_CHANNEL: {
        static BOOL told;

        if (g_link_mode) {
            if (g_on_channel && length >= 1) {
                g_on_channel(payload[0]);
            }
        } else if (!told) {             /* asked many times a second */
            told = TRUE;
            printf("Istemci kanal degistirmek istedi; bu surum desteklemiyor.\n");
        }
        break;
    }
    default:
        break;
    }
}

/* Handles every complete message the client has written so far. */
static void ServiceClient(const BOOT *boot)
{
    static UCHAR message[sizeof(struct radio_link_header) + RADIO_LINK_MAX_PAYLOAD];
    DWORD available = 0, got = 0;

    while (g_client) {
        struct radio_link_header header;

        if (!PeekNamedPipe(g_pipe, &header, sizeof(header), &got, &available,
                           NULL)) {
            g_client = FALSE;
            return;
        }
        if (got < sizeof(header)) {
            return;
        }
        if (header.length > RADIO_LINK_MAX_PAYLOAD) {
            g_client = FALSE;
            return;
        }
        if (available < sizeof(header) + header.length) {
            return;
        }
        if (!ReadFile(g_pipe, message, (DWORD)sizeof(header) + header.length,
                      &got, NULL)) {
            g_client = FALSE;
            return;
        }
        HandleClientMessage(boot, header.type,
                            message + sizeof(header), header.length);
    }
}

/* Accepts a client if one is waiting and greets it. */
static void TryAccept(void)
{
    struct radio_link_hello hello = { RADIO_LINK_VERSION, 0, 20, { 0, 0 } };
    DWORD mode = PIPE_WAIT;

    if (g_pipe == INVALID_HANDLE_VALUE) {
        g_pipe = CreateRadioPipe();
        if (g_pipe == INVALID_HANDLE_VALUE) {
            return;
        }
    }
    if (!ConnectNamedPipe(g_pipe, NULL) &&
        GetLastError() != ERROR_PIPE_CONNECTED) {
        return;
    }
    SetNamedPipeHandleState(g_pipe, &mode, NULL, NULL);
    hello.channel = (UCHAR)(g_link_mode ? 6 : g_channel);
    g_client = TRUE;
    g_had_client = TRUE;
    g_connected_at = Microseconds();
    memset(g_bssid_filter, 0, sizeof(g_bssid_filter));
    printf("Istemci baglandi.\n");
    SendToClient(RADIO_LINK_HELLO, (const UCHAR *)&hello, sizeof(hello));
}

static void DropClient(void)
{
    printf("Istemci ayrildi.\n");
    g_client = FALSE;
    g_had_client = FALSE;
    CloseHandle(g_pipe);
    g_pipe = INVALID_HANDLE_VALUE;
}

/* Brings the card up as a listener on the channel and serves the pipe for the
 * given number of seconds (until Ctrl-C if 0). */
static BOOL ServeRadio(const FW_IMAGE *fw, BOOT *boot, ULONG hw_rev,
                       ULONG raw_rev, int channel, int seconds)
{
    ULONG64 start, last_report = 0, end = 0;
    BOOL ok = TRUE;

    g_mode = &g_modes[0];
    if (!BringUp(fw, boot, hw_rev, raw_rev, channel)) {
        PrintState("hata aninda", boot);
        return FALSE;
    }
    g_frame_sink = ForwardFrame;
    SetConsoleCtrlHandler(OnBreak, TRUE);
    timeBeginPeriod(1);
    start = Microseconds();
    if (seconds > 0) {
        end = start + (ULONG64)seconds * 1000000;
    }
    printf("Hat hazir: kanal %d, %s. Durdurmak icin Ctrl+C.\n", channel,
           RADIO_LINK_PIPE_NAME);
    printf("RADIO_READY\n");

    while (!g_stop && (end == 0 || Microseconds() < end)) {
        ULONG64 now = Microseconds();

        if (g_client) {
            ServiceClient(boot);
        }
        if (!g_client && g_had_client) {
            DropClient();               /* start over with a fresh pipe */
            if (g_exit_on_leave) {
                printf("Istemci gitti, hat kapaniyor.\n");
                break;
            }
        }
        if (!g_client) {
            TryAccept();
        }
        if (!Pump(boot)) {
            ok = FALSE;
            break;
        }
        /* Time for the iPhone to be told: the AWDL program has been running
         * for a while, so the receiver is likely up. */
        if (g_client && !g_announced && now - g_connected_at >= 15000000) {
            g_announced = TRUE;
            printf("\n*****************************************************\n"
                   "***  HAZIR: simdi iPhone'dan gonderebilirsiniz.  ***\n"
                   "***  Foto sec > Paylas > AirDrop > AX201-Test     ***\n"
                   "*****************************************************\n\n");
        }
        if (now - last_report >= 5000000) {
            last_report = now;
            printf("  %llu sn: %lu paket, istemci %s, iletilen %lu, "
                   "suzulen %lu, istemcinin gonderdigi %lu (reddedilen %lu), "
                   "AWDL %lu\n", (now - start) / 1000000, g_heard.frames,
                   g_client ? "var" : "yok", g_forwarded, g_filtered,
                   g_sent_by_client, g_refused, g_heard.awdl);
        }
        Sleep(1);
    }
    g_frame_sink = NULL;
    timeEndPeriod(1);
    if (g_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_pipe);
        g_pipe = INVALID_HANDLE_VALUE;
    }
    printf("Ozet: %lu paket duyuldu, %lu iletildi, bize adresli %lu (tekrar "
           "isaretli %lu), %lu AWDL; kart %lu paket gonderdi\n",
           g_heard.frames, g_forwarded, g_heard.to_us, g_heard.to_us_retried,
           g_heard.awdl, g_tx.sent);
    return ok;
}
