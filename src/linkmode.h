/*
 * fwboot --link <wintun.dll>: the long-running link of docs\always-on-plan.md.
 * It holds the card's memory from the start, and does what the lines on its
 * standard input say: "network" (remember what Windows is connected to),
 * "connect" (the driver is on the card now: join that network; "connect 11"
 * only on that channel, for tests), "wake <s>"
 * (an iPhone wants AirDrop), "release" (let the card go back to Windows) and
 * "quit" (also at the end of the input). It reports on standard output in lines
 * that start with @; everything else is the log. Included by fwboot.c after
 * link.h, wlan.h, login.h and linkradio.h.
 */
#pragma once

#define LINK_SLEPT_MS   10000   /* a gap this long: the PC slept */
#define LINK_WAIT_AWDL  10000   /* for the AWDL program's address */
#define LINK_ALIVE_MS   5000    /* how often it says it is still running */

static struct {
    WLAN_NETWORK network;
    BOOL have_network;
    PEAP_LOGIN login;               /* of a network that asks for one */
    PEAP_TRUST trust;
    BOOL connected;                 /* the driver is open, the link runs */
    int only_channel;               /* "connect <n>": for tests */
    BOOL quit;
    char line[256];
    int line_length;
    BOOL was_away;
    ULONG64 last_loop, awdl_deadline, alive_at;
    BOOL waiting_awdl;
} g_mode_link;

/* --link-test: a radio that hears nothing, for a run without the card. */
static BOOL StubScan(void *c, int channel, const UCHAR *p, ULONG n)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(channel);
    UNREFERENCED_PARAMETER(p);
    UNREFERENCED_PARAMETER(n);
    return TRUE;
}
static BOOL StubJoin(void *c, const BSS_INFO *b, const UCHAR *own)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(b);
    UNREFERENCED_PARAMETER(own);
    return FALSE;
}
static BOOL StubAssociated(void *c, const BSS_INFO *b, const D11_ASSOC *a)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(b);
    UNREFERENCED_PARAMETER(a);
    return FALSE;
}
static BOOL StubSetKey(void *c, BOOL pairwise, int id, const UCHAR *key)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(pairwise);
    UNREFERENCED_PARAMETER(id);
    UNREFERENCED_PARAMETER(key);
    return FALSE;
}
static BOOL StubSend(void *c, const UCHAR *f, ULONG n, int kind, BOOL protect)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(f);
    UNREFERENCED_PARAMETER(n);
    UNREFERENCED_PARAMETER(kind);
    UNREFERENCED_PARAMETER(protect);
    return TRUE;
}
static BOOL StubAway(void *c, int channel)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(channel);
    return FALSE;
}
static BOOL StubHome(void *c) { UNREFERENCED_PARAMETER(c); return TRUE; }
static BOOL StubShare(void *c, BOOL on)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(on);
    return FALSE;
}
static void StubLeave(void *c) { UNREFERENCED_PARAMETER(c); }

static const LINK_RADIO g_stub_radio = {
    NULL, StubScan, StubJoin, StubAssociated, StubSetKey, StubSend, StubAway,
    StubHome, StubShare, StubLeave
};

/* ---- what the host does for the link ------------------------------------ */

static void LinkHostAddress(void *context, const DHCP_REPLY *lease)
{
    UNREFERENCED_PARAMETER(context);
    if (g_bridge.adapter == NULL && !BridgeOpenAdapter()) {
        printf("@state failed adapter\n");
        return;
    }
    if (!BridgeApply(lease->your_ip, lease->mask, lease->router, lease->dns,
                     lease->dns_count)) {
        printf("@state failed adapter\n");
        return;
    }
    printf("@lease applied\n");
}

static void LinkHostDeliver(void *context, const UCHAR *packet, ULONG length)
{
    UNREFERENCED_PARAMETER(context);
    g_ln.last_traffic = GetTickCount64();
    BridgeReceive(packet, length);
}

static void LinkHostState(void *context, int state, const char *detail)
{
    UNREFERENCED_PARAMETER(context);
    switch (state) {
    case LINK_SAYS_ONLINE:
        printf("@state online %d %s %s\n", g_ln.link.bss.channel, detail,
               g_ln.link.config.secured ? "wpa2" : "open");
        break;
    case LINK_SAYS_OFFLINE:
        if (strncmp(detail, "the access point let go", 23) == 0) {
            printf("  neden kodu: %u\n", (unsigned)g_ln.link.last_reason);
        }
        printf("@state offline %s\n", detail);
        break;
    case LINK_SAYS_FAILED:
        printf("@state failed %s\n", detail);
        break;
    default:
        printf("@state connecting %s\n", detail);
        break;
    }
}

static const LINK_HOST g_link_host = { NULL, LinkHostAddress, LinkHostDeliver,
                                       LinkHostState };

/* ---- the commands -------------------------------------------------------- */

static void LinkCommandNetwork(void)
{
    WLAN_NETWORK found;
    const char *why;
    int result = WlanCurrent(&found, &why);

    if (result == 1) {
        g_mode_link.network = found;
        g_mode_link.have_network = TRUE;
        printf("@network ok %s %d\n", found.secured ? "wpa2" : "open",
               found.channel);
    } else if (result == 0 && g_mode_link.have_network) {
        printf("@network ok %s %d remembered\n",
               g_mode_link.network.secured ? "wpa2" : "open",
               g_mode_link.network.channel);
    } else if (result == 0) {
        printf("@network none\n");
    } else {
        g_mode_link.have_network = FALSE;
        printf("@network unsupported %s\n", why);
    }
    SecureZeroMemory(&found, sizeof(found));
}

/* A random locally administered address, until the AWDL program gives its. */
static void LinkRandomAddress(UCHAR *address)
{
    if (WpaRandom(address, 6)) {
        address[0] = (UCHAR)((address[0] | 0x02) & 0xfe);
    }
}

static void LinkCommandConnect(void)
{
    ULONG raw_rev, rf_id, hw_rev;

    if (g_mode_link.connected) {
        return;
    }
    if (!g_mode_link.have_network) {
        printf("@state failed no-network\n");
        return;
    }
    if (g_mode_link.network.enterprise) {
        /* Before the card is taken: without a login there is nothing to do. */
        if (!LoginProfile(g_mode_link.network.eap_config,
                          &g_mode_link.trust)) {
            printf("@state failed login-method\n");
            return;
        }
        if (!LoginLoad((const UCHAR *)g_mode_link.network.ssid,
                       g_mode_link.network.ssid_length, &g_mode_link.login)) {
            printf("@state failed no-login\n");
            return;
        }
    }
    if (g_dry) {                        /* --link-test: no card to open */
        g_mode_link.connected = TRUE;
        g_mode_link.waiting_awdl = TRUE;
        g_mode_link.awdl_deadline = GetTickCount64() + LINK_WAIT_AWDL;
        return;
    }
    g_io_failed = FALSE;
    g_device = OpenProbe(300);          /* 30 s */
    if (g_device == INVALID_HANDLE_VALUE) {
        printf("@state failed driver\n");
        return;
    }
    raw_rev = Rd(AXPROBE_CSR_HW_REV);
    rf_id = Rd(AXPROBE_CSR_HW_RF_ID);
    hw_rev = (raw_rev & 0xfff0) | ((((raw_rev << 2) & 0xc) >> 2) << 2);
    if (g_io_failed || hw_rev != HW_REV_TYPE_QUZ ||
        ((rf_id >> 12) & 0xfff) != RF_TYPE_HR2) {
        CloseHandle(g_device);
        g_device = INVALID_HANDLE_VALUE;
        printf("@state failed card\n");
        return;
    }
    g_ln.hw_rev = hw_rev;
    g_ln.raw_rev = raw_rev;
    g_mode_link.connected = TRUE;
    /* The link starts at the next turn, once the AWDL program's address is
     * known (it may be already). */
    g_mode_link.waiting_awdl = TRUE;
    g_mode_link.awdl_deadline = GetTickCount64() + LINK_WAIT_AWDL;
}

static void LinkStartNow(void)
{
    LINK_CONFIG config;

    g_mode_link.waiting_awdl = FALSE;
    if (!g_address_known) {
        LinkRandomAddress(g_own_address);
        printf("AWDL programi adres bildirmedi; gecici bir adres kullaniliyor.\n");
    }
    if (GetEnvironmentVariableA("AXDROP_REAL_MAC", NULL, 0) > 0) {
        /* The address Windows had on this network: a network that knows its
         * devices knows that one. Never printed. */
        if (g_mode_link.network.have_mac) {
            memcpy(g_own_address, g_mode_link.network.mac, 6);
            g_keep_address = TRUE;
            printf("Windows'un bu agdaki adresi kullaniliyor (deneme).\n");
        } else {
            printf("Windows'un adresi okunamadi.\n");
        }
    }
    memset(&config, 0, sizeof(config));
    memcpy(config.ssid, g_mode_link.network.ssid,
           g_mode_link.network.ssid_length);
    config.ssid_length = g_mode_link.network.ssid_length;
    config.secured = g_mode_link.network.secured;
    memcpy(config.pmk, g_mode_link.network.pmk, WPA_PMK_BYTES);
    config.enterprise = g_mode_link.network.enterprise;
    if (config.enterprise) {
        config.login = g_mode_link.login;
        config.trust = g_mode_link.trust;
    }
    config.hint_channel = g_mode_link.network.channel;
    config.extra_count = g_mode_link.network.channel_count;
    memcpy(config.extra_channels, g_mode_link.network.channels,
           sizeof(config.extra_channels));
    config.only_channel = g_mode_link.only_channel;
    memcpy(config.own, g_own_address, 6);
    LinkStart(&g_ln.link, &config, GetTickCount64());
    SecureZeroMemory(&config, sizeof(config));
}

static void LinkRelease(void)
{
    if (g_mode_link.connected) {
        LinkStop(&g_ln.link, GetTickCount64());
        LinkStopCard();
        if (g_device != INVALID_HANDLE_VALUE) {
            CloseHandle(g_device);
            g_device = INVALID_HANDLE_VALUE;
        }
    }
    g_mode_link.connected = FALSE;
    g_mode_link.waiting_awdl = FALSE;
    BridgeCloseAdapter();
    printf("@state released\n");
}

static void LinkCommand(const char *command)
{
    /* Some writers put a byte order mark before the first line. */
    if (strncmp(command, "\xef\xbb\xbf", 3) == 0) {
        command += 3;
    }
    if (strcmp(command, "network") == 0) {
        LinkCommandNetwork();
    } else if (strcmp(command, "connect") == 0 ||
               strncmp(command, "connect ", 8) == 0) {
        g_mode_link.only_channel = atoi(command + 7);
        LinkCommandConnect();
    } else if (strncmp(command, "wake", 4) == 0) {
        int seconds = atoi(command + 4);

        if (g_mode_link.connected) {
            LinkWake(&g_ln.link, seconds > 0 && seconds < 240 ? seconds : 15,
                     GetTickCount64());
        }
    } else if (strcmp(command, "release") == 0) {
        LinkRelease();
    } else if (strcmp(command, "quit") == 0) {
        g_mode_link.quit = TRUE;
    }
}

/* Reads what has arrived on standard input without waiting. */
static void LinkReadCommands(void)
{
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);

    for (;;) {
        DWORD available = 0, got = 0;
        char c;

        if (!PeekNamedPipe(input, NULL, 0, NULL, &available, NULL)) {
            g_mode_link.quit = TRUE;        /* whoever drove us is gone */
            return;
        }
        if (available == 0 || !ReadFile(input, &c, 1, &got, NULL) || got != 1) {
            return;
        }
        if (c == '\n') {
            g_mode_link.line[g_mode_link.line_length] = '\0';
            g_mode_link.line_length = 0;
            LinkCommand(g_mode_link.line);
        } else if (c != '\r' &&
                   g_mode_link.line_length < (int)sizeof(g_mode_link.line) - 1) {
            g_mode_link.line[g_mode_link.line_length++] = c;
        }
    }
}

/* ---- the loop ------------------------------------------------------------ */

/* Whether the card is on AWDL's channel as a station. */
static BOOL LinkOnAwdlChannel(void)
{
    return g_mode_link.connected && g_ln.station &&
           (LinkElsewhere(&g_ln.link) ||
            (g_ln.link.shared && g_ln.link.state >= LINK_ASSOCIATING));
}

/* The AWDL program says whether anyone will be on its channel for a while:
 * if not, a visit is spent at home (LinkPeek). */
static void LinkClientChannel(int channel)
{
    /* Hopping between bands has stopped the card's firmware: a visit from 5 GHz
     * is spent away, with the internet paused. */
    if (g_mode_link.connected && g_ln.station && g_ln.home_channel <= 14) {
        LinkPeek(&g_ln.link, channel == 0, GetTickCount64());
        g_away = LinkOnAwdlChannel();
    }
}

/* The pipe to the AWDL program; frames it sends go out only while we are on
 * its channel as a station. */
static void LinkServeAwdl(void)
{
    g_away = LinkOnAwdlChannel();
    if (g_client) {
        ServiceClient(g_ln.boot);
    }
    if (!g_client && g_had_client) {
        DropClient();
        g_address_known = FALSE;
    }
    if (!g_client) {
        TryAccept();
    }
    if (g_mode_link.connected && g_ln.link.started && g_address_known &&
        !g_keep_address) {
        LinkSetAddress(&g_ln.link, g_own_address, GetTickCount64());
    }
}

static void LinkWindowsPackets(void)
{
    WINTUN_API *w = &g_bridge.api;
    DWORD size;
    BYTE *packet;
    int count = 0;

    if (g_bridge.session == NULL) {
        return;
    }
    /* On AWDL's channel they wait in the adapter and go once we are home. */
    if (LinkElsewhere(&g_ln.link)) {
        return;
    }
    /* A bounded batch, so that receiving is not starved. */
    while (count++ < 64 &&
           (packet = w->receive(g_bridge.session, &size)) != NULL) {
        g_ln.last_traffic = GetTickCount64();
        LinkSendIp(&g_ln.link, packet, size, GetTickCount64());
        w->release(g_bridge.session, packet);
    }
}

static volatile ULONG64 g_turn_at;     /* when the loop last went round */
static HANDLE g_main_thread;

static void LinkTurn(void)
{
    ULONG64 now = GetTickCount64();
    BOOL slept = now - g_mode_link.last_loop > LINK_SLEPT_MS;

    g_turn_at = now;

    g_mode_link.last_loop = now;
    if (g_mode_link.connected && now >= g_mode_link.alive_at) {
        g_mode_link.alive_at = now + LINK_ALIVE_MS;
        printf("@alive\n");
    }
    LinkServeAwdl();
    if (g_mode_link.waiting_awdl) {
        if (g_address_known || now > g_mode_link.awdl_deadline) {
            LinkStartNow();
        }
        return;
    }
    if (!g_mode_link.connected) {
        return;
    }
    if (g_io_failed) {
        /* The card is no longer ours (removed, or the driver was replaced). */
        LinkRelease();
        printf("@state failed card-lost\n");
        return;
    }
    if (slept && g_ln.link.started) {
        printf("Bilgisayar uykudan uyandi; baglanti yeniden kuruluyor.\n");
        LinkFail(&g_ln.link, "woke");
    }
    if (LinkCardUp()) {
        if (!Pump(g_ln.boot)) {
            PrintState("calisirken", g_ln.boot);
            if (g_ln.link.assoc.ht) {
                g_ln.link.ht_failed = TRUE;
            }
            if (g_ln.link.state != LINK_IDLE) {
                LinkFail(&g_ln.link, "the card reported an error");
            }
            LinkStopCard();
        }
        LinkDrain();
    }
    LinkWindowsPackets();
    LinkDrain();
    LinkTick(&g_ln.link, GetTickCount64());
    LinkDrain();
    if (g_ln.link.away != g_mode_link.was_away) {
        g_mode_link.was_away = g_ln.link.away;
        if (!g_ln.link.away && g_ln.link.peeks > 0) {
            printf("  ziyaret sirasinda %lu kez eve ugradi, evde %llu ms\n",
                   g_ln.link.peeks, g_ln.link.peek_ms);
        }
        printf("@visit %s\n", g_ln.link.away ? "away" : "home");
    }
}

/* A stuck or crashing link program says where, as an offset into its image
 * (the linker's map file names the function). */

/* Written straight to the pipe: the program may be stuck inside printf. */
static void LinkSayNow(const char *text)
{
    DWORD put;

    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)strlen(text), &put,
              NULL);
}

static LONG WINAPI LinkCrashed(EXCEPTION_POINTERS *info)
{
    char text[80];

    if (info->ExceptionRecord->ExceptionCode >= 0xc0000000u) {
        sprintf_s(text, sizeof(text), "\n@crash 0x%08lx 0x%llx\n",
                  info->ExceptionRecord->ExceptionCode,
                  (unsigned long long)((ULONG64)
                      info->ExceptionRecord->ExceptionAddress -
                      (ULONG64)GetModuleHandleA(NULL)));
        LinkSayNow(text);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI LinkWatchdog(LPVOID unused)
{
    UNREFERENCED_PARAMETER(unused);
    for (;;) {
        Sleep(1000);
        if (g_mode_link.connected && g_turn_at != 0 &&
            GetTickCount64() - g_turn_at > 3000) {
            CONTEXT context;

            memset(&context, 0, sizeof(context));
            context.ContextFlags = CONTEXT_CONTROL;
            if (SuspendThread(g_main_thread) != (DWORD)-1) {
                if (GetThreadContext(g_main_thread, &context)) {
                    char text[48];

                    sprintf_s(text, sizeof(text), "\n@stuck 0x%llx\n",
                              (unsigned long long)(context.Rip -
                                  (ULONG64)GetModuleHandleA(NULL)));
                    LinkSayNow(text);
                }
                ResumeThread(g_main_thread);
            }
            g_turn_at = GetTickCount64();       /* say it again in 3 s */
        }
    }
}

/* The Windows power manager slows background programs; a network link must
 * not be slowed. */
static void LinkNoThrottle(void)
{
    PROCESS_POWER_THROTTLING_STATE state = { 0 };

    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED |
                        PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    state.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state,
                          sizeof(state));
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
}

static int LinkMode(const FW_IMAGE *fw, BOOT *boot, const char *wintun)
{
    if (!WintunLoad(wintun)) {
        printf("@state failed wintun\n");
        return 1;
    }
    memset(&g_mode_link, 0, sizeof(g_mode_link));
    memset(&g_ln, 0, sizeof(g_ln));
    g_ln.fw = fw;
    g_ln.boot = boot;
    LinkInit(&g_ln.link, g_dry ? &g_stub_radio : &g_link_radio, &g_link_host);
    g_link_mode = g_together = TRUE;
    g_on_channel = LinkClientChannel;
    g_channel = LINK_AWDL_CHANNEL;
    SetConsoleCtrlHandler(OnBreak, TRUE);
    LinkNoThrottle();
    timeBeginPeriod(1);
    AddVectoredExceptionHandler(0, LinkCrashed);
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
                    &g_main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
    CreateThread(NULL, 0, LinkWatchdog, NULL, 0, NULL);
    TryAccept();                        /* the pipe exists from the start */
    printf("@memory ready\n");
    g_mode_link.last_loop = GetTickCount64();

    while (!g_mode_link.quit && !g_stop) {
        LinkReadCommands();
        LinkTurn();
        if (g_mode_link.connected && g_bridge.session != NULL &&
            GetTickCount64() - g_ln.last_traffic < 2000) {
            WaitForSingleObject(g_bridge.read_event, 1);
        } else if (g_mode_link.connected) {
            Sleep(5);
        } else {
            Sleep(50);
        }
    }

    LinkRelease();
    timeEndPeriod(1);
    SecureZeroMemory(&g_mode_link.network, sizeof(g_mode_link.network));
    SecureZeroMemory(&g_mode_link.login, sizeof(g_mode_link.login));
    SecureZeroMemory(&g_ln.link.config.login, sizeof(g_ln.link.config.login));
    if (g_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(g_pipe);
        g_pipe = INVALID_HANDLE_VALUE;
    }
    return 0;
}
