/*
 * The command sequence for listening. Included by fwboot.c after the command
 * functions. Follows iwx_init_hw, iwx_auth and iwx_run (monitor mode) of the
 * OpenBSD iwx driver.
 */
#pragma once

/* Commands that answer with a status word. */
static BOOL SendChecked(const BOOT *boot, const char *name, UCHAR opcode,
                        const void *payload, USHORT length, ULONG ok)
{
    ULONG status;

    if (!SendCommand(boot, name, GROUP_LONG, opcode, payload, length)) {
        return FALSE;
    }
    if (g_rx.response_length < 4) {
        printf("%s: durum cevabi yok.\n", name);
        return FALSE;
    }
    status = FwLe32(g_rx.response);
    if ((status & 0xff) != ok) {
        printf("%s: durum 0x%08lx\n", name, status);
        return FALSE;
    }
    return TRUE;
}

/* Settings the firmware expects once, before any interface is added. */
static BOOL ConfigureDevice(const BOOT *boot, const FW_IMAGE *fw)
{
    ULONG words[15] = { 0 };
    ULONG tx = (fw->phy_config >> 16) & 0xf;
    ULONG rx = (fw->phy_config >> 20) & 0xf;

    if (g_radio.tx_antennas != 0) {
        tx &= g_radio.tx_antennas;
    }
    if (g_radio.rx_antennas != 0) {
        rx &= g_radio.rx_antennas;
    }
    g_radio.rx_antennas = rx;

    words[0] = tx;
    if (!SendCommand(boot, "TX_ANT_CONFIGURATION", GROUP_LONG, 0x98, words,
                     4)) {
        return FALSE;
    }
    words[0] = 3;               /* Bluetooth coexistence: Wi-Fi */
    words[1] = 0;
    if (!SendCommand(boot, "BT_CONFIG", GROUP_LONG, 0x9b, words, 8)) {
        return FALSE;
    }
    words[0] = 0;
    words[1] = 500;             /* crystal latency of this integrated card */
    if (!SendCommand(boot, "SOC_CONFIGURATION", GROUP_SYSTEM, 0x01, words,
                     8)) {
        return FALSE;
    }
    if (FwHasCapability(fw, CAPA_DQA_SUPPORT)) {
        words[0] = 0;           /* the command queue is queue 0 */
        if (!SendCommand(boot, "DQA_ENABLE", GROUP_DATA_PATH, 0x00, words,
                         4)) {
            return FALSE;
        }
    }
    if (FwHasCapability(fw, CAPA_CT_KILL_BY_FW)) {
        memset(words, 0, sizeof(words));
        if (!SendCommand(boot, "TEMP_REPORTING_THRESHOLDS", GROUP_PHY_OPS,
                         0x04, words, 20)) {
            return FALSE;
        }
    }
    if (g_radio.lar && FwHasCapability(fw, CAPA_LAR_SUPPORT)) {
        /* Regulatory domain "ZZ" (world): the most restrictive default. */
        ULONG source = (FwHasApi(fw, API_WIFI_MCC_UPDATE) ||
                        FwHasCapability(fw, CAPA_LAR_MULTI_MCC)) ? 0x10 : 0;

        memset(words, 0, sizeof(words));
        words[0] = 0x5a5a | (source << 16);
        if (!SendCommand(boot, "MCC_UPDATE", GROUP_LONG, 0xc8, words, 28)) {
            return FALSE;
        }
    }
    if (FwHasApi(fw, API_REDUCED_SCAN_CONFIG)) {
        int version = FwCommandVersion(fw, GROUP_LONG, 0x0c);

        words[0] = (version < 0 || version < 5) ? (0xffu << 16) : 0;
        words[1] = tx;
        words[2] = rx;
        if (!SendCommand(boot, "SCAN_CFG", GROUP_LONG, 0x0c, words, 12)) {
            return FALSE;
        }
    }
    memset(words, 0, sizeof(words));
    return SendCommand(boot, "BEACON_FILTERING", GROUP_LONG, 0xd2, words, 60);
}

/* Tunes the radio ("PHY context" 0) to the channel, 20 MHz wide. */
static BOOL SendChannel(const BOOT *boot, const FW_IMAGE *fw, ULONG action,
                        ULONG chains)
{
    ULONG words[8] = { 0 };
    ULONG chain_info = (g_radio.rx_antennas << 1) | (chains << 10) |
                       (chains << 12);
    BOOL rlc = FwCommandVersion(fw, GROUP_DATA_PATH, 0x08) == 2;
    USHORT length;

    words[0] = 0;               /* id 0, color 0 */
    words[1] = action;
    if (FwHasCapability(fw, CAPA_ULTRA_HB_CHANNELS)) {
        words[2] = (ULONG)g_channel;
        words[3] = g_channel > 14 ? 0 : 1;  /* band; 20 MHz, position 0 */
        words[5] = rlc ? 0 : chain_info;
        length = 32;
    } else {
        words[2] = (g_channel > 14 ? 0 : 1) | ((ULONG)g_channel << 8);
        words[4] = rlc ? 0 : chain_info;
        length = 28;
    }
    if (!SendCommand(boot, "PHY_CONTEXT", GROUP_LONG, 0x08, words, length)) {
        return FALSE;
    }
    if (rlc) {
        ULONG config[8] = { 0 };

        config[1] = chain_info;
        return SendCommandVersion(boot, "RLC_CONFIG", GROUP_DATA_PATH, 0x08, 2,
                                  config, sizeof(config));
    }
    return TRUE;
}

/* Adds the interface, or changes it (for instance its address). */
static BOOL SendMacContext(const BOOT *boot, ULONG action)
{
    MAC_CONTEXT mac;

    memset(&mac, 0, sizeof(mac));
    mac.action = action;
    mac.mac_type = g_mode->mac_type;
    memcpy(mac.node_address, g_own_address, 6);
    memset(mac.bssid, 0xff, 6);
    mac.filter_flags = g_mode->filter;
    if (g_mode->station_like) {
        static const UCHAR awdl_cell[6] = { 0x00, 0x25, 0x00, 0xff, 0x94,
                                            0x73 };
        int i;

        memcpy(mac.bssid, awdl_cell, 6);
        mac.cck_rates = 0x0f;   /* answer at 1, 2, 5.5 or 11 Mbit/s */
        mac.ofdm_rates = 0x15;  /* or at 6, 12 or 24 */
        for (i = 0; i < 4; i++) {
            mac.ac[i].cw_min = 15;
            mac.ac[i].cw_max = 1023;
            mac.ac[i].aifsn = 3;
            mac.ac[i].fifos = (UCHAR)(1 << i);
        }
    }
    if (g_mode->mac_type == 4) {        /* ad-hoc */
        mac.data[3] = 100;              /* beacon interval */
        mac.data[4] = 0xffffffff / 100; /* its reciprocal */
    } else {
        mac.data[4] = 100;      /* beacon interval */
        mac.data[6] = 100;      /* DTIM interval */
        mac.data[8] = 10;       /* listen interval */
    }
    return SendCommand(boot, "MAC_CONTEXT", GROUP_LONG, 0x28, &mac,
                       sizeof(mac));
}

/* A "listener" interface on that channel, with the station the firmware wants
 * for it. */
static BOOL StartListening(const BOOT *boot, const FW_IMAGE *fw)
{
    ADD_STATION station;
    ULONG binding[7] = { 0 };
    int version = FwCommandVersion(fw, GROUP_LONG, 0x08);

    if (version != 3 && version != 4) {
        printf("Beklenmeyen PHY_CONTEXT surumu: %d\n", version);
        return FALSE;
    }
    if (!SendChannel(boot, fw, CTXT_ADD, 1) ||
        !SendMacContext(boot, CTXT_ADD)) {
        return FALSE;
    }

    binding[1] = CTXT_ADD;
    binding[2] = 0;             /* our interface */
    binding[3] = 0xffffffff;
    binding[4] = 0xffffffff;
    if (!SendChecked(boot, "BINDING", 0x2b, binding, sizeof(binding), 0)) {
        return FALSE;
    }

    memset(&station, 0, sizeof(station));
    station.sta_id = MONITOR_STA_ID;
    station.station_type = 1;   /* general purpose */
    station.station_flags_mask = (3u << 26) | (3u << 28);
    if (!SendChecked(boot, "ADD_STA", 0x18, &station, sizeof(station), 1)) {
        return FALSE;
    }

    /* Use both receive chains from now on. */
    return SendChannel(boot, fw, CTXT_MODIFY,
                       (g_radio.rx_antennas & (g_radio.rx_antennas - 1)) ? 2
                                                                         : 1);
}
