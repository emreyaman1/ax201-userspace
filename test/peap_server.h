/*
 * A made-up login server for the tests: PEAP with MSCHAPv2 inside, over a real
 * TLS tunnel (Windows' own) with a certificate made for the test, whose key is
 * kept under a test name and deleted at the end. The includer has peap.h and a
 * function Expect(ok, what).
 */
#pragma once

#pragma comment(lib, "advapi32.lib")

#define KEY_NAME L"axdrop-peap-test"
#define FRAGMENT 250                /* small, so that both ends must split */

static PCCERT_CONTEXT g_certificate;
static HCRYPTPROV g_provider;

static BOOL MakeCertificate(void)
{
    static char usage_id[] = "1.3.6.1.5.5.7.3.1";
    static char sha256[] = "1.2.840.113549.1.1.11";
    LPSTR usages[1] = { usage_id };
    CERT_ENHKEY_USAGE usage = { 1, usages };
    CERT_EXTENSION extension = { szOID_ENHANCED_KEY_USAGE, FALSE, { 0, NULL } };
    CERT_EXTENSIONS extensions = { 1, &extension };
    CRYPT_KEY_PROV_INFO info = { 0 };
    CRYPT_ALGORITHM_IDENTIFIER signature = { 0 };
    CERT_NAME_BLOB name = { 0, NULL };
    static BYTE name_bytes[128], usage_bytes[128];
    HCRYPTKEY key = 0;
    HCRYPTPROV gone = 0;

    CryptAcquireContextW(&gone, KEY_NAME, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES,
                         CRYPT_DELETEKEYSET);
    if (!CryptAcquireContextW(&g_provider, KEY_NAME, MS_ENH_RSA_AES_PROV_W,
                              PROV_RSA_AES, CRYPT_NEWKEYSET) ||
        !CryptGenKey(g_provider, AT_KEYEXCHANGE, 2048u << 16, &key)) {
        return FALSE;
    }
    CryptDestroyKey(key);
    name.pbData = name_bytes;
    name.cbData = sizeof(name_bytes);
    extension.Value.pbData = usage_bytes;
    extension.Value.cbData = sizeof(usage_bytes);
    if (!CertStrToNameW(X509_ASN_ENCODING, L"CN=login.test", CERT_X500_NAME_STR,
                        NULL, name.pbData, &name.cbData, NULL) ||
        !CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &usage,
                           extension.Value.pbData, &extension.Value.cbData)) {
        return FALSE;
    }
    info.pwszContainerName = KEY_NAME;
    info.pwszProvName = MS_ENH_RSA_AES_PROV_W;
    info.dwProvType = PROV_RSA_AES;
    info.dwKeySpec = AT_KEYEXCHANGE;
    signature.pszObjId = sha256;
    g_certificate = CertCreateSelfSignCertificate(
        g_provider, &name, 0, &info, &signature, NULL, NULL, &extensions);
    return g_certificate != NULL;
}

static void DropCertificate(void)
{
    HCRYPTPROV gone = 0;

    if (g_certificate != NULL) {
        CertFreeCertificateContext(g_certificate);
    }
    if (g_provider != 0) {
        CryptReleaseContext(g_provider, 0);
        CryptAcquireContextW(&gone, KEY_NAME, MS_ENH_RSA_AES_PROV_W,
                             PROV_RSA_AES, CRYPT_DELETEKEYSET);
    }
}

/* ---- the made-up server -------------------------------------------------- */

enum { SERVER_HONEST, SERVER_WRONG_PROOF, SERVER_SKIPS, SERVER_NO_RESULT };

typedef struct {
    int manner;
    PEAP_LOGIN account;             /* what it has on file */
    CredHandle credentials;
    CtxtHandle context;
    BOOL have_context, established;
    UCHAR in[PEAP_IN];
    ULONG in_length;
    UCHAR out[PEAP_OUT];
    ULONG out_length, out_at;
    UCHAR id;
    int stage;                      /* inside the tunnel */
    UCHAR challenge[16];
    UCHAR msk[64];
    BOOL result_success;
} SERVER;

static BOOL ServerStart(SERVER *s, int manner, const PEAP_LOGIN *account)
{
    SCHANNEL_CRED settings;
    TimeStamp expiry;
    int i;

    memset(s, 0, sizeof(*s));
    s->manner = manner;
    s->account = *account;
    for (i = 0; i < 16; i++) {
        s->challenge[i] = (UCHAR)(17 * i + 3);
    }
    memset(&settings, 0, sizeof(settings));
    settings.dwVersion = SCHANNEL_CRED_VERSION;
    settings.cCreds = 1;
    settings.paCred = &g_certificate;
    settings.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
    return AcquireCredentialsHandleW(NULL, UNISP_NAME_W, SECPKG_CRED_INBOUND,
                                     NULL, &settings, NULL, NULL,
                                     &s->credentials, &expiry) == SEC_E_OK;
}

static void ServerStop(SERVER *s)
{
    if (s->have_context) {
        DeleteSecurityContext(&s->context);
    }
    FreeCredentialsHandle(&s->credentials);
}

static void ServerHandshake(SERVER *s)
{
    SecBuffer in[2], out[1];
    SecBufferDesc in_list, out_list;
    DWORD got = 0;
    TimeStamp expiry;
    SECURITY_STATUS status;

    in[0].BufferType = SECBUFFER_TOKEN;
    in[0].pvBuffer = s->in;
    in[0].cbBuffer = s->in_length;
    in[1].BufferType = SECBUFFER_EMPTY;
    in[1].pvBuffer = NULL;
    in[1].cbBuffer = 0;
    in_list.ulVersion = out_list.ulVersion = SECBUFFER_VERSION;
    in_list.cBuffers = 2;
    in_list.pBuffers = in;
    out[0].BufferType = SECBUFFER_TOKEN;
    out[0].pvBuffer = NULL;
    out[0].cbBuffer = 0;
    out_list.cBuffers = 1;
    out_list.pBuffers = out;
    status = AcceptSecurityContext(
        &s->credentials, s->have_context ? &s->context : NULL, &in_list,
        ASC_REQ_STREAM | ASC_REQ_CONFIDENTIALITY | ASC_REQ_ALLOCATE_MEMORY |
            ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT,
        0, s->have_context ? NULL : &s->context, &out_list, &got, &expiry);
    Expect(status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED,
           "the server's side of the tunnel advances");
    if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) {
        s->have_context = TRUE;
    }
    if (out[0].pvBuffer != NULL) {
        memcpy(s->out + s->out_length, out[0].pvBuffer, out[0].cbBuffer);
        s->out_length += out[0].cbBuffer;
        FreeContextBuffer(out[0].pvBuffer);
    }
    s->in_length = 0;
    if (status == SEC_E_OK) {
        SecPkgContext_EapKeyBlock block;

        s->established = TRUE;
        if (QueryContextAttributesW(&s->context, SECPKG_ATTR_EAP_KEY_BLOCK,
                                    &block) == SEC_E_OK) {
            memcpy(s->msk, block.rgbKeys, 64);
        }
    }
}

static void ServerSeal(SERVER *s, const UCHAR *clear, ULONG length)
{
    SecPkgContext_StreamSizes sizes;
    UCHAR record[2048];
    SecBuffer b[4];
    SecBufferDesc list;

    QueryContextAttributesW(&s->context, SECPKG_ATTR_STREAM_SIZES, &sizes);
    memcpy(record + sizes.cbHeader, clear, length);
    b[0].BufferType = SECBUFFER_STREAM_HEADER;
    b[0].pvBuffer = record;
    b[0].cbBuffer = sizes.cbHeader;
    b[1].BufferType = SECBUFFER_DATA;
    b[1].pvBuffer = record + sizes.cbHeader;
    b[1].cbBuffer = length;
    b[2].BufferType = SECBUFFER_STREAM_TRAILER;
    b[2].pvBuffer = record + sizes.cbHeader + length;
    b[2].cbBuffer = sizes.cbTrailer;
    b[3].BufferType = SECBUFFER_EMPTY;
    b[3].pvBuffer = NULL;
    b[3].cbBuffer = 0;
    list.ulVersion = SECBUFFER_VERSION;
    list.cBuffers = 4;
    list.pBuffers = b;
    Expect(EncryptMessage(&s->context, 0, &list, 0) == SEC_E_OK,
           "the server can seal a message");
    memcpy(s->out, record, b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer);
    s->out_length = b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer;
}

static BOOL ServerOpen(SERVER *s, UCHAR *clear, ULONG *length)
{
    SecBuffer b[4];
    SecBufferDesc list;
    int i;

    b[0].BufferType = SECBUFFER_DATA;
    b[0].pvBuffer = s->in;
    b[0].cbBuffer = s->in_length;
    for (i = 1; i < 4; i++) {
        b[i].BufferType = SECBUFFER_EMPTY;
        b[i].pvBuffer = NULL;
        b[i].cbBuffer = 0;
    }
    list.ulVersion = SECBUFFER_VERSION;
    list.cBuffers = 4;
    list.pBuffers = b;
    s->in_length = 0;
    if (DecryptMessage(&s->context, &list, 0, NULL) != SEC_E_OK) {
        return FALSE;
    }
    for (i = 0; i < 4; i++) {
        if (b[i].BufferType == SECBUFFER_DATA) {
            memcpy(clear, b[i].pvBuffer, b[i].cbBuffer);
            *length = b[i].cbBuffer;
            return TRUE;
        }
    }
    return FALSE;
}

/* The next request: the next piece of what waits to be sent. */
static ULONG ServerSend(SERVER *s, UCHAR *packet, UCHAR flags)
{
    ULONG take = s->out_length - s->out_at;

    if (take > FRAGMENT) {
        take = FRAGMENT;
        flags |= PEAP_MORE;
    }
    packet[0] = EAP_REQUEST;
    packet[1] = ++s->id;
    packet[2] = (UCHAR)((6 + take) >> 8);
    packet[3] = (UCHAR)(6 + take);
    packet[4] = EAP_TYPE_PEAP;
    packet[5] = flags;
    memcpy(packet + 6, s->out + s->out_at, take);
    s->out_at += take;
    if (s->out_at == s->out_length) {
        s->out_at = s->out_length = 0;
    }
    return 6 + take;
}

static ULONG ServerFinal(SERVER *s, UCHAR *packet, UCHAR code)
{
    packet[0] = code;
    packet[1] = s->id;
    packet[2] = 0;
    packet[3] = 4;
    return 4;
}

/* Reacts to what came through the tunnel. */
static ULONG ServerInner(SERVER *s, const UCHAR *m, ULONG length, UCHAR *packet)
{
    UCHAR clear[512], hash8[8], expected[24];
    char proof[43];
    ULONG n;

    switch (s->stage) {
    case 0:                                             /* the identity */
        Expect(m[0] == EAP_TYPE_IDENTITY &&
                   length == 1 + strlen(s->account.user) &&
                   memcmp(m + 1, s->account.user, length - 1) == 0,
               "the name goes through the tunnel");
        clear[0] = EAP_TYPE_MSCHAPV2;
        clear[1] = 1;
        clear[2] = 9;
        clear[3] = 0;
        clear[4] = 4 + 1 + 16 + 4;
        clear[5] = 16;
        memcpy(clear + 6, s->challenge, 16);
        memcpy(clear + 22, "test", 4);
        ServerSeal(s, clear, 26);
        break;
    case 1:                                             /* the password */
        Expect(length >= 55 && m[0] == EAP_TYPE_MSCHAPV2 && m[1] == 2,
               "a challenge is answered");
        PeapNtResponse(&s->account, s->challenge, m + 6, hash8, expected);
        if (memcmp(m + 30, expected, 24) != 0) {
            static const UCHAR refused[] = { EAP_TYPE_MSCHAPV2, 4, 9, 0, 9,
                                             'E', '=', '6', '9' };

            ServerSeal(s, refused, sizeof(refused));
            break;
        }
        PeapAuthenticator(s->account.hash, expected, hash8, proof);
        if (s->manner == SERVER_WRONG_PROOF) {
            proof[5] = proof[5] == '0' ? '1' : '0';
        }
        clear[0] = EAP_TYPE_MSCHAPV2;
        clear[1] = 3;
        clear[2] = 9;
        n = 4 + 42 + 5;
        clear[3] = 0;
        clear[4] = (UCHAR)n;
        memcpy(clear + 5, proof, 42);
        memcpy(clear + 47, " M=OK", 5);
        ServerSeal(s, clear, 52);
        break;
    case 2: {                                           /* accepted */
        static const UCHAR result[] = { EAP_REQUEST, 77, 0, 11, EAP_TYPE_TLV,
                                        0x80, 0x03, 0x00, 0x02, 0x00, 0x01 };

        Expect(length == 2 && m[0] == EAP_TYPE_MSCHAPV2 && m[1] == 3,
               "the server's proof is acknowledged");
        if (s->manner == SERVER_NO_RESULT) {
            return ServerFinal(s, packet, EAP_SUCCESS);
        }
        ServerSeal(s, result, sizeof(result));
        break;
    }
    default:
        s->result_success = length == 11 && m[4] == EAP_TYPE_TLV && m[10] == 1;
        return ServerFinal(s, packet, s->result_success ? EAP_SUCCESS
                                                        : EAP_FAILURE);
    }
    s->stage++;
    return ServerSend(s, packet, 0);
}

/* One response from the station; the next request into `packet`, 0 when the
 * server has nothing more to say. */
static ULONG ServerStep(SERVER *s, const UCHAR *response, ULONG length,
                        UCHAR *packet)
{
    UCHAR clear[2048];
    ULONG n = 0, header;
    UCHAR flags;

    if (length >= 5 && response[4] == EAP_TYPE_IDENTITY) {
        if (s->manner == SERVER_SKIPS) {
            return ServerFinal(s, packet, EAP_SUCCESS);
        }
        return ServerSend(s, packet, PEAP_START);
    }
    if (length < 6 || response[0] != EAP_RESPONSE ||
        response[4] != EAP_TYPE_PEAP) {
        Expect(FALSE, "a PEAP response was expected");
        return 0;
    }
    flags = response[5];
    header = (flags & PEAP_LENGTH) ? 10 : 6;
    memcpy(s->in + s->in_length, response + header, length - header);
    s->in_length += length - header;
    if (flags & PEAP_MORE) {
        packet[0] = EAP_REQUEST;                        /* acknowledge */
        packet[1] = ++s->id;
        packet[2] = 0;
        packet[3] = 6;
        packet[4] = EAP_TYPE_PEAP;
        packet[5] = 0;
        return 6;
    }
    if (s->in_length == 0) {
        if (s->out_length > 0) {                        /* next fragment */
            return ServerSend(s, packet, 0);
        }
        Expect(s->established, "an empty answer closes the handshake");
        clear[0] = EAP_TYPE_IDENTITY;
        ServerSeal(s, clear, 1);
        return ServerSend(s, packet, 0);
    }
    if (!s->established) {
        ServerHandshake(s);
        return ServerSend(s, packet, 0);
    }
    if (!ServerOpen(s, clear, &n)) {
        Expect(FALSE, "the station's message opens");
        return 0;
    }
    return ServerInner(s, clear, n, packet);
}

/* A login as the dialog would have made it. */
static void Account(PEAP_LOGIN *login, const char *user, const WCHAR *password)
{
    memset(login, 0, sizeof(*login));
    strcpy_s(login->user, sizeof(login->user), user);
    PeapPasswordHash(password, login->hash);
}
