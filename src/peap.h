/*
 * The login of a network that asks for a user name and a password, as a station
 * does it: EAP with PEAP version 0 and MSCHAPv2 inside (common at universities
 * and offices). Windows' TLS (SChannel) makes the tunnel; this code carries it
 * in EAP packets, checks the server's certificate against the root the saved
 * profile trusts, and answers the password challenge. The login ends with the
 * master key both sides derived; its first half is the access point's pairwise
 * master key.
 *
 * Why not Windows' own EAP engine: its service answers only Windows' own
 * services, not even an administrator's program.
 *
 * Nothing here prints a name, a password or a key.
 */
#pragma once

#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <bcrypt.h>
#include <wincrypt.h>
#include <security.h>
#include <schannel.h>

#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

#define EAP_REQUEST   1
#define EAP_RESPONSE  2
#define EAP_SUCCESS   3
#define EAP_FAILURE   4

#define EAP_TYPE_IDENTITY     1
#define EAP_TYPE_NOTIFICATION 2
#define EAP_TYPE_NAK          3
#define EAP_TYPE_PEAP         25
#define EAP_TYPE_MSCHAPV2     26
#define EAP_TYPE_TLV          33

#define PEAP_LENGTH   0x80       /* a total length follows */
#define PEAP_MORE     0x40       /* more fragments follow */
#define PEAP_START    0x20

#define PEAP_PACKET   1300       /* the largest EAP packet we send */
#define PEAP_IN       24576      /* one reassembled TLS flight from the server */
#define PEAP_OUT      8192
#define PEAP_ROOTS    4

/* What PeapFeed asks for. */
enum { PEAP_NONE, PEAP_SEND, PEAP_DONE, PEAP_FAILED };

typedef struct {
    char user[256];             /* as typed: name@school or DOMAIN\name */
    UCHAR hash[16];             /* MD4 of the password: all MSCHAPv2 needs */
} PEAP_LOGIN;

typedef struct {
    UCHAR thumbprint[PEAP_ROOTS][20];   /* SHA-1 of the trusted roots */
    int count;                          /* 0: whatever Windows trusts */
} PEAP_TRUST;

typedef struct {
    PEAP_LOGIN login;
    PEAP_TRUST trust;
    CredHandle credentials;
    CtxtHandle context;
    BOOL have_credentials, have_context;
    BOOL tls_done;              /* the tunnel is up and the server checked */
    BOOL proved;                /* the server showed it knows the password */
    BOOL accepted;              /* the result exchange said success */
    UCHAR peer_challenge[16], nt_response[24], challenge_hash[8];
    UCHAR in[PEAP_IN];
    ULONG in_length;
    UCHAR out[PEAP_OUT];        /* TLS bytes still to be sent */
    ULONG out_length, out_at;
    UCHAR last[PEAP_PACKET];    /* the last answer, for a repeated question */
    ULONG last_length;
    int last_id, last_type;     /* -1: none */
    UCHAR msk[64];
    BOOL have_msk;
    const char *why;            /* of PEAP_FAILED */
    long status;                /* SChannel's word on it */
} PEAP;

/* ---- MSCHAPv2 (RFC 2759) ------------------------------------------------- */

static BOOL PeapHash(LPCWSTR algorithm, const UCHAR *a, ULONG a_length,
                     const UCHAR *b, ULONG b_length, const UCHAR *c,
                     ULONG c_length, UCHAR *out, ULONG out_length)
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    BOOL ok;

    if (BCryptOpenAlgorithmProvider(&alg, algorithm, NULL, 0) != 0) {
        return FALSE;
    }
    ok = BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0) == 0 &&
         (a_length == 0 ||
          BCryptHashData(hash, (PUCHAR)a, a_length, 0) == 0) &&
         (b_length == 0 ||
          BCryptHashData(hash, (PUCHAR)b, b_length, 0) == 0) &&
         (c_length == 0 ||
          BCryptHashData(hash, (PUCHAR)c, c_length, 0) == 0) &&
         BCryptFinishHash(hash, out, out_length, 0) == 0;
    if (hash != NULL) {
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

/* The NT password hash: MD4 of the password in UTF-16. */
static BOOL PeapPasswordHash(const WCHAR *password, UCHAR hash[16])
{
    return PeapHash(BCRYPT_MD4_ALGORITHM, (const UCHAR *)password,
                    (ULONG)(wcslen(password) * sizeof(WCHAR)), NULL, 0, NULL, 0,
                    hash, 16);
}

/* One DES block with a 7-byte key, spread over 8 bytes as DES wants it. */
static BOOL PeapDes(const UCHAR key7[7], const UCHAR clear[8], UCHAR out[8])
{
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_KEY_HANDLE key = NULL;
    UCHAR key8[8];
    ULONG got = 0;
    int i;
    BOOL ok;

    key8[0] = key7[0];
    for (i = 1; i < 7; i++) {
        key8[i] = (UCHAR)((key7[i - 1] << (8 - i)) | (key7[i] >> i));
    }
    key8[7] = (UCHAR)(key7[6] << 1);
    for (i = 0; i < 8; i++) {                   /* odd parity */
        UCHAR v = key8[i] & 0xfe, ones = v;

        ones ^= ones >> 4;
        ones ^= ones >> 2;
        ones ^= ones >> 1;
        key8[i] = (UCHAR)(v | ((ones & 1) ^ 1));
    }
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_DES_ALGORITHM, NULL, 0) != 0) {
        return FALSE;
    }
    ok = BCryptSetProperty(alg, BCRYPT_CHAINING_MODE,
                           (PUCHAR)BCRYPT_CHAIN_MODE_ECB,
                           sizeof(BCRYPT_CHAIN_MODE_ECB), 0) == 0 &&
         BCryptGenerateSymmetricKey(alg, &key, NULL, 0, key8, 8, 0) == 0 &&
         BCryptEncrypt(key, (PUCHAR)clear, 8, NULL, NULL, 0, out, 8, &got,
                       0) == 0 && got == 8;
    if (key != NULL) {
        BCryptDestroyKey(key);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    SecureZeroMemory(key8, sizeof(key8));
    return ok;
}

/* The name the challenge is computed over: without a DOMAIN\ in front. */
static const char *PeapBareName(const char *user)
{
    const char *slash = strrchr(user, '\\');

    return slash != NULL ? slash + 1 : user;
}

static BOOL PeapNtResponse(const PEAP_LOGIN *login, const UCHAR auth[16],
                           const UCHAR peer[16], UCHAR challenge_hash[8],
                           UCHAR response[24])
{
    const char *name = PeapBareName(login->user);
    UCHAR digest[20], padded[21] = { 0 };
    BOOL ok;

    if (!PeapHash(BCRYPT_SHA1_ALGORITHM, peer, 16, auth, 16,
                  (const UCHAR *)name, (ULONG)strlen(name), digest, 20)) {
        return FALSE;
    }
    memcpy(challenge_hash, digest, 8);
    memcpy(padded, login->hash, 16);
    ok = PeapDes(padded, challenge_hash, response) &&
         PeapDes(padded + 7, challenge_hash, response + 8) &&
         PeapDes(padded + 14, challenge_hash, response + 16);
    SecureZeroMemory(padded, sizeof(padded));
    return ok;
}

/* The server's "S=<40 hex digits>": only one that knows the password's hash
 * can write it. */
static BOOL PeapAuthenticator(const UCHAR hash[16], const UCHAR response[24],
                              const UCHAR challenge_hash[8], char text[43])
{
    static const char magic1[] = "Magic server to client signing constant";
    static const char magic2[] = "Pad to make it do more than one iteration";
    UCHAR twice[16], digest[20];
    int i;

    if (!PeapHash(BCRYPT_MD4_ALGORITHM, hash, 16, NULL, 0, NULL, 0, twice,
                  16) ||
        !PeapHash(BCRYPT_SHA1_ALGORITHM, twice, 16, response, 24,
                  (const UCHAR *)magic1, sizeof(magic1) - 1, digest, 20) ||
        !PeapHash(BCRYPT_SHA1_ALGORITHM, digest, 20, challenge_hash, 8,
                  (const UCHAR *)magic2, sizeof(magic2) - 1, digest, 20)) {
        return FALSE;
    }
    text[0] = 'S';
    text[1] = '=';
    for (i = 0; i < 20; i++) {
        text[2 + 2 * i] = "0123456789ABCDEF"[digest[i] >> 4];
        text[3 + 2 * i] = "0123456789ABCDEF"[digest[i] & 15];
    }
    text[42] = '\0';
    return TRUE;
}

/* ---- the tunnel ---------------------------------------------------------- */

static void PeapEnd(PEAP *p)
{
    if (p->have_context) {
        DeleteSecurityContext(&p->context);
    }
    if (p->have_credentials) {
        FreeCredentialsHandle(&p->credentials);
    }
    SecureZeroMemory(p, sizeof(*p));
    p->last_id = -1;
}

/* `p` must be zeroed, or ended. */
static void PeapStart(PEAP *p, const PEAP_LOGIN *login, const PEAP_TRUST *trust)
{
    PeapEnd(p);
    p->login = *login;
    p->trust = *trust;
}

static int PeapFail(PEAP *p, const char *why, long status)
{
    p->why = why;
    p->status = status;
    return PEAP_FAILED;
}

static BOOL PeapCredentials(PEAP *p)
{
    SCHANNEL_CRED settings;
    TimeStamp expiry;

    memset(&settings, 0, sizeof(settings));
    settings.dwVersion = SCHANNEL_CRED_VERSION;
    settings.grbitEnabledProtocols = SP_PROT_TLS1_2_CLIENT;
    /* We judge the server's certificate ourselves (PeapServerTrusted). */
    settings.dwFlags = SCH_CRED_MANUAL_CRED_VALIDATION |
                       SCH_CRED_NO_DEFAULT_CREDS;
    p->have_credentials =
        AcquireCredentialsHandleW(NULL, UNISP_NAME_W, SECPKG_CRED_OUTBOUND,
                                  NULL, &settings, NULL, NULL, &p->credentials,
                                  &expiry) == SEC_E_OK;
    return p->have_credentials;
}

/* The certificate must chain, with good signatures and dates and for use by a
 * server, to a root the profile trusts. */
static BOOL PeapServerTrusted(PEAP *p)
{
    static char server_auth[] = "1.3.6.1.5.5.7.3.1";
    LPSTR usage[1];
    PCCERT_CONTEXT server = NULL;
    PCCERT_CHAIN_CONTEXT chain = NULL;
    CERT_CHAIN_PARA para;
    DWORD ignored = CERT_TRUST_REVOCATION_STATUS_UNKNOWN |
                    CERT_TRUST_IS_OFFLINE_REVOCATION;
    BOOL trusted = FALSE;

    if (QueryContextAttributesW(&p->context, SECPKG_ATTR_REMOTE_CERT_CONTEXT,
                                &server) != SEC_E_OK || server == NULL) {
        return FALSE;
    }
    usage[0] = server_auth;
    memset(&para, 0, sizeof(para));
    para.cbSize = sizeof(para);
    para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
    para.RequestedUsage.Usage.cUsageIdentifier = 1;
    para.RequestedUsage.Usage.rgpszUsageIdentifier = usage;
    /* No fetching from the internet: there is none before the login. */
    if (CertGetCertificateChain(NULL, server, NULL, server->hCertStore, &para,
                                CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, NULL,
                                &chain) &&
        chain->cChain > 0 && chain->rgpChain[0]->cElement > 0) {
        const CERT_SIMPLE_CHAIN *simple = chain->rgpChain[0];
        PCCERT_CONTEXT root =
            simple->rgpElement[simple->cElement - 1]->pCertContext;
        UCHAR print[20];
        DWORD size = sizeof(print);
        int i;

        if (p->trust.count == 0) {
            trusted = (chain->TrustStatus.dwErrorStatus & ~ignored) == 0;
        } else if (CertGetCertificateContextProperty(
                       root, CERT_SHA1_HASH_PROP_ID, print, &size) &&
                   size == sizeof(print)) {
            /* The root is named by its fingerprint: whether Windows also
             * trusts it in general adds nothing. */
            ignored |= CERT_TRUST_IS_UNTRUSTED_ROOT;
            for (i = 0; i < p->trust.count; i++) {
                if (memcmp(print, p->trust.thumbprint[i], 20) == 0) {
                    trusted = (chain->TrustStatus.dwErrorStatus &
                               ~ignored) == 0;
                }
            }
        }
    }
    if (chain != NULL) {
        CertFreeCertificateChain(chain);
    }
    CertFreeCertificateContext(server);
    return trusted;
}

static BOOL PeapQueue(PEAP *p, const UCHAR *bytes, ULONG length)
{
    if (length > sizeof(p->out) - p->out_length) {
        return FALSE;
    }
    memcpy(p->out + p->out_length, bytes, length);
    p->out_length += length;
    return TRUE;
}

/* Advances the TLS handshake with what has been reassembled in `in` (nothing,
 * the first time). Answers are queued in `out`. */
static BOOL PeapHandshake(PEAP *p)
{
    int round;

    for (round = 0; round < 4; round++) {
        SecBuffer in[2], out[1];
        SecBufferDesc in_list, out_list;
        DWORD flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                      ISC_REQ_CONFIDENTIALITY | ISC_REQ_STREAM |
                      ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_MANUAL_CRED_VALIDATION;
        DWORD got = 0;
        TimeStamp expiry;
        SECURITY_STATUS status;
        ULONG left = 0;

        in[0].BufferType = SECBUFFER_TOKEN;
        in[0].pvBuffer = p->in;
        in[0].cbBuffer = p->in_length;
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
        status = InitializeSecurityContextW(
            &p->credentials, p->have_context ? &p->context : NULL, NULL, flags,
            0, 0, p->have_context ? &in_list : NULL, 0,
            p->have_context ? NULL : &p->context, &out_list, &got, &expiry);
        if (status == SEC_E_OK || status == SEC_I_CONTINUE_NEEDED) {
            p->have_context = TRUE;
        }
        if (out[0].pvBuffer != NULL) {
            BOOL queued = PeapQueue(p, (const UCHAR *)out[0].pvBuffer,
                                    out[0].cbBuffer);

            FreeContextBuffer(out[0].pvBuffer);
            if (!queued) {
                return FALSE;
            }
        }
        if (status == SEC_I_INCOMPLETE_CREDENTIALS) {
            continue;           /* it would take a certificate; we have none */
        }
        if (in[1].BufferType == SECBUFFER_EXTRA && in[1].cbBuffer > 0 &&
            in[1].cbBuffer <= p->in_length) {
            left = in[1].cbBuffer;
            memmove(p->in, p->in + p->in_length - left, left);
        }
        p->in_length = left;
        p->status = status;
        if (status == SEC_E_OK) {
            p->tls_done = TRUE;
            return TRUE;
        }
        if (status != SEC_I_CONTINUE_NEEDED) {
            return FALSE;
        }
        if (left == 0) {
            return TRUE;
        }
    }
    return TRUE;
}

/* Decrypts what is in `in` into `clear`. */
static BOOL PeapDecrypt(PEAP *p, UCHAR *clear, ULONG size, ULONG *length)
{
    *length = 0;
    while (p->in_length > 0) {
        SecBuffer b[4];
        SecBufferDesc list;
        SECURITY_STATUS status;
        ULONG extra = 0;
        int i;

        b[0].BufferType = SECBUFFER_DATA;
        b[0].pvBuffer = p->in;
        b[0].cbBuffer = p->in_length;
        for (i = 1; i < 4; i++) {
            b[i].BufferType = SECBUFFER_EMPTY;
            b[i].pvBuffer = NULL;
            b[i].cbBuffer = 0;
        }
        list.ulVersion = SECBUFFER_VERSION;
        list.cBuffers = 4;
        list.pBuffers = b;
        status = DecryptMessage(&p->context, &list, 0, NULL);
        p->status = status;
        if (status != SEC_E_OK) {
            return FALSE;
        }
        for (i = 0; i < 4; i++) {
            if (b[i].BufferType == SECBUFFER_DATA) {
                if (b[i].cbBuffer > size - *length) {
                    return FALSE;
                }
                memcpy(clear + *length, b[i].pvBuffer, b[i].cbBuffer);
                *length += b[i].cbBuffer;
            }
        }
        for (i = 0; i < 4; i++) {
            if (b[i].BufferType == SECBUFFER_EXTRA) {
                extra = b[i].cbBuffer;
                memmove(p->in, b[i].pvBuffer, extra);
            }
        }
        p->in_length = extra;
    }
    return TRUE;
}

static BOOL PeapEncrypt(PEAP *p, const UCHAR *clear, ULONG length)
{
    SecPkgContext_StreamSizes sizes;
    UCHAR record[2048];
    SecBuffer b[4];
    SecBufferDesc list;

    if (QueryContextAttributesW(&p->context, SECPKG_ATTR_STREAM_SIZES,
                                &sizes) != SEC_E_OK ||
        sizes.cbHeader + length + sizes.cbTrailer > sizeof(record)) {
        return FALSE;
    }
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
    if (EncryptMessage(&p->context, 0, &list, 0) != SEC_E_OK) {
        return FALSE;
    }
    return PeapQueue(p, record, b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer);
}

/* The keys both ends of the tunnel derive for EAP. */
static BOOL PeapKeys(PEAP *p)
{
    SecPkgContext_EapKeyBlock block;

    if (QueryContextAttributesW(&p->context, SECPKG_ATTR_EAP_KEY_BLOCK,
                                &block) != SEC_E_OK) {
        return FALSE;
    }
    memcpy(p->msk, block.rgbKeys, sizeof(p->msk));
    SecureZeroMemory(&block, sizeof(block));
    p->have_msk = TRUE;
    return TRUE;
}

/* ---- inside the tunnel --------------------------------------------------- */

/* The password challenge and what follows it. `m` starts at the type byte. */
static int PeapMschap(PEAP *p, const UCHAR *m, ULONG length)
{
    UCHAR answer[320];
    ULONG name, n;

    if (length < 2) {
        return PeapFail(p, "protocol", 0);
    }
    answer[0] = EAP_TYPE_MSCHAPV2;
    if (m[1] == 1) {                                    /* challenge */
        if (length < 6 + 16 || m[5] != 16 ||
            BCryptGenRandom(NULL, p->peer_challenge, 16,
                            BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
            !PeapNtResponse(&p->login, m + 6, p->peer_challenge,
                            p->challenge_hash, p->nt_response)) {
            return PeapFail(p, "protocol", 0);
        }
        name = (ULONG)strlen(p->login.user);
        n = 4 + 1 + 49 + name;                          /* MS-CHAPv2 length */
        answer[1] = 2;
        answer[2] = m[2];
        answer[3] = (UCHAR)(n >> 8);
        answer[4] = (UCHAR)n;
        answer[5] = 49;
        memcpy(answer + 6, p->peer_challenge, 16);
        memset(answer + 22, 0, 8);
        memcpy(answer + 30, p->nt_response, 24);
        answer[54] = 0;
        memcpy(answer + 55, p->login.user, name);
        return PeapEncrypt(p, answer, 55 + name) ? PEAP_SEND
                                                 : PeapFail(p, "protocol", 0);
    }
    if (m[1] == 3) {                                    /* success */
        char expected[43];
        ULONG at;

        if (!PeapAuthenticator(p->login.hash, p->nt_response,
                               p->challenge_hash, expected)) {
            return PeapFail(p, "protocol", 0);
        }
        for (at = 5; at + 42 <= length && !p->proved; at++) {
            p->proved = _strnicmp((const char *)m + at, expected, 42) == 0;
        }
        if (!p->proved) {
            return PeapFail(p, "the server does not know the password", 0);
        }
        answer[1] = 3;
        return PeapEncrypt(p, answer, 2) ? PEAP_SEND
                                         : PeapFail(p, "protocol", 0);
    }
    if (m[1] == 4) {                                    /* failure */
        return PeapFail(p, "wrong password", 0);
    }
    return PeapFail(p, "protocol", 0);
}

/* The "result" exchange that closes the tunnel. `m` is a whole EAP packet. */
static int PeapResult(PEAP *p, const UCHAR *m, ULONG length)
{
    UCHAR answer[11] = { EAP_RESPONSE, 0, 0, 11, EAP_TYPE_TLV,
                         0x80, 0x03, 0x00, 0x02, 0x00, 0x02 };
    ULONG at = 5;
    int result = 0;

    while (at + 4 <= length) {
        ULONG type = ((ULONG)(m[at] & 0x3f) << 8) | m[at + 1];
        ULONG n = ((ULONG)m[at + 2] << 8) | m[at + 3];

        if (at + 4 + n > length) {
            break;
        }
        if (type == 3 && n == 2) {
            result = (m[at + 4] << 8) | m[at + 5];
        }
        at += 4 + n;
    }
    /* Success counts only after the server has proved itself. */
    p->accepted = result == 1 && p->proved;
    answer[1] = m[1];
    answer[10] = p->accepted ? 1 : 2;
    return PeapEncrypt(p, answer, sizeof(answer)) ? PEAP_SEND
                                                  : PeapFail(p, "protocol", 0);
}

/* What came through the tunnel. */
static int PeapInner(PEAP *p)
{
    UCHAR clear[2048];
    ULONG length = 0, n;
    UCHAR answer[260];

    if (!PeapDecrypt(p, clear, sizeof(clear), &length)) {
        return PeapFail(p, "the tunnel failed", p->status);
    }
    if (length == 0) {
        return PEAP_NONE;
    }
    /* Version 0 leaves the EAP header off, except around the result. */
    if (length >= 5 && clear[0] == EAP_REQUEST &&
        (ULONG)((clear[2] << 8) | clear[3]) == length &&
        clear[4] == EAP_TYPE_TLV) {
        return PeapResult(p, clear, length);
    }
    switch (clear[0]) {
    case EAP_TYPE_IDENTITY:
        n = (ULONG)strlen(p->login.user);
        answer[0] = EAP_TYPE_IDENTITY;
        memcpy(answer + 1, p->login.user, n);
        return PeapEncrypt(p, answer, 1 + n) ? PEAP_SEND
                                             : PeapFail(p, "protocol", 0);
    case EAP_TYPE_MSCHAPV2:
        return PeapMschap(p, clear, length);
    default:                            /* ask for MSCHAPv2 instead */
        answer[0] = EAP_TYPE_NAK;
        answer[1] = EAP_TYPE_MSCHAPV2;
        return PeapEncrypt(p, answer, 2) ? PEAP_SEND
                                         : PeapFail(p, "protocol", 0);
    }
}

/* ---- the EAP packets ----------------------------------------------------- */

/* The next PEAP response: the next piece of `out`, or an empty one (an
 * acknowledgement). */
static ULONG PeapResponse(PEAP *p, UCHAR id, UCHAR *packet)
{
    ULONG left = p->out_length - p->out_at, at = 6, take;
    UCHAR flags = 0;

    take = left;
    if (take > PEAP_PACKET - 10) {
        take = PEAP_PACKET - 10;
        flags |= PEAP_MORE;
        if (p->out_at == 0) {
            flags |= PEAP_LENGTH;
            packet[6] = (UCHAR)(p->out_length >> 24);
            packet[7] = (UCHAR)(p->out_length >> 16);
            packet[8] = (UCHAR)(p->out_length >> 8);
            packet[9] = (UCHAR)p->out_length;
            at = 10;
        }
    }
    packet[0] = EAP_RESPONSE;
    packet[1] = id;
    packet[2] = (UCHAR)((at + take) >> 8);
    packet[3] = (UCHAR)(at + take);
    packet[4] = EAP_TYPE_PEAP;
    packet[5] = flags;                          /* version 0 */
    memcpy(packet + at, p->out + p->out_at, take);
    p->out_at += take;
    if (p->out_at == p->out_length) {
        p->out_at = p->out_length = 0;
    }
    return at + take;
}

static int PeapPeapPacket(PEAP *p, const UCHAR *packet, ULONG length,
                          UCHAR *out, ULONG *out_length)
{
    UCHAR id = packet[1], flags;
    const UCHAR *data;
    ULONG size;

    if (length < 6) {
        return PeapFail(p, "protocol", 0);
    }
    flags = packet[5];
    data = packet + 6;
    size = length - 6;
    if (flags & PEAP_LENGTH) {
        if (size < 4) {
            return PeapFail(p, "protocol", 0);
        }
        data += 4;
        size -= 4;
    }
    if (flags & PEAP_START) {
        if (p->have_context) {          /* the server starts over */
            PEAP_LOGIN login = p->login;
            PEAP_TRUST trust = p->trust;

            PeapStart(p, &login, &trust);
            SecureZeroMemory(&login, sizeof(login));
        }
        if (!PeapCredentials(p) || !PeapHandshake(p)) {
            return PeapFail(p, "the tunnel could not start", p->status);
        }
    } else if (size == 0 && p->out_length > 0) {
        /* The server took a fragment of ours: the next one. */
    } else {
        if (!p->have_context || size > sizeof(p->in) - p->in_length) {
            return PeapFail(p, "protocol", 0);
        }
        memcpy(p->in + p->in_length, data, size);
        p->in_length += size;
        if (flags & PEAP_MORE) {
            /* Acknowledge and wait for the rest. */
        } else if (!p->tls_done) {
            if (!PeapHandshake(p)) {
                return PeapFail(p, "the tunnel failed", p->status);
            }
            if (p->tls_done) {
                if (!PeapServerTrusted(p)) {
                    return PeapFail(p, "server certificate not trusted", 0);
                }
                if (!PeapKeys(p)) {
                    return PeapFail(p, "the tunnel gave no keys", 0);
                }
                /* Data may already have followed the handshake. */
                if (p->in_length > 0 && PeapInner(p) == PEAP_FAILED) {
                    return PEAP_FAILED;
                }
            }
        } else if (PeapInner(p) == PEAP_FAILED) {
            return PEAP_FAILED;
        }
    }
    *out_length = PeapResponse(p, id, out);
    return PEAP_SEND;
}

/* One EAP packet from the access point. `out` (PEAP_PACKET bytes) receives the
 * answer; *out_length is 0 when there is none. */
static int PeapFeed(PEAP *p, const UCHAR *packet, ULONG length, UCHAR *out,
                    ULONG *out_length)
{
    ULONG total, n;
    int step = PEAP_SEND;

    *out_length = 0;
    if (length < 4) {
        return PEAP_NONE;
    }
    total = (ULONG)((packet[2] << 8) | packet[3]);
    if (total < 4 || total > length) {
        return PEAP_NONE;
    }
    if (packet[0] == EAP_SUCCESS) {
        /* Only a login we saw through counts. */
        if (p->accepted || (p->proved && p->have_msk)) {
            return PEAP_DONE;
        }
        return PeapFail(p, "the access point skipped the login", 0);
    }
    if (packet[0] == EAP_FAILURE) {
        return PeapFail(p, p->why != NULL ? p->why : "login refused", 0);
    }
    if (packet[0] != EAP_REQUEST || total < 5) {
        return PEAP_NONE;
    }
    if (p->last_id == packet[1] && p->last_type == packet[4] &&
        p->last_length > 0 &&
        !(total >= 6 && packet[4] == EAP_TYPE_PEAP && (packet[5] & PEAP_START) &&
          p->tls_done)) {
        memcpy(out, p->last, p->last_length);   /* asked again */
        *out_length = p->last_length;
        return PEAP_SEND;
    }
    switch (packet[4]) {
    case EAP_TYPE_IDENTITY:
        n = (ULONG)strlen(p->login.user);
        out[0] = EAP_RESPONSE;
        out[1] = packet[1];
        out[2] = 0;
        out[3] = 0;
        out[4] = EAP_TYPE_IDENTITY;
        memcpy(out + 5, p->login.user, n);
        out[2] = (UCHAR)((5 + n) >> 8);
        out[3] = (UCHAR)(5 + n);
        *out_length = 5 + n;
        break;
    case EAP_TYPE_PEAP:
        step = PeapPeapPacket(p, packet, total, out, out_length);
        break;
    case EAP_TYPE_NOTIFICATION:
        out[0] = EAP_RESPONSE;
        out[1] = packet[1];
        out[2] = 0;
        out[3] = 5;
        out[4] = EAP_TYPE_NOTIFICATION;
        *out_length = 5;
        break;
    default:                                    /* offer PEAP instead */
        out[0] = EAP_RESPONSE;
        out[1] = packet[1];
        out[2] = 0;
        out[3] = 6;
        out[4] = EAP_TYPE_NAK;
        out[5] = EAP_TYPE_PEAP;
        *out_length = 6;
        break;
    }
    if (step == PEAP_SEND && *out_length > 0) {
        memcpy(p->last, out, *out_length);
        p->last_length = *out_length;
        p->last_id = packet[1];
        p->last_type = packet[4];
    }
    return step;
}
