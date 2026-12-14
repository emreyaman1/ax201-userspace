/*
 * Gives Windows the card's Wi-Fi connection: a Wintun adapter (WireGuard's
 * virtual network adapter, which carries bare IP packets) whose packets this
 * program wraps into 802.11 data frames for the access point, and whose incoming
 * packets come from the frames the access point sends. Included by fwboot.c
 * after station.h. Stage W4 of docs\wifi-client-plan.md (open networks, IPv4).
 *
 * The program answers ARP for the address the DHCP server gave us and finds the
 * hardware addresses of on-link neighbours itself; everything outside the
 * subnet goes to the router.
 */
#pragma once

typedef struct _WINTUN_ADAPTER *WINTUN_ADAPTER_HANDLE;
typedef struct _TUN_SESSION *WINTUN_SESSION_HANDLE;

typedef struct {
    HMODULE dll;
    WINTUN_ADAPTER_HANDLE (WINAPI *create)(LPCWSTR, LPCWSTR, const GUID *);
    void (WINAPI *close)(WINTUN_ADAPTER_HANDLE);
    void (WINAPI *luid)(WINTUN_ADAPTER_HANDLE, NET_LUID *);
    WINTUN_SESSION_HANDLE (WINAPI *start)(WINTUN_ADAPTER_HANDLE, DWORD);
    void (WINAPI *end)(WINTUN_SESSION_HANDLE);
    HANDLE (WINAPI *read_event)(WINTUN_SESSION_HANDLE);
    BYTE *(WINAPI *receive)(WINTUN_SESSION_HANDLE, DWORD *);
    void (WINAPI *release)(WINTUN_SESSION_HANDLE, const BYTE *);
    BYTE *(WINAPI *allocate)(WINTUN_SESSION_HANDLE, DWORD);
    void (WINAPI *send)(WINTUN_SESSION_HANDLE, const BYTE *);
} WINTUN_API;

#define ARP_CACHE_SIZE 32

static struct {
    WINTUN_API api;
    WINTUN_ADAPTER_HANDLE adapter;
    WINTUN_SESSION_HANDLE session;
    HANDLE read_event;
    NET_LUID luid;
    UCHAR mask[4];
    UCHAR router[4];
    BOOL router_set;
    struct {
        UCHAR ip[4], mac[6];
        BOOL used;
    } arp[ARP_CACHE_SIZE];
    ULONG next_slot;
    ULONG up_packets, up_bytes, down_packets, down_bytes;
    ULONG dropped_ipv6, dropped_unresolved, dropped_big, dropped_ring;
} g_bridge;

/* ---- Wintun ------------------------------------------------------------ */

static BOOL WintunLoad(const char *path)
{
    WINTUN_API *w = &g_bridge.api;
    HMODULE dll = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);

    if (dll == NULL) {
        printf("wintun.dll yuklenemedi, hata %lu\n", GetLastError());
        return FALSE;
    }
    w->dll = dll;
    *(FARPROC *)&w->create = GetProcAddress(dll, "WintunCreateAdapter");
    *(FARPROC *)&w->close = GetProcAddress(dll, "WintunCloseAdapter");
    *(FARPROC *)&w->luid = GetProcAddress(dll, "WintunGetAdapterLUID");
    *(FARPROC *)&w->start = GetProcAddress(dll, "WintunStartSession");
    *(FARPROC *)&w->end = GetProcAddress(dll, "WintunEndSession");
    *(FARPROC *)&w->read_event = GetProcAddress(dll, "WintunGetReadWaitEvent");
    *(FARPROC *)&w->receive = GetProcAddress(dll, "WintunReceivePacket");
    *(FARPROC *)&w->release = GetProcAddress(dll, "WintunReleaseReceivePacket");
    *(FARPROC *)&w->allocate = GetProcAddress(dll, "WintunAllocateSendPacket");
    *(FARPROC *)&w->send = GetProcAddress(dll, "WintunSendPacket");
    if (!w->create || !w->close || !w->luid || !w->start || !w->end ||
        !w->read_event || !w->receive || !w->release || !w->allocate ||
        !w->send) {
        printf("wintun.dll beklenen islevleri vermiyor.\n");
        return FALSE;
    }
    return TRUE;
}

static BOOL BridgeOpenAdapter(void)
{
    /* The same identity every time, so that Windows keeps one adapter. */
    static const GUID identity = { 0x7a3f5b4e, 0x1c2d, 0x4e8f,
                                   { 0x9a, 0x6b, 0x0d, 0x1e, 0x2f, 0x3a, 0x4b,
                                     0x5c } };
    WINTUN_API *w = &g_bridge.api;

    g_bridge.adapter = w->create(L"AXDrop", L"AXDrop", &identity);
    if (g_bridge.adapter == NULL) {
        printf("Wintun karti olusturulamadi, hata %lu\n", GetLastError());
        return FALSE;
    }
    w->luid(g_bridge.adapter, &g_bridge.luid);
    g_bridge.session = w->start(g_bridge.adapter, 0x400000);
    if (g_bridge.session == NULL) {
        printf("Wintun oturumu acilamadi, hata %lu\n", GetLastError());
        return FALSE;
    }
    g_bridge.read_event = w->read_event(g_bridge.session);
    return TRUE;
}

static void BridgeCloseAdapter(void)
{
    WINTUN_API *w = &g_bridge.api;

    if (g_bridge.session != NULL) {
        w->end(g_bridge.session);
        g_bridge.session = NULL;
    }
    if (g_bridge.adapter != NULL) {
        w->close(g_bridge.adapter);
        g_bridge.adapter = NULL;
    }
    g_bridge.router_set = FALSE;
}

/* Takes away addresses an earlier lease put on the adapter, and sets the
 * largest packet to what Wi-Fi carries. */
static void BridgeTidyAdapter(const UCHAR *keep_ip)
{
    PMIB_UNICASTIPADDRESS_TABLE table = NULL;
    MIB_IPINTERFACE_ROW row;
    ULONG i;

    if (GetUnicastIpAddressTable(AF_INET, &table) == NO_ERROR) {
        for (i = 0; i < table->NumEntries; i++) {
            MIB_UNICASTIPADDRESS_ROW *a = &table->Table[i];

            if (a->InterfaceLuid.Value == g_bridge.luid.Value &&
                memcmp(&a->Address.Ipv4.sin_addr, keep_ip, 4) != 0) {
                DeleteUnicastIpAddressEntry(a);
            }
        }
        FreeMibTable(table);
    }
    InitializeIpInterfaceEntry(&row);
    row.InterfaceLuid = g_bridge.luid;
    row.Family = AF_INET;
    if (GetIpInterfaceEntry(&row) == NO_ERROR) {
        row.NlMtu = 1500;
        row.SitePrefixLength = 0;
        SetIpInterfaceEntry(&row);
    }
}

/* The address, the route through the router and the name servers, as the
 * network's DHCP server gave them. May be called again for a new lease. */
static BOOL BridgeApply(const UCHAR *ip, const UCHAR *mask_in,
                        const UCHAR *router, const UCHAR (*name_servers)[4],
                        int dns_count)
{
    MIB_UNICASTIPADDRESS_ROW address;
    MIB_IPFORWARD_ROW2 route;
    DNS_INTERFACE_SETTINGS dns;
    WCHAR servers[200];
    GUID guid;
    ULONG prefix = 0;
    DWORD error;
    int i;

    BridgeTidyAdapter(ip);
    memcpy(g_bridge.mask, mask_in, 4);
    if (NetBe32(g_bridge.mask) == 0) {
        g_bridge.mask[0] = g_bridge.mask[1] = g_bridge.mask[2] = 255;
        g_bridge.mask[3] = 0;
    }
    {
        ULONG m = NetBe32(g_bridge.mask);

        while (m & 0x80000000u) {
            prefix++;
            m <<= 1;
        }
    }

    InitializeUnicastIpAddressEntry(&address);
    address.InterfaceLuid = g_bridge.luid;
    address.Address.si_family = AF_INET;
    memcpy(&address.Address.Ipv4.sin_addr, ip, 4);
    address.OnLinkPrefixLength = (UINT8)prefix;
    address.DadState = IpDadStatePreferred;
    error = CreateUnicastIpAddressEntry(&address);
    if (error != NO_ERROR && error != ERROR_OBJECT_ALREADY_EXISTS) {
        printf("Adres ayarlanamadi, hata %lu\n", error);
        return FALSE;
    }

    InitializeIpForwardEntry(&route);
    route.InterfaceLuid = g_bridge.luid;
    route.DestinationPrefix.Prefix.si_family = AF_INET;
    route.DestinationPrefix.PrefixLength = 0;
    route.NextHop.si_family = AF_INET;
    if (g_bridge.router_set && memcmp(g_bridge.router, router, 4) != 0) {
        memcpy(&route.NextHop.Ipv4.sin_addr, g_bridge.router, 4);
        DeleteIpForwardEntry2(&route);
    }
    memcpy(&route.NextHop.Ipv4.sin_addr, router, 4);
    route.Metric = 0;
    route.Protocol = MIB_IPPROTO_NETMGMT;
    error = CreateIpForwardEntry2(&route);
    if (error != NO_ERROR && error != ERROR_OBJECT_ALREADY_EXISTS) {
        printf("Varsayilan yol ayarlanamadi, hata %lu\n", error);
        return FALSE;
    }
    memcpy(g_bridge.router, router, 4);
    g_bridge.router_set = TRUE;

    servers[0] = L'\0';
    for (i = 0; i < dns_count; i++) {
        WCHAR one[20];

        swprintf_s(one, ARRAYSIZE(one), L"%s%u.%u.%u.%u", i ? L"," : L"",
                   name_servers[i][0], name_servers[i][1], name_servers[i][2],
                   name_servers[i][3]);
        wcscat_s(servers, ARRAYSIZE(servers), one);
    }
    if (servers[0] != L'\0' &&
        ConvertInterfaceLuidToGuid(&g_bridge.luid, &guid) == NO_ERROR) {
        memset(&dns, 0, sizeof(dns));
        dns.Version = DNS_INTERFACE_SETTINGS_VERSION1;
        dns.Flags = DNS_SETTING_NAMESERVER;
        dns.NameServer = servers;
        error = SetInterfaceDnsSettings(guid, &dns);
        if (error != NO_ERROR) {
            printf("DNS ayarlanamadi, hata %lu (devam ediliyor)\n", error);
        }
    }
    printf("Windows'a ag ayari yapildi: on ek uzunlugu %lu, %d DNS sunucusu.\n",
           prefix, dns_count);
    return TRUE;
}

static BOOL BridgeConfigure(void)
{
    return BridgeApply(g_st.ip, g_st.dhcp.mask, g_st.router, g_st.dhcp.dns,
                       g_st.dhcp.dns_count);
}

/* ---- neighbours -------------------------------------------------------- */

static void BridgeLearn(const UCHAR *ip, const UCHAR *mac)
{
    ULONG i;

    for (i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_bridge.arp[i].used && memcmp(g_bridge.arp[i].ip, ip, 4) == 0) {
            memcpy(g_bridge.arp[i].mac, mac, 6);
            return;
        }
    }
    i = g_bridge.next_slot++ % ARP_CACHE_SIZE;
    memcpy(g_bridge.arp[i].ip, ip, 4);
    memcpy(g_bridge.arp[i].mac, mac, 6);
    g_bridge.arp[i].used = TRUE;
}

static const UCHAR *BridgeLookup(const UCHAR *ip)
{
    ULONG i;

    for (i = 0; i < ARP_CACHE_SIZE; i++) {
        if (g_bridge.arp[i].used && memcmp(g_bridge.arp[i].ip, ip, 4) == 0) {
            return g_bridge.arp[i].mac;
        }
    }
    return NULL;
}

/* ---- the two directions ------------------------------------------------ */

/* From the access point to Windows (called for every IPv4 payload received). */
static void BridgeReceive(const UCHAR *packet, ULONG length)
{
    WINTUN_API *w = &g_bridge.api;
    ULONG total;
    BYTE *out;

    if (g_bridge.session == NULL || length < 20 || (packet[0] >> 4) != 4) {
        return;
    }
    total = NetBe16(packet + 2);
    if (total < 20 || total > length) {
        return;
    }
    out = w->allocate(g_bridge.session, total);
    if (out == NULL) {
        g_bridge.dropped_ring++;
        return;
    }
    memcpy(out, packet, total);
    w->send(g_bridge.session, out);
    g_bridge.down_packets++;
    g_bridge.down_bytes += total;
}

/* From Windows to the access point. */
static void BridgeSendUp(const BOOT *boot, const UCHAR *packet, ULONG size)
{
    static const UCHAR broadcast[6] = { 255, 255, 255, 255, 255, 255 };
    UCHAR mac[6], frame[2000], dst[4], masked_dst[4], masked_ip[4];
    ULONG total, rate, i;
    BOOL multicast = FALSE;
    const UCHAR *known;

    if (size < 20 || (packet[0] >> 4) != 4) {
        g_bridge.dropped_ipv6++;
        return;
    }
    if (size + 8 > TX_MAX_BODY) {
        g_bridge.dropped_big++;
        return;
    }
    memcpy(dst, packet + 16, 4);
    for (i = 0; i < 4; i++) {
        masked_dst[i] = (UCHAR)(dst[i] & g_bridge.mask[i]);
        masked_ip[i] = (UCHAR)(g_st.ip[i] & g_bridge.mask[i]);
    }
    if (memcmp(dst, "\xff\xff\xff\xff", 4) == 0 ||
        ((dst[0] | g_bridge.mask[0]) == 255 &&      /* every host bit set */
         (dst[1] | g_bridge.mask[1]) == 255 &&
         (dst[2] | g_bridge.mask[2]) == 255 &&
         (dst[3] | g_bridge.mask[3]) == 255 &&
         memcmp(masked_dst, masked_ip, 4) == 0)) {
        memcpy(mac, broadcast, 6);
        multicast = TRUE;
    } else if (dst[0] >= 224 && dst[0] <= 239) {
        mac[0] = 0x01;
        mac[1] = 0x00;
        mac[2] = 0x5e;
        mac[3] = (UCHAR)(dst[1] & 0x7f);
        mac[4] = dst[2];
        mac[5] = dst[3];
        multicast = TRUE;
    } else if (memcmp(masked_dst, masked_ip, 4) == 0) {
        known = BridgeLookup(dst);
        if (known == NULL) {
            SendArp(boot, 1, broadcast, (const UCHAR *)"\0\0\0\0\0\0", dst);
            g_bridge.dropped_unresolved++;
            return;
        }
        memcpy(mac, known, 6);
    } else {
        memcpy(mac, g_st.router_mac, 6);
    }
    total = D11BuildData(frame, g_st.target.bssid, g_own_address, mac,
                         g_st.sequence++, 0x0800, packet, size, 0);
    rate = (multicast || !g_st.use_tlc) ? g_st.mgmt_rate : 0;
    if (SendFrame(boot, frame, total, rate, FALSE)) {
        g_bridge.up_packets++;
        g_bridge.up_bytes += size;
    }
}

/* ---- the loop ---------------------------------------------------------- */

/* Opens the adapter, configures Windows, and carries packets for `seconds`
 * (or until Ctrl+C or until the access point lets go of us). */
static void BridgeRun(const BOOT *boot, ULONG seconds)
{
    WINTUN_API *w = &g_bridge.api;
    ULONG64 end = Microseconds() + (ULONG64)seconds * 1000000, last = 0;
    ULONG64 last_stop_check = 0;
    ULONG deauths = g_st.deauths;
    char stop_file[MAX_PATH];
    BOOL have_stop = GetEnvironmentVariableA("AXDROP_STOP_FILE", stop_file,
                                              sizeof(stop_file)) > 0;

    if (!WintunLoad(g_wintun_path) || !BridgeOpenAdapter() ||
        !BridgeConfigure()) {
        BridgeCloseAdapter();
        return;
    }
    memcpy(g_bridge.arp[0].ip, g_st.router, 4);
    memcpy(g_bridge.arp[0].mac, g_st.router_mac, 6);
    g_bridge.arp[0].used = TRUE;
    g_bridge.next_slot = 1;
    g_ip_sink = BridgeReceive;
    g_arp_sink = BridgeLearn;
    SetConsoleCtrlHandler(OnBreak, TRUE);
    timeBeginPeriod(1);
    printf("BRIDGE_READY\n");

    while (!g_stop && Microseconds() < end) {
        DWORD size;
        BYTE *packet;
        ULONG64 now = Microseconds();

        while ((packet = w->receive(g_bridge.session, &size)) != NULL) {
            if (!g_away) {      /* away on AWDL's channel nothing can be sent home */
                BridgeSendUp(boot, packet, size);
            }
            w->release(g_bridge.session, packet);
        }
        if (!Pump(boot) || !ServiceStation(boot)) {
            break;
        }
        if (g_together) {
            TogetherTick(boot);
        }
        if (g_st.deauths != deauths) {
            printf("Erisim noktasi baglantiyi kesti.\n");
            break;
        }
        if (now - last >= 5000000) {
            last = now;
            printf("  Windows'tan %lu paket (%lu KB), Windows'a %lu paket (%lu KB); "
                   "atilan: IPv6 %lu, cozumlenemeyen %lu, buyuk %lu, tampon %lu; "
                   "isaret cercevesi %lu\n", g_bridge.up_packets,
                   g_bridge.up_bytes / 1024, g_bridge.down_packets,
                   g_bridge.down_bytes / 1024, g_bridge.dropped_ipv6,
                   g_bridge.dropped_unresolved, g_bridge.dropped_big,
                   g_bridge.dropped_ring, g_st.beacons);
        }
        if (have_stop && now - last_stop_check >= 250000) {
            last_stop_check = now;
            if (GetFileAttributesA(stop_file) != INVALID_FILE_ATTRIBUTES) {
                printf("Durdurma dosyasi goruldu.\n");
                break;
            }
        }
        WaitForSingleObject(g_bridge.read_event, 1);
    }
    timeEndPeriod(1);
    g_ip_sink = NULL;
    g_arp_sink = NULL;
    BridgeCloseAdapter();
    printf("Kopru kapandi: Windows'tan %lu paket, Windows'a %lu paket tasindi.\n",
           g_bridge.up_packets, g_bridge.down_packets);
}
