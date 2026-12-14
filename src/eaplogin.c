/*
 * The login for the network Windows is on, when that network asks for a user
 * name and a password (login.h).
 *
 *   eaplogin          ask for the login in Windows' dialog and keep it
 *   eaplogin forget   delete the kept login
 *
 * Nothing is printed that names the network or the user.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <objbase.h>
#include "wpa.h"
#include "wlan.h"
#include "peap.h"
#include "login.h"

#pragma comment(lib, "ole32.lib")

int main(int argc, char **argv)
{
    static WLAN_NETWORK network;
    static PEAP_LOGIN login;
    PEAP_TRUST trust;
    const char *why = "";
    const UCHAR *ssid;
    int result = 1;

    if (WlanCurrent(&network, &why) != 1 || !network.enterprise) {
        printf("Windows kullanici adi/sifre isteyen bir Wi-Fi agina bagli "
               "degil (%s).\n", *why != '\0' ? why : "baska tur ag");
        return 2;
    }
    ssid = (const UCHAR *)network.ssid;
    if (argc > 1 && strcmp(argv[1], "forget") == 0) {
        printf(LoginForget(ssid, network.ssid_length)
                   ? "Kayitli giris silindi.\n" : "Kayitli giris yok.\n");
        return 0;
    }
    if (!LoginProfile(network.eap_config, &trust)) {
        printf("Bu agin giris yontemi desteklenmiyor (yalniz PEAP).\n");
        return 3;
    }
    printf("Giris penceresi aciliyor: bu agin kullanici adini ve sifresini "
           "oraya yazin (buraya degil).\n");
    if (!LoginAsk(&login, GetForegroundWindow())) {
        printf("Giris alinmadi (pencere kapatildi ya da bos birakildi).\n");
    } else if (!LoginSave(ssid, network.ssid_length, &login)) {
        printf("Giris kaydedilemedi.\n");
    } else {
        printf("Giris kaydedildi (bu Windows kullanicisina ozel, "
               "sifreli).\n");
        result = 0;
    }
    SecureZeroMemory(&login, sizeof(login));
    return result;
}
