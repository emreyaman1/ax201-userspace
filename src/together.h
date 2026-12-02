/*
 * AirDrop beside the Wi-Fi connection (stage W6b of docs\wifi-client-plan.md).
 * Included by fwboot.c after bridge.h.
 *
 * The card is a station of the access point (station.h, bridge.h) and serves the
 * pipe of radio_link.h to winawdl's AWDL daemon (serve.h). Two things make them
 * share one card:
 *
 *  - One hardware address. The card acknowledges frames sent to the address of
 *    its MAC context, so the station must use the address the AWDL daemon picks
 *    for itself. The daemon announces it (SET_ADDRESS) as soon as it connects;
 *    this program waits for that before it brings the station up.
 *  - One channel at a time. At home the card is on the access point's channel and
 *    the daemon's frames are dropped. When AirDrop is wanted (the file named by
 *    AXDROP_AWAY_FILE exists) the access point is told we are asleep, the card
 *    moves to AWDL's channel and asks for every frame, and the daemon's frames
 *    are sent and received. When it is no longer wanted the card goes home and
 *    tells the access point it is awake.
 */
#pragma once

#define AWDL_CHANNEL        6
#define MAX_AWAY_SECONDS    240     /* never stay away longer than this */

static int g_home_channel;
static ULONG64 g_away_since;

/* Waits for the AWDL daemon to connect and tell us its address. */
static BOOL WaitForAwdlAddress(ULONG seconds)
{
    ULONG64 end = Microseconds() + (ULONG64)seconds * 1000000;

    g_channel = AWDL_CHANNEL;           /* what the daemon is told in HELLO */
    printf("AWDL programinin baglanip adresini bildirmesi bekleniyor...\n");
    while (!g_address_known && Microseconds() < end && !g_stop) {
        if (g_client) {
            ServiceClient(NULL);
        }
        if (!g_client && g_had_client) {
            DropClient();
        }
        if (!g_client) {
            TryAccept();
        }
        Sleep(10);
    }
    printf("AWDL programi %s.\n", g_address_known ? "adresini bildirdi"
                                                  : "GELMEDI");
    return g_address_known;
}

static BOOL GoAway(const BOOT *boot)
{
    UCHAR frame[64];
    ULONG chains = (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2 : 1;

    printf("AirDrop kanalina geciliyor (kanal %d)...\n", AWDL_CHANNEL);
    SendManagement(boot, frame,
                   D11BuildNull(frame, g_st.target.bssid, g_own_address,
                                g_st.sequence++, TRUE), "uyuyorum bildirimi");
    g_filter_override = MONITOR_FILTER;
    if (!SendStationMac(boot, CTXT_MODIFY, TRUE)) {
        g_filter_override = 0;
        return FALSE;
    }
    g_home_channel = g_channel;
    g_channel = AWDL_CHANNEL;
    if (!SendChannel(boot, g_st_fw, CTXT_MODIFY, chains)) {
        g_channel = g_home_channel;
        g_filter_override = 0;
        return FALSE;
    }
    g_frame_sink = ForwardFrame;
    g_away = TRUE;
    g_away_since = Microseconds();
    return TRUE;
}

static BOOL ComeHome(const BOOT *boot)
{
    UCHAR frame[64];
    ULONG chains = (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2 : 1;
    BOOL ok;

    g_away = FALSE;
    g_frame_sink = StationSink;
    g_channel = g_home_channel;
    ok = SendChannel(boot, g_st_fw, CTXT_MODIFY, chains);
    g_filter_override = 0;
    ok = SendStationMac(boot, CTXT_MODIFY, TRUE) && ok;
    PumpFor(boot, 100);
    SendManagement(boot, frame,
                   D11BuildNull(frame, g_st.target.bssid, g_own_address,
                                g_st.sequence++, FALSE), "uyandim bildirimi");
    printf("Eve donuldu (kanal %d): %s\n", g_channel, ok ? "tamam" : "HATA");
    return ok;
}

/* Called every turn of the bridge's loop: keeps the pipe to the AWDL daemon
 * and moves the card between the two channels as the away file says. */
static void TogetherTick(const BOOT *boot)
{
    static ULONG64 last_check;
    static char away_file[MAX_PATH];
    static BOOL have_away_file, looked;
    ULONG64 now = Microseconds();

    if (!looked) {
        looked = TRUE;
        have_away_file = GetEnvironmentVariableA("AXDROP_AWAY_FILE", away_file,
                                                  sizeof(away_file)) > 0;
    }
    if (g_client) {
        ServiceClient(boot);
    }
    if (!g_client && g_had_client) {
        DropClient();
    }
    if (!g_client) {
        TryAccept();
    }
    if (!have_away_file || now - last_check < 200000) {
        return;
    }
    last_check = now;
    {
        BOOL wanted = GetFileAttributesA(away_file) != INVALID_FILE_ATTRIBUTES;

        if (g_away && now - g_away_since > (ULONG64)MAX_AWAY_SECONDS * 1000000) {
            printf("En uzun uzakta kalma suresi doldu.\n");
            wanted = FALSE;
        }
        if (wanted && !g_away) {
            if (!GoAway(boot)) {
                printf("AirDrop kanalina gecilemedi.\n");
                DeleteFileA(away_file);
            }
        } else if (!wanted && g_away) {
            ComeHome(boot);
        }
    }
}
