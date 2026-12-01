/*
 * Can this PC give a program memory the Wi-Fi chip could use? The chip needs
 * physically contiguous blocks whose physical address we know. This asks
 * Windows for locked 2 MiB blocks (AWE), maps one and gives them back.
 * No driver, no hardware access. Messages are Turkish in ASCII.
 *
 * With MEM_EXTENDED_PARAMETER_NONPAGED_LARGE the page count is in 2 MiB
 * blocks, and each array entry is the frame number of a block's first 4 KiB
 * page (as measured by winawdl's probes/awe_probe.c). Microsoft documents the
 * allocation but not the mapping, so the likely ways are tried in turn.
 */
#include <windows.h>
#include <stdio.h>

#define BLOCKS       8
#define BLOCK_BYTES  (2u * 1024 * 1024)
#define BLOCK_PAGES  (BLOCK_BYTES / 4096)

static BOOL EnableLockMemory(void)
{
    HANDLE token;
    TOKEN_PRIVILEGES privileges;
    BOOL ok;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES,
                          &token)) {
        return FALSE;
    }
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    ok = LookupPrivilegeValueW(NULL, L"SeLockMemoryPrivilege",
                               &privileges.Privileges[0].Luid) &&
         AdjustTokenPrivileges(token, FALSE, &privileges, 0, NULL, NULL) &&
         GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

static void *Reserve(int kind)
{
    MEM_ADDRESS_REQUIREMENTS aligned = { 0 };
    MEM_EXTENDED_PARAMETER params[2] = { 0 };
    ULONG count = 1;
    ULONG type = MEM_RESERVE | MEM_PHYSICAL;

    aligned.Alignment = BLOCK_BYTES;
    params[0].Type = MemExtendedParameterAddressRequirements;
    params[0].Pointer = &aligned;
    if (kind == 1) {
        params[1].Type = MemExtendedParameterAttributeFlags;
        params[1].ULong64 = MEM_EXTENDED_PARAMETER_NONPAGED_LARGE;
        count = 2;
    } else if (kind == 2) {
        type |= MEM_LARGE_PAGES;
    }
    return VirtualAlloc2(NULL, NULL, BLOCK_BYTES, type, PAGE_READWRITE,
                         params, count);
}

/* A successful map call may cover less than the block, so touching can fault. */
static BOOL WriteAndReadBack(volatile ULONG *view)
{
    BOOL good = TRUE;
    ULONG i;

    __try {
        for (i = 0; i < BLOCK_BYTES / 4; i++) {
            view[i] = i ^ 0xa5a5a5a5;
        }
        for (i = 0; i < BLOCK_BYTES / 4; i++) {
            good = good && view[i] == (i ^ 0xa5a5a5a5);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        good = FALSE;
    }
    return good;
}

static BOOL MapAndCheck(ULONG_PTR frame)
{
    static ULONG_PTR every_page[BLOCK_PAGES];
    ULONG_PTR whole = frame;
    ULONG_PTR i;
    int kind, form;

    for (i = 0; i < BLOCK_PAGES; i++) {
        every_page[i] = frame + i;
    }
    for (kind = 0; kind < 3; kind++) {
        for (form = 0; form < 2; form++) {
            ULONG_PTR entries = form == 0 ? 1 : BLOCK_PAGES;
            void *view = Reserve(kind);
            BOOL good = FALSE;

            if (view == NULL) {
                printf("  yontem %d/%d: adres ayrilamadi, hata %lu\n", kind,
                       form, GetLastError());
                continue;
            }
            if (MapUserPhysicalPages(view, entries,
                                     form == 0 ? &whole : every_page)) {
                good = WriteAndReadBack((volatile ULONG *)view);
                MapUserPhysicalPages(view, entries, NULL);
                printf("  yontem %d/%d: eslendi, okuma %s\n", kind, form,
                       good ? "dogru" : "HATALI");
            } else {
                printf("  yontem %d/%d: eslenemedi, hata %lu\n", kind, form,
                       GetLastError());
            }
            VirtualFree(view, 0, MEM_RELEASE);
            if (good) {
                return TRUE;
            }
        }
    }
    return FALSE;
}

int main(void)
{
    static ULONG_PTR frames[BLOCKS];
    MEM_EXTENDED_PARAMETER large = { 0 };
    ULONG_PTR count = BLOCKS;
    ULONG_PTR i;
    int aligned = 0, below4g = 0;
    BOOL mapped = FALSE;

    if (!EnableLockMemory()) {
        printf("Bellek kilitleme hakki (SeLockMemoryPrivilege) YOK.\n");
        printf("SONUC: HAK EKSIK\n");
        return 2;
    }
    printf("Bellek kilitleme hakki var.\n");

    large.Type = MemExtendedParameterAttributeFlags;
    large.ULong64 = MEM_EXTENDED_PARAMETER_NONPAGED_LARGE;
    if (!AllocateUserPhysicalPages2(GetCurrentProcess(), &count, frames,
                                    &large, 1)) {
        printf("Bloklar alinamadi, hata %lu\n", GetLastError());
        printf("SONUC: BASARISIZ\n");
        return 1;
    }
    for (i = 0; i < count; i++) {
        aligned += (frames[i] % BLOCK_PAGES) == 0;
        below4g += (frames[i] + BLOCK_PAGES) <= 0x100000;
        printf("  blok %llu fiziksel adres 0x%llx\n", (unsigned long long)i,
               (unsigned long long)frames[i] * 4096);
    }
    printf("%llu/%d blok alindi, %d tanesi 2 MB hizali, %d tanesi 4 GB "
           "altinda\n", (unsigned long long)count, BLOCKS, aligned, below4g);
    if (count > 0) {
        mapped = MapAndCheck(frames[0]);
        FreeUserPhysicalPages(GetCurrentProcess(), &count, frames);
    }
    /* fwboot needs one block. */
    if (count >= 1 && aligned >= 1 && mapped) {
        printf("SONUC: BASARILI\n");
        return 0;
    }
    printf("SONUC: BASARISIZ\n");
    return 1;
}
