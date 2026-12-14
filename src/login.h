/*
 * The kept login of a network that asks for a user name and a password: asked
 * for with Windows' credential dialog, and kept as the name and the password's
 * NT hash (all MSCHAPv2 needs), encrypted for this Windows user (DPAPI). The
 * file is %USERPROFILE%\.axdrop\login-<hash of the network's name>.bin, not
 * under AppData, which packaged programs see redirected.
 *
 * Also reads the roots the saved Wi-Fi profile trusts for the login server.
 */
#pragma once

#include <wincred.h>

#pragma comment(lib, "credui.lib")
#pragma comment(lib, "advapi32.lib")

static int LoginHexValue(WCHAR c)
{
    if (c >= L'0' && c <= L'9') {
        return c - L'0';
    }
    c |= 0x20;
    return c >= L'a' && c <= L'f' ? c - L'a' + 10 : -1;
}

/* The <TrustedRootCA> fingerprints of the profile's login settings. FALSE:
 * the settings ask for a login we cannot do (only PEAP with MSCHAPv2). */
static BOOL LoginProfile(const WCHAR *config, PEAP_TRUST *trust)
{
    const WCHAR *at = config;

    memset(trust, 0, sizeof(*trust));
    if (wcsstr(config, L"MsPeapConnectionProperties") == NULL ||
        wcsstr(config, L"MsChapV2ConnectionProperties") == NULL) {
        return FALSE;
    }
    while (trust->count < PEAP_ROOTS &&
           (at = wcsstr(at, L"<TrustedRootCA>")) != NULL) {
        int digits = 0;

        at += wcslen(L"<TrustedRootCA>");
        for (; *at != L'\0' && *at != L'<' && digits < 40; at++) {
            int v = LoginHexValue(*at);

            if (v >= 0) {
                UCHAR *byte = &trust->thumbprint[trust->count][digits / 2];

                *byte = (UCHAR)((*byte << 4) | v);
                digits++;
            }
        }
        if (digits == 40) {
            trust->count++;
        }
    }
    return TRUE;
}

static BOOL LoginPath(const UCHAR *ssid, ULONG ssid_length, WCHAR *path,
                      size_t size, BOOL make_folder)
{
    UCHAR hash[32];
    WCHAR home[MAX_PATH];

    if (GetEnvironmentVariableW(L"USERPROFILE", home, MAX_PATH) == 0 ||
        !PeapHash(BCRYPT_SHA256_ALGORITHM, ssid, ssid_length, NULL, 0, NULL, 0,
                  hash, sizeof(hash)) ||
        swprintf_s(path, size, L"%s\\.axdrop", home) < 0) {
        return FALSE;
    }
    if (make_folder && !CreateDirectoryW(path, NULL) &&
        GetLastError() != ERROR_ALREADY_EXISTS) {
        return FALSE;
    }
    return swprintf_s(path, size,
                      L"%s\\.axdrop\\login-%02x%02x%02x%02x%02x%02x.bin", home,
                      hash[0], hash[1], hash[2], hash[3], hash[4],
                      hash[5]) > 0;
}

static BOOL LoginSave(const UCHAR *ssid, ULONG ssid_length,
                      const PEAP_LOGIN *login)
{
    WCHAR path[MAX_PATH + 40];
    DATA_BLOB in, out = { 0, NULL };
    HANDLE file;
    DWORD put = 0;
    BOOL ok = FALSE;

    if (!LoginPath(ssid, ssid_length, path, ARRAYSIZE(path), TRUE)) {
        return FALSE;
    }
    in.pbData = (BYTE *)login;
    in.cbData = sizeof(*login);
    if (!CryptProtectData(&in, NULL, NULL, NULL, NULL,
                          CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return FALSE;
    }
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file != INVALID_HANDLE_VALUE) {
        ok = WriteFile(file, out.pbData, out.cbData, &put, NULL) &&
             put == out.cbData;
        CloseHandle(file);
    }
    LocalFree(out.pbData);
    return ok;
}

static BOOL LoginLoad(const UCHAR *ssid, ULONG ssid_length, PEAP_LOGIN *login)
{
    WCHAR path[MAX_PATH + 40];
    UCHAR sealed[2048];
    DATA_BLOB in, out = { 0, NULL };
    HANDLE file;
    DWORD got = 0;
    BOOL ok = FALSE;

    if (!LoginPath(ssid, ssid_length, path, ARRAYSIZE(path), FALSE)) {
        return FALSE;
    }
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return FALSE;
    }
    if (!ReadFile(file, sealed, sizeof(sealed), &got, NULL)) {
        got = 0;
    }
    CloseHandle(file);
    in.pbData = sealed;
    in.cbData = got;
    if (got > 0 &&
        CryptUnprotectData(&in, NULL, NULL, NULL, NULL,
                           CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        if (out.cbData == sizeof(*login)) {
            memcpy(login, out.pbData, sizeof(*login));
            login->user[sizeof(login->user) - 1] = '\0';
            ok = login->user[0] != '\0';
        }
        SecureZeroMemory(out.pbData, out.cbData);
        LocalFree(out.pbData);
    }
    return ok;
}

static BOOL LoginForget(const UCHAR *ssid, ULONG ssid_length)
{
    WCHAR path[MAX_PATH + 40];

    return LoginPath(ssid, ssid_length, path, ARRAYSIZE(path), FALSE) &&
           DeleteFileW(path);
}

/* Windows' dialog for a user name and password. */
static BOOL LoginAsk(PEAP_LOGIN *login, HWND parent)
{
    CREDUI_INFOW info = { sizeof(info), parent,
                          L"Bu ag kullanici adi ve sifre istiyor. Sifre "
                          L"yalnizca bu bilgisayarda, sifreli saklanir.",
                          L"AXDrop: Wi-Fi girisi", NULL };
    WCHAR user[256], password[256], domain[64];
    DWORD user_size = ARRAYSIZE(user), password_size = ARRAYSIZE(password);
    DWORD domain_size = ARRAYSIZE(domain), size = 0;
    ULONG package = 0;
    void *packed = NULL;
    BOOL ok = FALSE;

    if (CredUIPromptForWindowsCredentialsW(&info, 0, &package, NULL, 0,
                                           &packed, &size, NULL,
                                           CREDUIWIN_GENERIC) !=
        ERROR_SUCCESS) {
        return FALSE;
    }
    if (CredUnPackAuthenticationBufferW(0, packed, size, user, &user_size,
                                        domain, &domain_size, password,
                                        &password_size) &&
        user[0] != L'\0' && password[0] != L'\0') {
        memset(login, 0, sizeof(*login));
        ok = WideCharToMultiByte(CP_UTF8, 0, user, -1, login->user,
                                 sizeof(login->user), NULL, NULL) > 0 &&
             PeapPasswordHash(password, login->hash);
    }
    SecureZeroMemory(password, sizeof(password));
    SecureZeroMemory(packed, size);
    CoTaskMemFree(packed);
    return ok;
}
