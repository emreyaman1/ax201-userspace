/*
 * What Windows is connected to right now, asked while Windows' own driver still
 * has the card: the network's name, its channel and, for WPA2-Personal, the key
 * of the saved profile (reading it needs administrator rights). Included by
 * fwboot.c for the link mode (linkmode.h). The name and the key stay in this
 * process; nothing prints them.
 */
#pragma once

#include <wlanapi.h>
#include <iphlpapi.h>

typedef struct {
    char ssid[33];
    ULONG ssid_length;
    BOOL secured;                   /* WPA2-Personal, else open */
    UCHAR pmk[WPA_PMK_BYTES];
    int channel;                    /* 0 if Windows did not say */
    UCHAR mac[6];                   /* the address Windows has on this network */
    BOOL have_mac;
    int channels[8], channel_count; /* every channel the network is heard on */
    /* A network that takes a user name and password (secured, too): the
     * profile's <EapHostConfig>, which holds settings and no password. */
    BOOL enterprise;
    WCHAR eap_config[6000];
} WLAN_NETWORK;

/* The channels on which Windows hears this network (its access points). */
static void WlanBssChannels(HANDLE client, const GUID *guid,
                            const DOT11_SSID *ssid, WLAN_NETWORK *network)
{
    PWLAN_BSS_LIST list = NULL;
    DWORD i;
    int k;

    network->channel_count = 0;
    if (WlanGetNetworkBssList(client, guid, (PDOT11_SSID)ssid,
                              dot11_BSS_type_any, FALSE, NULL, &list) !=
            ERROR_SUCCESS || list == NULL) {
        return;
    }
    for (i = 0; i < list->dwNumberOfItems && network->channel_count < 8; i++) {
        ULONG khz = list->wlanBssEntries[i].ulChCenterFrequency;
        int channel = khz >= 5000000 ? (int)((khz - 5000000) / 5000)
                      : (khz >= 2412000 && khz <= 2472000)
                            ? (int)((khz - 2407000) / 5000) : 0;
        BOOL listed = channel == 0;

        for (k = 0; k < network->channel_count; k++) {
            listed = listed || network->channels[k] == channel;
        }
        if (!listed) {
            network->channels[network->channel_count++] = channel;
        }
    }
    WlanFreeMemory(list);
}

/* The hardware address of the adapter with this GUID (what Windows uses on the
 * network now: with random addresses on, the one it made for it). */
static BOOL WlanAdapterAddress(const GUID *guid, UCHAR *mac)
{
    WCHAR text[64];
    char name[64];
    ULONG size = 0;
    IP_ADAPTER_ADDRESSES *all, *a;
    BOOL found = FALSE;

    if (StringFromGUID2(guid, text, ARRAYSIZE(text)) == 0 ||
        WideCharToMultiByte(CP_ACP, 0, text, -1, name, sizeof(name), NULL,
                            NULL) == 0) {
        return FALSE;
    }
    GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST |
                         GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
                         NULL, NULL, &size);
    all = (IP_ADAPTER_ADDRESSES *)malloc(size);
    if (all == NULL) {
        return FALSE;
    }
    if (GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST |
                             GAA_FLAG_SKIP_MULTICAST |
                             GAA_FLAG_SKIP_DNS_SERVER, NULL, all, &size) ==
        NO_ERROR) {
        for (a = all; a != NULL && !found; a = a->Next) {
            if (_stricmp(a->AdapterName, name) == 0 &&
                a->PhysicalAddressLength == 6) {
                memcpy(mac, a->PhysicalAddress, 6);
                found = (mac[0] & 1) == 0;
            }
        }
    }
    free(all);
    return found;
}

/* The text between <keyMaterial> and </keyMaterial> of a profile, with XML's
 * escapes undone, as UTF-8. */
static BOOL WlanKeyMaterial(const WCHAR *xml, char *out, int size)
{
    const WCHAR *at = wcsstr(xml, L"<keyMaterial>");
    const WCHAR *end;
    WCHAR text[200];
    int n = 0;

    if (at == NULL || wcsstr(xml, L"<protected>true</protected>") != NULL) {
        return FALSE;
    }
    at += wcslen(L"<keyMaterial>");
    end = wcsstr(at, L"</keyMaterial>");
    if (end == NULL) {
        return FALSE;
    }
    while (at < end && n < ARRAYSIZE(text) - 1) {
        static const struct {
            const WCHAR *escape;
            WCHAR value;
        } escapes[] = { { L"&amp;", L'&' }, { L"&lt;", L'<' },
                        { L"&gt;", L'>' }, { L"&quot;", L'"' },
                        { L"&apos;", L'\'' } };
        size_t k;
        BOOL replaced = FALSE;

        for (k = 0; k < ARRAYSIZE(escapes) && !replaced; k++) {
            size_t length = wcslen(escapes[k].escape);

            if (wcsncmp(at, escapes[k].escape, length) == 0) {
                text[n++] = escapes[k].value;
                at += length;
                replaced = TRUE;
            }
        }
        if (!replaced && wcsncmp(at, L"&#", 2) == 0) {
            const WCHAR *digits = at + 2;
            int base = 10;
            WCHAR *stop = NULL;
            long value;

            if (*digits == L'x') {
                base = 16;
                digits++;
            }
            value = wcstol(digits, &stop, base);
            if (stop != NULL && *stop == L';' && value > 0 && value < 0xffff) {
                text[n++] = (WCHAR)value;
                at = stop + 1;
                replaced = TRUE;
            }
        }
        if (!replaced) {
            text[n++] = *at++;
        }
    }
    text[n] = L'\0';
    n = WideCharToMultiByte(CP_UTF8, 0, text, -1, out, size, NULL, NULL);
    SecureZeroMemory(text, sizeof(text));
    return n > 0;
}

/* The channel Windows' driver is on; 0 if it does not say. */
static int WlanChannel(HANDLE client, const GUID *interface_id)
{
    ULONG *channel = NULL;
    DWORD size = 0;
    int result = 0;

    if (WlanQueryInterface(client, interface_id, wlan_intf_opcode_channel_number,
                           NULL, &size, (PVOID *)&channel, NULL) ==
            ERROR_SUCCESS &&
        channel != NULL && size >= sizeof(ULONG)) {
        result = (int)*channel;
    }
    if (channel != NULL) {
        WlanFreeMemory(channel);
    }
    return result;
}

/* Reads the key of the connection's profile and turns it into the master key. */
static BOOL WlanKey(HANDLE client, const GUID *interface_id,
                    const WCHAR *profile, WLAN_NETWORK *network)
{
    LPWSTR xml = NULL;
    DWORD flags = WLAN_PROFILE_GET_PLAINTEXT_KEY, access = 0;
    char passphrase[200];
    BOOL ok = FALSE;

    if (WlanGetProfile(client, interface_id, profile, NULL, &xml, &flags,
                       &access) == ERROR_SUCCESS &&
        xml != NULL && WlanKeyMaterial(xml, passphrase, sizeof(passphrase))) {
        ok = WpaPmk(passphrase, (const UCHAR *)network->ssid,
                    network->ssid_length, network->pmk);
    }
    SecureZeroMemory(passphrase, sizeof(passphrase));
    if (xml != NULL) {
        SecureZeroMemory(xml, wcslen(xml) * sizeof(WCHAR));
        WlanFreeMemory(xml);
    }
    return ok;
}

/* Copies the profile's login settings; the password is not among them. */
static BOOL WlanEapConfig(HANDLE client, const GUID *interface_id,
                          const WCHAR *profile, WLAN_NETWORK *network)
{
    static const WCHAR end_tag[] = L"</EapHostConfig>";
    LPWSTR xml = NULL;
    DWORD flags = 0, access = 0;
    BOOL ok = FALSE;

    if (WlanGetProfile(client, interface_id, profile, NULL, &xml, &flags,
                       &access) == ERROR_SUCCESS &&
        xml != NULL) {
        const WCHAR *from = wcsstr(xml, L"<EapHostConfig");
        const WCHAR *to = from != NULL ? wcsstr(from, end_tag) : NULL;

        if (to != NULL) {
            size_t length = (size_t)(to - from) + wcslen(end_tag);

            if (length < ARRAYSIZE(network->eap_config)) {
                memcpy(network->eap_config, from, length * sizeof(WCHAR));
                network->eap_config[length] = L'\0';
                ok = TRUE;
            }
        }
    }
    if (xml != NULL) {
        WlanFreeMemory(xml);
    }
    return ok;
}

/* The network Windows is on. 1: a network the link can join (filled in);
 * 0: Windows is on none (or there is no card to ask); -1: it is on one the link
 * cannot join, and `why` says which kind. */
static int WlanCurrent(WLAN_NETWORK *network, const char **why)
{
    HANDLE client = NULL;
    DWORD negotiated = 0, i;
    PWLAN_INTERFACE_INFO_LIST interfaces = NULL;
    int result = 0;

    memset(network, 0, sizeof(*network));
    *why = "";
    if (WlanOpenHandle(2, NULL, &negotiated, &client) != ERROR_SUCCESS) {
        return 0;
    }
    if (WlanEnumInterfaces(client, NULL, &interfaces) != ERROR_SUCCESS) {
        goto done;
    }
    for (i = 0; i < interfaces->dwNumberOfItems && result == 0; i++) {
        const WLAN_INTERFACE_INFO *info = &interfaces->InterfaceInfo[i];
        WLAN_CONNECTION_ATTRIBUTES *now = NULL;
        DWORD size = 0;
        const DOT11_SSID *ssid;
        DOT11_AUTH_ALGORITHM auth;

        if (info->isState != wlan_interface_state_connected ||
            WlanQueryInterface(client, &info->InterfaceGuid,
                               wlan_intf_opcode_current_connection, NULL, &size,
                               (PVOID *)&now, NULL) != ERROR_SUCCESS ||
            now == NULL) {
            continue;
        }
        ssid = &now->wlanAssociationAttributes.dot11Ssid;
        if (ssid->uSSIDLength == 0 || ssid->uSSIDLength > 32) {
            WlanFreeMemory(now);
            continue;
        }
        memcpy(network->ssid, ssid->ucSSID, ssid->uSSIDLength);
        network->ssid_length = ssid->uSSIDLength;
        network->channel = WlanChannel(client, &info->InterfaceGuid);
        WlanBssChannels(client, &info->InterfaceGuid, ssid, network);
        network->have_mac = WlanAdapterAddress(&info->InterfaceGuid,
                                               network->mac);
        auth = now->wlanSecurityAttributes.dot11AuthAlgorithm;
        if (!now->wlanSecurityAttributes.bSecurityEnabled &&
            auth == DOT11_AUTH_ALGO_80211_OPEN) {
            result = 1;
        } else if (auth == DOT11_AUTH_ALGO_RSNA_PSK ||
                   auth == DOT11_AUTH_ALGO_WPA3_SAE) {
            /* A WPA3 network that also takes WPA2 is joined with WPA2. */
            network->secured = TRUE;
            if (WlanKey(client, &info->InterfaceGuid, now->strProfileName,
                        network)) {
                result = 1;
            } else {
                *why = "key-unreadable";
                result = -1;
            }
        } else if (auth == DOT11_AUTH_ALGO_RSNA ||
                   auth == DOT11_AUTH_ALGO_WPA3 ||
                   auth == DOT11_AUTH_ALGO_WPA3_ENT) {
            /* A user name and password; a WPA3 network that also takes WPA2
             * is joined with WPA2. */
            if (WlanEapConfig(client, &info->InterfaceGuid,
                              now->strProfileName, network)) {
                network->secured = network->enterprise = TRUE;
                result = 1;
            } else {
                *why = "enterprise";
                result = -1;
            }
        } else {
            *why = "old-security";
            result = -1;
        }
        WlanFreeMemory(now);
    }
done:
    if (interfaces != NULL) {
        WlanFreeMemory(interfaces);
    }
    WlanCloseHandle(client, NULL);
    return result;
}
