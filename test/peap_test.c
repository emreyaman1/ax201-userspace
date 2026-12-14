/*
 * The user-name-and-password login (src/peap.h) against a made-up login server:
 * the MSCHAPv2 numbers of RFC 2759, then whole PEAP logins over a real TLS
 * tunnel (Windows' own, both ends) with a certificate made for the test. The
 * certificate's key is kept under a test name and deleted at the end.
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "peap.h"

static int g_checks, g_failed;

static void Expect(BOOL ok, const char *what)
{
    g_checks++;
    if (!ok) {
        g_failed++;
        printf("FAIL: %s\n", what);
    }
}

#include "peap_server.h"

/* ---- the tests ----------------------------------------------------------- */

static void Pinned(PEAP_TRUST *trust)
{
    DWORD size = 20;

    memset(trust, 0, sizeof(*trust));
    CertGetCertificateContextProperty(g_certificate, CERT_SHA1_HASH_PROP_ID,
                                      trust->thumbprint[0], &size);
    trust->count = 1;
}

/* Runs one login to its end; returns the last step of the station. */
static int Login(PEAP *p, SERVER *s, const PEAP_LOGIN *login,
                 const PEAP_TRUST *trust, int *exchanges)
{
    static UCHAR request[2048], response[PEAP_PACKET], again[PEAP_PACKET];
    ULONG length = 5, got = 0, repeated = 0;
    int round, step = PEAP_NONE;

    PeapStart(p, login, trust);
    request[0] = EAP_REQUEST;
    request[1] = s->id = 1;
    request[2] = 0;
    request[3] = 5;
    request[4] = EAP_TYPE_IDENTITY;
    for (round = 0; round < 80 && length > 0; round++) {
        step = PeapFeed(p, request, length, response, &got);
        if (step != PEAP_SEND) {
            break;
        }
        if (round == 3) {                       /* a lost answer is repeated */
            Expect(PeapFeed(p, request, length, again, &repeated) ==
                       PEAP_SEND && repeated == got &&
                       memcmp(again, response, got) == 0,
                   "a repeated question gets the same answer");
        }
        length = ServerStep(s, response, got, request);
    }
    if (exchanges != NULL) {
        *exchanges = round;
    }
    return step;
}

static void TestNumbers(void)
{
    /* RFC 2759, section 9.2. */
    static const UCHAR auth[16] = { 0x5B, 0x5D, 0x7C, 0x7D, 0x7B, 0x3F, 0x2F,
                                    0x3E, 0x3C, 0x2C, 0x60, 0x21, 0x32, 0x26,
                                    0x26, 0x28 };
    static const UCHAR peer[16] = { 0x21, 0x40, 0x23, 0x24, 0x25, 0x5E, 0x26,
                                    0x2A, 0x28, 0x29, 0x5F, 0x2B, 0x3A, 0x33,
                                    0x7C, 0x7E };
    static const UCHAR hash[16] = { 0x44, 0xEB, 0xBA, 0x8D, 0x53, 0x12, 0xB8,
                                    0xD6, 0x11, 0x47, 0x44, 0x11, 0xF5, 0x69,
                                    0x89, 0xAE };
    static const UCHAR response[24] = { 0x82, 0x30, 0x9E, 0xCD, 0x8D, 0x70,
                                        0x8B, 0x5E, 0xA0, 0x8F, 0xAA, 0x39,
                                        0x81, 0xCD, 0x83, 0x54, 0x42, 0x33,
                                        0x11, 0x4A, 0x3D, 0x85, 0xD6, 0xDF };
    PEAP_LOGIN login;
    UCHAR challenge[8], got[24];
    char proof[43];

    Account(&login, "User", L"clientPass");
    Expect(memcmp(login.hash, hash, 16) == 0, "RFC 2759: the password hash");
    Expect(PeapNtResponse(&login, auth, peer, challenge, got) &&
               memcmp(got, response, 24) == 0,
           "RFC 2759: the response to the challenge");
    Expect(PeapAuthenticator(login.hash, got, challenge, proof) &&
               strcmp(proof,
                      "S=407A5589115FD0D6209F510FE9C04566932CDA56") == 0,
           "RFC 2759: the server's proof");
    Account(&login, "SCHOOL\\User", L"clientPass");
    Expect(PeapNtResponse(&login, auth, peer, challenge, got) &&
               memcmp(got, response, 24) == 0,
           "a domain in front of the name is left out of the challenge");
}

static void TestLogins(void)
{
    static PEAP p;
    static SERVER s;
    static char long_name[200];
    PEAP_LOGIN account, wrong;
    PEAP_TRUST trust, other;
    int exchanges = 0;

    Account(&account, "student@school.test", L"correct horse battery");
    Pinned(&trust);

    Expect(ServerStart(&s, SERVER_HONEST, &account), "the server starts");
    Expect(Login(&p, &s, &account, &trust, &exchanges) == PEAP_DONE,
           "a right password logs in");
    if (p.why != NULL) {
        printf("  (%s, 0x%08lx)\n", p.why, p.status);
    }
    Expect(s.result_success, "the result is confirmed to the server");
    Expect(p.have_msk && memcmp(p.msk, s.msk, 64) == 0,
           "both ends hold the same master key");
    Expect(exchanges > 8, "the certificate came in fragments");
    ServerStop(&s);

    memset(long_name, 'n', sizeof(long_name) - 1);
    Account(&wrong, long_name, L"p");
    Expect(ServerStart(&s, SERVER_HONEST, &wrong), "the server starts");
    Expect(Login(&p, &s, &wrong, &trust, NULL) == PEAP_DONE,
           "a long name logs in");
    ServerStop(&s);

    Account(&wrong, "student@school.test", L"wrong one");
    Expect(ServerStart(&s, SERVER_HONEST, &account), "the server starts");
    Expect(Login(&p, &s, &wrong, &trust, NULL) == PEAP_FAILED &&
               p.why != NULL && strcmp(p.why, "wrong password") == 0,
           "a wrong password is said to be wrong");
    ServerStop(&s);

    other = trust;
    other.thumbprint[0][0] ^= 1;
    Expect(ServerStart(&s, SERVER_HONEST, &account), "the server starts");
    Expect(Login(&p, &s, &account, &other, NULL) == PEAP_FAILED &&
               p.why != NULL &&
               strcmp(p.why, "server certificate not trusted") == 0,
           "a server under another root gets no password");
    Expect(s.stage == 0, "nothing went into its tunnel");
    ServerStop(&s);

    memset(&other, 0, sizeof(other));
    Expect(ServerStart(&s, SERVER_HONEST, &account), "the server starts");
    Expect(Login(&p, &s, &account, &other, NULL) == PEAP_FAILED,
           "with no root named, one Windows does not trust is refused");
    ServerStop(&s);

    Expect(ServerStart(&s, SERVER_WRONG_PROOF, &account), "the server starts");
    Expect(Login(&p, &s, &account, &trust, NULL) == PEAP_FAILED,
           "a server that cannot prove it knows the password is left");
    ServerStop(&s);

    Expect(ServerStart(&s, SERVER_SKIPS, &account), "the server starts");
    Expect(Login(&p, &s, &account, &trust, NULL) == PEAP_FAILED,
           "success without a login is not believed");
    ServerStop(&s);

    Expect(ServerStart(&s, SERVER_NO_RESULT, &account), "the server starts");
    Expect(Login(&p, &s, &account, &trust, NULL) == PEAP_DONE,
           "a server without a result exchange still logs in");
    ServerStop(&s);
    PeapEnd(&p);
}

int main(void)
{
    TestNumbers();
    if (!MakeCertificate()) {
        printf("FAIL: no test certificate (0x%08lx)\n", GetLastError());
        g_failed++;
    } else {
        TestLogins();
    }
    DropCertificate();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
