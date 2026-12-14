/*
 * fwboot: loads Intel's firmware into an AX201 (QuZ + HR) from user mode,
 * waits for its ALIVE message, exchanges the first commands with it and stops
 * the chip again.
 *
 * The boot sequence, structure layouts and register names follow the OpenBSD
 * iwx driver (sys/dev/pci/if_iwx.c, if_iwxreg.h):
 * Copyright (c) 2014, 2016 genua gmbh, 2014 Fixup Software Ltd.,
 * 2017-2020 Stefan Sperling, 2007-2010 Damien Bergamini (ISC license), and
 * 2017-2019 Intel (dual BSD/GPLv2). Full notices: THIRD_PARTY_NOTICES.md.
 *
 * usage: fwboot <firmware file> [--dry | --memory | --install <command...>]
 *   --dry builds everything in ordinary memory and touches no hardware.
 *   --memory does the same with the real locked memory (needs the privilege).
 *   --serve-install <channel> <seconds> <command...>: like --install, then
 *   serves the card over a named pipe for that long (0 = until Ctrl-C).
 *   --install secures the memory first, then runs the command that binds the
 *   axprobe driver to the card, then boots.
 *
 * Messages are Turkish in ASCII.
 */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include "axprobe.h"
#include "fw.h"
#include "radio.h"

/* ---- registers -------------------------------------------------------- */
#define CSR_INT_COALESCING        0x004
#define CSR_INT                   0x008
#define CSR_FH_INT_STATUS         0x010
#define CSR_GIO_REG               0x03c
#define CSR_CTXT_INFO_BA          0x040
#define CSR_UCODE_DRV_GP1_CLR     0x05c
#define CSR_MBOX_SET              0x088
#define CSR_MAC_SHADOW_REG_CTRL   0x0a8
#define CSR_GIO_CHICKEN_BITS      0x100
#define CSR_DBG_HPET_MEM          0x240
#define CSR_DBG_LINK_PWR_MGMT     0x250
#define HBUS_PRPH_WADDR           0x444
#define HBUS_PRPH_RADDR           0x448
#define HBUS_PRPH_WDAT            0x44c
#define HBUS_PRPH_RDAT            0x450
#define HBUS_TARG_WRPTR           0x460   /* queue << 16 | next free slot */
#define RFH_Q0_FRBDCB_WIDX_TRG    0x1c80

#define IF_CONFIG_HAP_WAKE_L1A    0x00080000
#define IF_CONFIG_NIC_READY       0x00400000
#define IF_CONFIG_PREPARE         0x08000000
#define MBOX_OS_ALIVE             0x20
#define GP_MAC_CLOCK_READY        0x00000001
#define GP_INIT_DONE              0x00000004
#define GP_MAC_ACCESS_REQ         0x00000008
#define GP_GOING_TO_SLEEP         0x00000010
#define GP_HW_RF_KILL_SW          0x08000000
#define RESET_SW_RESET            0x00000080
#define INT_ALIVE                 (1u << 0)
#define INT_SW_ERR                (1u << 25)
#define INT_HW_ERR                (1u << 29)

/* Registers inside the chip ("periphery"), reached through HBUS_PRPH_*. */
#define PRPH_HPM_DEBUG            0xa03440
#define PRPH_PERSISTENCE_BIT      (1u << 12)
#define PRPH_WPROT_22000          0xa04d00
#define PRPH_WFPM_ACCESS          (1u << 12)
#define PRPH_HPM_HIPM_GEN_CFG     0xa03458
#define HIPM_PG_EN                (1u << 0)
#define HIPM_SLP_EN               (1u << 1)
#define HIPM_FORCE_ACTIVE         (1u << 10)
#define PRPH_HPM_UMAC_LTR         0xa03480
#define PRPH_HPM_MAC_LTR_CSR      0xa0348c
#define PRPH_UREG_CHICK           0xa05c00
#define UREG_CHICK_MSI_ENABLE     (1u << 24)
#define PRPH_UREG_UCODE_LOAD      0xa05c40
#define PRPH_UREG_CPU_INIT_RUN    0xa05c44

#define HW_REV_TYPE_QUZ           0x354
#define RF_TYPE_HR2               0x10a

/* ---- structures the chip reads ---------------------------------------- */
#define MAX_DRAM_ENTRY            64
#define RX_RING_COUNT             512
#define RX_BUFFER_BYTES           4096
#define TX_RING_COUNT             256
#define TFD_BYTES                 256
/* TFD_FORMAT_LONG | log2(512 receive buffers) | 4 KiB receive buffers */
#define CONTEXT_CONTROL_FLAGS     ((1u << 8) | (9u << 4) | (4u << 9))
#define COMMAND_QUEUE_SIZE_CODE   5   /* log2(256) - 3 */
#define RX_FRAME_INVALID          0x55550000
#define RX_FRAME_ALIGN            0x40
#define ALIVE_STATUS_OK           0xcafe

#pragma pack(push, 1)
typedef struct {
    USHORT mac_id, version, size_dwords, reserved;
    ULONG control_flags, control_reserved;
    ULONG64 reserved0;
    ULONG64 rx_free_addr, rx_used_addr, rx_status_addr;
    ULONG64 cmd_queue_addr;
    UCHAR cmd_queue_size, hcmd_reserved[7];
    ULONG reserved1[4];
    ULONG64 core_dump_addr;
    ULONG core_dump_size, core_dump_reserved;
    ULONG64 early_debug_addr;
    ULONG early_debug_size, early_debug_reserved;
    ULONG64 pnvm_addr;
    ULONG pnvm_size, pnvm_reserved;
    ULONG reserved2[16];
    ULONG64 umac_img[MAX_DRAM_ENTRY];
    ULONG64 lmac_img[MAX_DRAM_ENTRY];
    ULONG64 paging_img[MAX_DRAM_ENTRY];
    ULONG reserved3[16];
} CONTEXT_INFO;
#pragma pack(pop)
C_ASSERT(sizeof(CONTEXT_INFO) == 1792);

/* A transmit descriptor lists the pieces of memory making up one command. */
#define TFD_BUFFERS         25
#define FIRST_TB_BYTES      20
#define COMMAND_SLOTS       32
#define COMMAND_SLOT_BYTES  1024

#pragma pack(push, 1)
typedef struct {
    USHORT buffer_count;
    struct {
        USHORT length;
        ULONG64 address;
    } tb[TFD_BUFFERS];
    ULONG pad;
} TFD;

typedef struct {
    UCHAR opcode, group, index, queue;
    USHORT length;
    UCHAR reserved, version;
} COMMAND_HEADER;
#pragma pack(pop)
C_ASSERT(sizeof(TFD) == TFD_BYTES);
C_ASSERT(sizeof(COMMAND_HEADER) == 8);

/* ---- memory the chip can reach ---------------------------------------- */
/* Everything that must be physically contiguous fits in one block. Large
 * blocks can be scarce; the receive buffers need only be contiguous each by
 * itself, so they are made of ordinary 4 KiB pages. */
#define BLOCK_COUNT  1
#define ALLOCATION_TRIES  600   /* a tenth of a second apart */
#define BLOCK_BYTES  (2u * 1024 * 1024)
#define BLOCK_PAGES  (BLOCK_BYTES / 4096)

typedef struct {
    UCHAR *view;
    ULONG64 physical;
} BLOCK;

typedef struct {
    void *view;
    ULONG64 physical;
} DMA;

static BLOCK g_block[BLOCK_COUNT];
static ULONG_PTR g_frame[BLOCK_COUNT];
static ULONG_PTR g_frame_count;
/* RX_RING_COUNT pages for the receive buffers (checked below). */
static ULONG_PTR g_page_frame[512];
static ULONG_PTR g_page_count;
static UCHAR *g_pages_view;
C_ASSERT(RX_RING_COUNT == 512);
static int g_current_block;
static size_t g_used;
static BOOL g_dry;
static HANDLE g_device = INVALID_HANDLE_VALUE;
static BOOL g_io_failed;

static BOOL EnablePrivilege(const WCHAR *name)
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
    ok = LookupPrivilegeValueW(NULL, name, &privileges.Privileges[0].Luid) &&
         AdjustTokenPrivileges(token, FALSE, &privileges, 0, NULL, NULL) &&
         GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

/* A PC that has been up for a day often has no 2 MiB run of free memory left.
 * Windows can then be told to drop its caches, which frees enough pages for one
 * to form; nothing is lost, the caches fill again as they are used. This is
 * what Sysinternals RAMMap's "Empty" menu does (NtSetSystemInformation,
 * SystemMemoryListInformation). The gentle step is tried first: the standby
 * list only, then the programs' working sets and unwritten pages as well. */
static void MakeRoom(BOOL everything)
{
    typedef LONG(WINAPI *SET_INFORMATION)(int, PVOID, ULONG);
    /* empty working sets, write the modified list, drop the standby list */
    static const int commands[] = { 2, 3, 4 };
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    SET_INFORMATION set = ntdll == NULL ? NULL :
        (SET_INFORMATION)(void *)GetProcAddress(ntdll,
                                                "NtSetSystemInformation");
    int i;

    if (set == NULL || !EnablePrivilege(L"SeProfileSingleProcessPrivilege")) {
        return;
    }
    printf("Bos bellek yok: Windows'un onbellegi bosaltiliyor%s\n",
           everything ? " (tumu)" : "");
    for (i = everything ? 0 : 2; i < (int)ARRAYSIZE(commands); i++) {
        int command = commands[i];
        LONG status = set(80, &command, sizeof(command));

        if (status < 0) {
            printf("  onbellek bosaltilamadi: 0x%08lx\n",
                   (unsigned long)status);
        }
    }
}

/* Locked 2 MiB blocks with known physical addresses (see memtest.c). */
static BOOL AllocateBlocks(void)
{
    static ULONG_PTR pages[BLOCK_PAGES];
    MEM_EXTENDED_PARAMETER large = { 0 };
    MEM_ADDRESS_REQUIREMENTS aligned = { 0 };
    MEM_EXTENDED_PARAMETER where = { 0 };
    int b;
    ULONG_PTR i;

    if (g_dry) {
        for (b = 0; b < BLOCK_COUNT; b++) {
            g_block[b].view = (UCHAR *)VirtualAlloc(
                NULL, BLOCK_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            g_block[b].physical = 0x100000000ull + (ULONG64)b * BLOCK_BYTES;
            if (g_block[b].view == NULL) {
                return FALSE;
            }
        }
        return TRUE;
    }
    if (!EnablePrivilege(L"SeLockMemoryPrivilege")) {
        printf("Bellek kilitleme hakki yok.\n");
        return FALSE;
    }
    large.Type = MemExtendedParameterAttributeFlags;
    large.ULong64 = MEM_EXTENDED_PARAMETER_NONPAGED_LARGE;
    /* Free contiguous memory comes and goes, so Windows may hand over fewer
     * blocks than asked, or none for a moment: collect them over a while. */
    for (b = 0; b < ALLOCATION_TRIES && g_frame_count < BLOCK_COUNT; b++) {
        ULONG_PTR count = BLOCK_COUNT - g_frame_count;

        if (AllocateUserPhysicalPages2(GetCurrentProcess(), &count,
                                       g_frame + g_frame_count, &large, 1)) {
            g_frame_count += count;
        }
        if (g_frame_count < BLOCK_COUNT) {
            if (b == 20) {
                MakeRoom(FALSE);
            } else if (b % 200 == 40) {
                MakeRoom(TRUE);
            }
            if (b % 50 == 49) {
                printf("Bos bellek blogu bekleniyor (%d sn)\n", (b + 1) / 10);
            }
            Sleep(100);
        }
    }
    if (g_frame_count != BLOCK_COUNT) {
        printf("Bellek bloklari alinamadi: %llu/%d (son hata %lu)\n",
               (unsigned long long)g_frame_count, BLOCK_COUNT, GetLastError());
        return FALSE;
    }
    if (b > 1) {
        printf("Bellek %d denemede toplandi\n", b);
    }
    aligned.Alignment = BLOCK_BYTES;
    where.Type = MemExtendedParameterAddressRequirements;
    where.Pointer = &aligned;
    for (b = 0; b < BLOCK_COUNT; b++) {
        g_block[b].view = (UCHAR *)VirtualAlloc2(
            NULL, NULL, BLOCK_BYTES, MEM_RESERVE | MEM_PHYSICAL,
            PAGE_READWRITE, &where, 1);
        for (i = 0; i < BLOCK_PAGES; i++) {
            pages[i] = g_frame[b] + i;
        }
        if (g_block[b].view == NULL ||
            !MapUserPhysicalPages(g_block[b].view, BLOCK_PAGES, pages)) {
            printf("Bellek blogu eslenemedi, hata %lu\n", GetLastError());
            return FALSE;
        }
        g_block[b].physical = (ULONG64)g_frame[b] * 4096;
        memset(g_block[b].view, 0, BLOCK_BYTES);
    }
    return TRUE;
}

/* One ordinary locked page per receive buffer, mapped side by side. */
static BOOL AllocateReceivePages(void)
{
    ULONG_PTR i;

    if (g_dry) {
        g_pages_view = (UCHAR *)VirtualAlloc(
            NULL, (size_t)RX_RING_COUNT * RX_BUFFER_BYTES,
            MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        for (i = 0; i < RX_RING_COUNT; i++) {
            g_page_frame[i] = 0x200000 + 3 * i;
        }
        return g_pages_view != NULL;
    }
    g_page_count = RX_RING_COUNT;
    if (!AllocateUserPhysicalPages(GetCurrentProcess(), &g_page_count,
                                   g_page_frame) ||
        g_page_count != RX_RING_COUNT) {
        printf("Alim sayfalari alinamadi, hata %lu\n", GetLastError());
        return FALSE;
    }
    g_pages_view = (UCHAR *)VirtualAlloc(
        NULL, (size_t)RX_RING_COUNT * RX_BUFFER_BYTES,
        MEM_RESERVE | MEM_PHYSICAL, PAGE_READWRITE);
    if (g_pages_view == NULL ||
        !MapUserPhysicalPages(g_pages_view, RX_RING_COUNT, g_page_frame)) {
        printf("Alim sayfalari eslenemedi, hata %lu\n", GetLastError());
        return FALSE;
    }
    memset(g_pages_view, 0, (size_t)RX_RING_COUNT * RX_BUFFER_BYTES);
    return TRUE;
}

/* Only after the chip has been stopped. */
static void FreeBlocks(void)
{
    int b;

    if (g_pages_view != NULL) {
        if (!g_dry) {
            MapUserPhysicalPages(g_pages_view, RX_RING_COUNT, NULL);
        }
        VirtualFree(g_pages_view, 0, MEM_RELEASE);
        g_pages_view = NULL;
    }
    if (!g_dry && g_page_count != 0) {
        FreeUserPhysicalPages(GetCurrentProcess(), &g_page_count,
                              g_page_frame);
        g_page_count = 0;
    }

    for (b = 0; b < BLOCK_COUNT; b++) {
        if (g_block[b].view != NULL) {
            if (!g_dry) {
                MapUserPhysicalPages(g_block[b].view, BLOCK_PAGES, NULL);
            }
            VirtualFree(g_block[b].view, 0, MEM_RELEASE);
            g_block[b].view = NULL;
        }
    }
    if (!g_dry && g_frame_count != 0) {
        FreeUserPhysicalPages(GetCurrentProcess(), &g_frame_count, g_frame);
        g_frame_count = 0;
    }
}

/* 4 KiB aligned, never crossing a 2 MiB block. view is NULL when full. */
static DMA DmaAlloc(size_t bytes)
{
    DMA dma = { NULL, 0 };
    size_t rounded = (bytes + 4095) & ~(size_t)4095;

    if (rounded == 0 || rounded > BLOCK_BYTES) {
        return dma;
    }
    if (g_used + rounded > BLOCK_BYTES) {
        g_current_block++;
        g_used = 0;
    }
    if (g_current_block >= BLOCK_COUNT) {
        return dma;
    }
    dma.view = g_block[g_current_block].view + g_used;
    dma.physical = g_block[g_current_block].physical + g_used;
    g_used += rounded;
    return dma;
}

/* ---- register access -------------------------------------------------- */
static ULONG Rd(ULONG offset)
{
    ULONG value = 0xffffffff;
    DWORD got = 0;

    if (!DeviceIoControl(g_device, IOCTL_AXPROBE_READ_REG, &offset,
                         sizeof(offset), &value, sizeof(value), &got, NULL)) {
        g_io_failed = TRUE;
    }
    return value;
}

static void Wr(ULONG offset, ULONG value)
{
    AXPROBE_WRITE w;
    DWORD got = 0;

    w.Offset = offset;
    w.Value = value;
    if (!DeviceIoControl(g_device, IOCTL_AXPROBE_WRITE_REG, &w, sizeof(w),
                         NULL, 0, &got, NULL)) {
        g_io_failed = TRUE;
    }
}

static void SetBits(ULONG offset, ULONG bits)
{
    Wr(offset, Rd(offset) | bits);
}

static ULONG64 Microseconds(void)
{
    static LARGE_INTEGER rate;
    LARGE_INTEGER now;

    if (rate.QuadPart == 0) {
        QueryPerformanceFrequency(&rate);
    }
    QueryPerformanceCounter(&now);
    return (ULONG64)(now.QuadPart * 1000000.0 / rate.QuadPart);
}

static void Delay(ULONG us)
{
    ULONG64 end = Microseconds() + us;

    while (Microseconds() < end) {
        YieldProcessor();
    }
}

static BOOL PollBit(ULONG offset, ULONG value, ULONG mask, ULONG timeout_us)
{
    ULONG64 end = Microseconds() + timeout_us;

    for (;;) {
        if ((Rd(offset) & mask) == (value & mask)) {
            return TRUE;
        }
        if (Microseconds() > end) {
            return FALSE;
        }
        Delay(10);
    }
}

static ULONG PrphRead(ULONG address)
{
    Wr(HBUS_PRPH_RADDR, (address & 0x000fffff) | (3u << 24));
    return Rd(HBUS_PRPH_RDAT);
}

static void PrphWrite(ULONG address, ULONG value)
{
    Wr(HBUS_PRPH_WADDR, (address & 0x000fffff) | (3u << 24));
    Wr(HBUS_PRPH_WDAT, value);
}

/* Keeps the chip awake while its internal registers are in use. */
static BOOL NicLock(void)
{
    SetBits(AXPROBE_CSR_GP_CNTRL, GP_MAC_ACCESS_REQ);
    Delay(2);
    if (PollBit(AXPROBE_CSR_GP_CNTRL, GP_MAC_CLOCK_READY,
                GP_MAC_CLOCK_READY | GP_GOING_TO_SLEEP, 150000)) {
        return TRUE;
    }
    printf("Kart uyandirilamadi (nic lock).\n");
    return FALSE;
}

static void NicUnlock(void)
{
    Wr(AXPROBE_CSR_GP_CNTRL,
       Rd(AXPROBE_CSR_GP_CNTRL) & ~(ULONG)GP_MAC_ACCESS_REQ);
}

/* ---- bring-up --------------------------------------------------------- */
static BOOL SetHwReady(void)
{
    SetBits(AXPROBE_CSR_HW_IF_CONFIG, IF_CONFIG_NIC_READY);
    if (!PollBit(AXPROBE_CSR_HW_IF_CONFIG, IF_CONFIG_NIC_READY,
                 IF_CONFIG_NIC_READY, 50)) {
        return FALSE;
    }
    SetBits(CSR_MBOX_SET, MBOX_OS_ALIVE);
    return TRUE;
}

static BOOL PrepareCard(void)
{
    int tries, waited = 0;

    if (SetHwReady()) {
        return TRUE;
    }
    SetBits(CSR_DBG_LINK_PWR_MGMT, 0x80000000);
    Delay(1000);
    for (tries = 0; tries < 10; tries++) {
        SetBits(AXPROBE_CSR_HW_IF_CONFIG, IF_CONFIG_PREPARE);
        do {
            if (SetHwReady()) {
                return TRUE;
            }
            Delay(200);
            waited += 200;
        } while (waited < 150000);
        Delay(25000);
    }
    return FALSE;
}

static void SoftwareReset(void)
{
    SetBits(AXPROBE_CSR_RESET, RESET_SW_RESET);
    Delay(5000);
}

static BOOL WaitClockReady(void)
{
    if (PollBit(AXPROBE_CSR_GP_CNTRL, GP_MAC_CLOCK_READY, GP_MAC_CLOCK_READY,
                25000)) {
        return TRUE;
    }
    printf("Kartin saati hazir olmadi.\n");
    return FALSE;
}

static BOOL SetPrphBits(ULONG address, ULONG set, ULONG clear)
{
    if (!NicLock()) {
        return FALSE;
    }
    PrphWrite(address, (PrphRead(address) & ~clear) | set);
    NicUnlock();
    return TRUE;
}

static BOOL ApmInit(void)
{
    SetBits(CSR_GIO_CHICKEN_BITS, 0x00800000);  /* L1A, no L0s on receive */
    SetBits(CSR_DBG_HPET_MEM, 0xffff0000);
    SetBits(AXPROBE_CSR_HW_IF_CONFIG, IF_CONFIG_HAP_WAKE_L1A);
    SetBits(CSR_GIO_REG, 0x00000002);           /* L0s disabled */
    SetBits(AXPROBE_CSR_GP_CNTRL, GP_INIT_DONE);
    return WaitClockReady();
}

static BOOL StartHardware(void)
{
    ULONG hpm;

    if (!PrepareCard()) {
        printf("Kart hazir duruma gecmedi (prepare).\n");
        return FALSE;
    }
    hpm = PrphRead(PRPH_HPM_DEBUG);
    if (hpm != 0xa5a5a5a0 && (hpm & PRPH_PERSISTENCE_BIT)) {
        if (PrphRead(PRPH_WPROT_22000) & PRPH_WFPM_ACCESS) {
            printf("Kalicilik biti temizlenemiyor.\n");
            return FALSE;
        }
        PrphWrite(PRPH_HPM_DEBUG, hpm & ~PRPH_PERSISTENCE_BIT);
    }
    SoftwareReset();

    /* Integrated 22000 family: force power gating once, then reset again. */
    SetBits(AXPROBE_CSR_GP_CNTRL, GP_INIT_DONE);
    Delay(20);
    if (!WaitClockReady() ||
        !SetPrphBits(PRPH_HPM_HIPM_GEN_CFG, HIPM_FORCE_ACTIVE, 0)) {
        return FALSE;
    }
    Delay(20);
    if (!SetPrphBits(PRPH_HPM_HIPM_GEN_CFG, HIPM_PG_EN | HIPM_SLP_EN, 0)) {
        return FALSE;
    }
    Delay(20);
    if (!SetPrphBits(PRPH_HPM_HIPM_GEN_CFG, 0, HIPM_FORCE_ACTIVE)) {
        return FALSE;
    }
    SoftwareReset();

    if (!ApmInit()) {
        return FALSE;
    }
    /* We take no interrupts: tell the chip to use MSI, keep the mask at 0. */
    if (!NicLock()) {
        return FALSE;
    }
    PrphWrite(PRPH_UREG_CHICK, UREG_CHICK_MSI_ENABLE);
    NicUnlock();
    return TRUE;
}

static void ConfigureRadio(ULONG hw_rev, ULONG phy)
{
    ULONG mask = 0x3 | 0xc | 0xc000 | 0x3000 | 0xc00 | 0x200 | 0x100;
    ULONG value = (((hw_rev & 0xc) >> 2) << 2) |   /* MAC step */
                  (hw_rev & 0x3) |                 /* MAC dash */
                  ((phy & 0x3) << 10) |            /* radio type */
                  (((phy >> 2) & 0x3) << 14) |     /* radio step */
                  (((phy >> 4) & 0x3) << 12);      /* radio dash */

    Wr(AXPROBE_CSR_HW_IF_CONFIG,
       (Rd(AXPROBE_CSR_HW_IF_CONFIG) & ~mask) | value);
}

/* ---- boot memory ------------------------------------------------------ */
typedef struct {
    DMA context, rx_free, rx_used, rx_status, commands, rx_buffers;
    DMA command_data;    /* the bytes of the commands we send */
    /* The queue frames are sent from: descriptors, lengths, contents. */
    DMA tx_ring, tx_bytes, tx_data;
} BOOT;

static void FillReceiveRing(const BOOT *boot)
{
    volatile ULONG64 *ring = (volatile ULONG64 *)boot->rx_free.view;
    int i;

    for (i = 0; i < RX_RING_COUNT; i++) {
        /* Low 12 bits of an entry name the buffer. */
        ring[i] = ((ULONG64)g_page_frame[i] * RX_BUFFER_BYTES) | (ULONG64)i;
    }
}

static BOOL CopySection(const FW_SECTION *section, ULONG64 *address)
{
    DMA dma = DmaAlloc(section->length);

    if (dma.view == NULL) {
        return FALSE;
    }
    memcpy(dma.view, section->data, section->length);
    *address = dma.physical;
    return TRUE;
}

static BOOL BuildBootMemory(const FW_IMAGE *fw, BOOT *boot, USHORT mac_id)
{
    CONTEXT_INFO *info;
    int i;

    if (fw->lmac_count > MAX_DRAM_ENTRY || fw->umac_count > MAX_DRAM_ENTRY ||
        fw->paging_count > MAX_DRAM_ENTRY) {
        return FALSE;
    }
    boot->rx_buffers.view = g_pages_view;   /* physically scattered */
    boot->rx_buffers.physical = 0;
    boot->context = DmaAlloc(sizeof(CONTEXT_INFO));
    boot->rx_free = DmaAlloc(RX_RING_COUNT * sizeof(ULONG64));
    boot->rx_used = DmaAlloc(RX_RING_COUNT * sizeof(ULONG));
    boot->rx_status = DmaAlloc(16);
    boot->commands = DmaAlloc((size_t)TX_RING_COUNT * TFD_BYTES);
    boot->command_data = DmaAlloc((size_t)COMMAND_SLOTS * COMMAND_SLOT_BYTES);
    boot->tx_ring = DmaAlloc((size_t)TX_RING_COUNT * TFD_BYTES);
    boot->tx_bytes = DmaAlloc(4096);
    boot->tx_data = DmaAlloc((size_t)TX_DATA_SLOTS * TX_SLOT_BYTES);
    if (!boot->tx_ring.view || !boot->tx_bytes.view || !boot->tx_data.view) {
        return FALSE;
    }
    if (!boot->rx_buffers.view || !boot->context.view || !boot->rx_free.view ||
        !boot->rx_used.view || !boot->rx_status.view || !boot->commands.view ||
        !boot->command_data.view) {
        return FALSE;
    }
    FillReceiveRing(boot);

    info = (CONTEXT_INFO *)boot->context.view;
    memset(info, 0, sizeof(*info));
    info->mac_id = mac_id;
    info->size_dwords = sizeof(*info) / 4;
    info->control_flags = CONTEXT_CONTROL_FLAGS;
    info->rx_free_addr = boot->rx_free.physical;
    info->rx_used_addr = boot->rx_used.physical;
    info->rx_status_addr = boot->rx_status.physical;
    info->cmd_queue_addr = boot->commands.physical;
    info->cmd_queue_size = COMMAND_QUEUE_SIZE_CODE;

    /* LMAC sections, separator, UMAC sections, separator, paging. */
    for (i = 0; i < fw->lmac_count; i++) {
        ULONG64 at;

        if (!CopySection(&fw->section[i], &at)) {
            return FALSE;
        }
        info->lmac_img[i] = at;
    }
    for (i = 0; i < fw->umac_count; i++) {
        ULONG64 at;

        if (!CopySection(&fw->section[fw->lmac_count + 1 + i], &at)) {
            return FALSE;
        }
        info->umac_img[i] = at;
    }
    for (i = 0; i < fw->paging_count; i++) {
        ULONG64 at;

        if (!CopySection(
                &fw->section[fw->lmac_count + fw->umac_count + 2 + i], &at)) {
            return FALSE;
        }
        info->paging_img[i] = at;
    }
    return TRUE;
}

/* Hands the context to the chip's boot ROM and starts it. */
static BOOL KickFirmware(const BOOT *boot, ULONG hw_rev, ULONG phy)
{
    ULONG ltr;

    Wr(CSR_INT, 0xffffffff);
    Wr(AXPROBE_CSR_INT_MASK, 0);
    Wr(CSR_FH_INT_STATUS, 0xffffffff);
    Wr(CSR_UCODE_DRV_GP1_CLR, 0x2);   /* rfkill handshake */
    Wr(CSR_UCODE_DRV_GP1_CLR, 0x4);   /* command blocked */
    Wr(CSR_INT, 0xffffffff);

    if (!ApmInit()) {
        return FALSE;
    }
    ConfigureRadio(hw_rev, phy);
    Wr(CSR_INT_COALESCING, 0x40);
    SetBits(CSR_MAC_SHADOW_REG_CTRL, 0x800fffff);

    MemoryBarrier();
    Wr(CSR_CTXT_INFO_BA, (ULONG)(boot->context.physical & 0xffffffff));
    Wr(CSR_CTXT_INFO_BA + 4, (ULONG)(boot->context.physical >> 32));

    if (!NicLock()) {
        return FALSE;
    }
    /* Latency tolerance of about 250 us while booting. */
    ltr = 0x80000000 | (2u << 24) | (250u << 16) | 0x8000 | (2u << 8) | 250u;
    PrphWrite(PRPH_HPM_MAC_LTR_CSR, 0xf);
    PrphWrite(PRPH_HPM_UMAC_LTR, ltr);
    PrphWrite(PRPH_UREG_CPU_INIT_RUN, 1);
    NicUnlock();
    return !g_io_failed;
}

/* What the card told us about its radio. */
static struct {
    ULONG tx_antennas, rx_antennas;
    BOOL lar;            /* the firmware manages the regulatory domain */
} g_radio;

static int g_command_next;   /* next slot of the command queue */

/* ---- messages from the firmware --------------------------------------- */
#define MESSAGES_PRINTED 30

static struct {
    ULONG64 start;
    ULONG current;           /* next receive buffer to look at */
    BOOL ring_announced;
    int alive;               /* ALIVE status, -1 until it arrives */
    BOOL init_complete;
    int wanted_index;        /* command awaiting its response, or -1 */
    ULONG wanted_code;
    BOOL answered, refused;
    UCHAR response[RX_BUFFER_BYTES];
    ULONG response_length;
    int printed;
} g_rx;

static ULONG Elapsed(void)
{
    return (ULONG)((Microseconds() - g_rx.start) / 1000);
}

/* One buffer can hold several messages, each starting on a 64-byte line. */
static void ReadBuffer(const UCHAR *buffer, ULONG index)
{
    ULONG offset = 0;

    while (offset + 8 <= RX_BUFFER_BYTES) {
        const UCHAR *p = buffer + offset;
        ULONG len_flags = FwLe32(p);
        ULONG code = p[4], group = p[5], idx = p[6], qid = p[7];
        ULONG length = 4 + (len_flags & 0x3fff);

        if (len_flags == RX_FRAME_INVALID ||
            (qid == 0 && idx == 0 && code == 0 && group == 0) || length < 8 ||
            length > RX_BUFFER_BYTES - offset) {
            break;
        }
        if (code == 0xc1 && group <= 1) {
            HandleFrame(p + 8, length - 8);
        } else if (code != 0xc0 && code != 0x1c &&
                   g_rx.printed++ < MESSAGES_PRINTED) {
            printf("  %lu ms: mesaj, tampon %lu, kod 0x%02lx, grup 0x%02lx, "
                   "sira %lu, kuyruk 0x%02lx, %lu bayt\n", Elapsed(), index,
                   code, group, idx, qid, length);
        }
        if (code == 0x01 && group == 0 && length >= 10) {
            g_rx.alive = p[8] | (p[9] << 8);
        }
        if (code == 0x04 && group == 0) {
            g_rx.init_complete = TRUE;
        }
        if (code == 0x02 && group == 0 && length >= 16) {
            printf("  firmware HATA mesaji: tur 0x%08lx, komut 0x%02x\n",
                   FwLe32(p + 8), p[12]);
        }
        /* The firmware's report on a frame we sent. */
        if (code == 0x1c && qid != 0 && qid == g_tx.queue &&
            length >= 8 + 42) {
            g_tx.completed++;
            if (p[8 + 40] != 1 && p[8 + 40] != 2) {
                g_tx.rejected++;
            }
            if (idx == (g_tx.index & 0xff)) {
                g_tx.status = p[8 + 40];
                g_tx.answered = TRUE;
            }
        }
        /* A response carries the queue and index of its command; the top
         * bit of the queue marks unsolicited notifications. */
        if (g_rx.wanted_index >= 0 && qid == 0 &&
            idx == (ULONG)g_rx.wanted_index && code == g_rx.wanted_code) {
            g_rx.response_length = length - 8;
            memcpy(g_rx.response, p + 8, length - 8);
            g_rx.refused = (group & 0x40) != 0;
            g_rx.answered = TRUE;
        }
        offset += (length + RX_FRAME_ALIGN - 1) & ~(ULONG)(RX_FRAME_ALIGN - 1);
    }
}

/* Handles whatever the chip has delivered. FALSE if it reported an error. */
static BOOL Pump(const BOOT *boot)
{
    volatile USHORT *status = (volatile USHORT *)boot->rx_status.view;
    ULONG cause = Rd(CSR_INT);
    ULONG closed;
    BOOL took = FALSE;

    if (g_io_failed || cause == 0xffffffff) {
        printf("Karta erisim koptu.\n");
        return FALSE;
    }
    if (!g_rx.ring_announced && ((cause & INT_ALIVE) || Elapsed() >= 300)) {
        printf("%lu ms: alim tamponlari bildiriliyor (ALIVE kesmesi %s)\n",
               Elapsed(), (cause & INT_ALIVE) ? "geldi" : "gorulmedi");
        /* The firmware has set up its receive hardware by now. */
        FillReceiveRing(boot);
        MemoryBarrier();
        Wr(RFH_Q0_FRBDCB_WIDX_TRG, 8);
        g_rx.ring_announced = TRUE;
    }
    if (cause & (INT_SW_ERR | INT_HW_ERR)) {
        printf("%lu ms: kart hata bildirdi, CSR_INT = 0x%08lx\n", Elapsed(),
               cause);
        return FALSE;
    }
    if (cause != 0) {
        Wr(CSR_INT, cause);   /* acknowledge */
    }
    closed = status[0] & (RX_RING_COUNT - 1);
    while (g_rx.current != closed) {
        UCHAR *buffer = (UCHAR *)boot->rx_buffers.view +
                        (size_t)g_rx.current * RX_BUFFER_BYTES;

        MemoryBarrier();
        ReadBuffer(buffer, g_rx.current);
        memset(buffer, 0, RX_BUFFER_BYTES);
        g_rx.current = (g_rx.current + 1) % RX_RING_COUNT;
        took = TRUE;
    }
    if (took) {
        /* Hand the buffers back; the chip wants a multiple of 8. */
        ULONG last = closed == 0 ? RX_RING_COUNT - 1 : closed - 1;

        MemoryBarrier();
        Wr(RFH_Q0_FRBDCB_WIDX_TRG, last & ~7u);
    }
    return TRUE;
}

static BOOL WaitFor(const BOOT *boot, const BOOL *done, ULONG timeout_ms)
{
    ULONG64 end = Microseconds() + (ULONG64)timeout_ms * 1000;

    for (;;) {
        if (!Pump(boot)) {
            return FALSE;
        }
        if (*done) {
            return TRUE;
        }
        if (Microseconds() > end) {
            return FALSE;
        }
        Sleep(1);
    }
}

static BOOL WaitForAlive(const BOOT *boot)
{
    ULONG64 end;

    memset(&g_rx, 0, sizeof(g_rx));
    g_rx.start = Microseconds();
    g_rx.alive = -1;
    g_rx.wanted_index = -1;
    end = g_rx.start + 2000000;
    while (g_rx.alive < 0) {
        if (!Pump(boot)) {
            return FALSE;
        }
        if (Microseconds() > end) {
            printf("2 saniye icinde ALIVE mesaji gelmedi.\n");
            return FALSE;
        }
        Sleep(1);
    }
    printf("%lu ms: ALIVE mesaji, durum 0x%04x\n", Elapsed(), g_rx.alive);
    return g_rx.alive == ALIVE_STATUS_OK;
}

/* ---- commands to the firmware ----------------------------------------- */

/* Puts one command on queue 0, rings the doorbell and waits for the reply. */
static BOOL SendCommandVersion(const BOOT *boot, const char *name,
                               UCHAR group, UCHAR opcode, UCHAR version,
                               const void *payload, USHORT length)
{
    int index = g_command_next;
    UCHAR *slot;
    ULONG64 physical;
    COMMAND_HEADER *header;
    TFD *tfd;
    ULONG total = sizeof(COMMAND_HEADER) + length;

    if (total > COMMAND_SLOT_BYTES) {
        printf("Komut yuvaya sigmiyor.\n");
        return FALSE;
    }
    /* The queue has TX_RING_COUNT entries and wraps; the bytes of a command
     * need keeping only until it is answered, so fewer slots suffice. */
    g_command_next = (g_command_next + 1) % TX_RING_COUNT;
    slot = (UCHAR *)boot->command_data.view +
           (size_t)(index % COMMAND_SLOTS) * COMMAND_SLOT_BYTES;
    physical = boot->command_data.physical +
               (ULONG64)(index % COMMAND_SLOTS) * COMMAND_SLOT_BYTES;
    memset(slot, 0, COMMAND_SLOT_BYTES);
    header = (COMMAND_HEADER *)slot;
    header->opcode = opcode;
    header->group = group;
    header->index = (UCHAR)index;
    header->queue = 0;
    header->length = length;
    header->version = version;
    memcpy(slot + sizeof(*header), payload, length);

    /* The first 20 bytes go in one transfer buffer, the rest in a second. */
    tfd = (TFD *)boot->commands.view + index;
    memset(tfd, 0, sizeof(*tfd));
    tfd->tb[0].length = (USHORT)(total < FIRST_TB_BYTES ? total
                                                        : FIRST_TB_BYTES);
    tfd->tb[0].address = physical;
    tfd->buffer_count = 1;
    if (total > FIRST_TB_BYTES) {
        tfd->tb[1].length = (USHORT)(total - FIRST_TB_BYTES);
        tfd->tb[1].address = physical + FIRST_TB_BYTES;
        tfd->buffer_count = 2;
    }

    g_rx.wanted_index = index;
    g_rx.wanted_code = opcode;
    g_rx.answered = FALSE;
    printf("%lu ms: komut gonderiliyor: %s\n", Elapsed(), name);
    MemoryBarrier();
    Wr(HBUS_TARG_WRPTR, (ULONG)((index + 1) % TX_RING_COUNT));  /* queue 0 */

    if (!WaitFor(boot, &g_rx.answered, 1000)) {
        printf("%s: cevap gelmedi.\n", name);
        return FALSE;
    }
    g_rx.wanted_index = -1;
    if (g_rx.refused) {
        printf("%s: firmware komutu reddetti.\n", name);
        return FALSE;
    }
    printf("%lu ms: %s cevaplandi (%lu bayt)\n", Elapsed(), name,
           g_rx.response_length);
    return TRUE;
}

static BOOL SendCommand(const BOOT *boot, const char *name, UCHAR group,
                        UCHAR opcode, const void *payload, USHORT length)
{
    return SendCommandVersion(boot, name, group, opcode, 0, payload, length);
}

/* The start-up conversation of the OpenBSD driver's init run, then a first
 * question: what the radio can do. */
static BOOL TalkToFirmware(const BOOT *boot)
{
    ULONG value;
    const UCHAR *r = g_rx.response;
    ULONG sku;

    value = 1u << 1;   /* init flags: NVM access commands follow */
    if (!SendCommand(boot, "INIT_EXTENDED_CFG", 0x02, 0x03, &value, 4)) {
        return FALSE;
    }
    value = 0;
    if (!SendCommand(boot, "NVM_ACCESS_COMPLETE", 0x0c, 0x00, &value, 4)) {
        return FALSE;
    }
    if (!WaitFor(boot, &g_rx.init_complete, 2000)) {
        printf("INIT_COMPLETE bildirimi gelmedi.\n");
        return FALSE;
    }
    printf("%lu ms: INIT_COMPLETE geldi\n", Elapsed());
    value = 0;
    if (!SendCommand(boot, "NVM_GET_INFO", 0x0c, 0x02, &value, 4)) {
        return FALSE;
    }
    if (g_rx.response_length < 20) {
        printf("NVM cevabi beklenenden kisa.\n");
        return FALSE;
    }
    sku = FwLe32(r + 8);
    g_radio.tx_antennas = FwLe32(r + 12);
    g_radio.rx_antennas = FwLe32(r + 16);
    g_radio.lar = g_rx.response_length >= 24 && FwLe32(r + 20) != 0;
    printf("Kart bilgisi: NVM surumu 0x%04x, verici anten maskesi 0x%lx, "
           "alici anten maskesi 0x%lx\n", r[4] | (r[5] << 8), FwLe32(r + 12),
           FwLe32(r + 16));
    printf("Destek: 2.4GHz %s, 5GHz %s, 802.11n %s, ac %s, ax %s\n",
           (sku & 1) ? "var" : "yok", (sku & 2) ? "var" : "yok",
           (sku & 4) ? "var" : "yok", (sku & 8) ? "var" : "yok",
           (sku & 16) ? "var" : "yok");
    return TRUE;
}

#include "listen.h"
#include "transmit.h"

/* The firmware's own account of a crash: the error log it keeps in the chip's
 * memory (the words, as in OpenBSD's iwx_nic_error). */
static const FW_IMAGE *g_dump_fw;

static void DumpErrorTable(const char *name, ULONG address, int words)
{
    ULONG value[40];
    int i;

    if (address == 0 || words > 40 || !NicLock()) {
        return;
    }
    Wr(0x40c, address);                 /* HBUS_TARG_MEM_RADDR */
    for (i = 0; i < words; i++) {
        value[i] = Rd(0x41c);           /* HBUS_TARG_MEM_RDAT */
    }
    NicUnlock();
    if (value[0] == 0) {
        return;                         /* nothing logged */
    }
    printf("  %s hata kaydi:", name);
    for (i = 0; i < words; i++) {
        printf("%s%08lx", i % 8 == 0 ? "\n    " : " ", value[i]);
    }
    printf("\n");
}

static void PrintState(const char *when, const BOOT *boot)
{
    printf("--- kart durumu (%s) ---\n", when);
    printf("  CSR_INT      = 0x%08lx\n", Rd(CSR_INT));
    printf("  FH_INT       = 0x%08lx\n", Rd(CSR_FH_INT_STATUS));
    printf("  GP_CNTRL     = 0x%08lx\n", Rd(AXPROBE_CSR_GP_CNTRL));
    printf("  alim sayaci  = %u\n",
           *(volatile USHORT *)boot->rx_status.view);
    if (NicLock()) {
        printf("  CPU_INIT_RUN = 0x%08lx\n", PrphRead(PRPH_UREG_CPU_INIT_RUN));
        printf("  LOAD_STATUS  = 0x%08lx\n", PrphRead(PRPH_UREG_UCODE_LOAD));
        NicUnlock();
    }
    if (g_dump_fw != NULL) {
        DumpErrorTable("LMAC", g_dump_fw->lmac_error_table, 32);
        DumpErrorTable("UMAC", g_dump_fw->umac_error_table, 16);
    }
}

#include "ackstudy.h"
#include "serve.h"
#include "station.h"
#include "bridge.h"
#include "together.h"
#include "link.h"
#include "wlan.h"
#include "login.h"
#include "linkradio.h"

/* Waits up to attempts * 250 ms for the driver's interface to appear. */
static HANDLE OpenProbe(int attempts)
{
    WCHAR list[1024];
    int attempt;

    for (attempt = 0; attempt < attempts && !g_stop; attempt++) {
        list[0] = L'\0';
        if (CM_Get_Device_Interface_ListW(
                (LPGUID)&GUID_DEVINTERFACE_AXPROBE, NULL, list,
                ARRAYSIZE(list),
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS &&
            list[0] != L'\0') {
            return CreateFileW(list, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                               OPEN_EXISTING, 0, NULL);
        }
        Sleep(100);
    }
    SetLastError(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
}

#include "linkmode.h"

/* --stay: until the card has been given back to its own driver, so that the
 * next wait is for a new borrowing. FALSE when asked to stop meanwhile. */
static BOOL WaitForNoProbe(void)
{
    WCHAR list[1024];

    while (!g_stop) {
        list[0] = L'\0';
        if (CM_Get_Device_Interface_ListW(
                (LPGUID)&GUID_DEVINTERFACE_AXPROBE, NULL, list,
                ARRAYSIZE(list),
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS ||
            list[0] == L'\0') {
            return TRUE;
        }
        Sleep(100);
    }
    return FALSE;
}

static int Fail(const char *why)
{
    printf("%s\nSONUC: BASARISIZ\n", why);
    return 1;
}

/* Runs the driver installer while this process already holds its memory:
 * large blocks that were free a moment ago may be gone after an install. */
static BOOL RunInstaller(int count, char **parts)
{
    static char line[4096];
    STARTUPINFOA startup = { sizeof(startup) };
    PROCESS_INFORMATION process;
    DWORD code = 2;
    size_t used = 0;
    int i;

    for (i = 0; i < count; i++) {
        int n = _snprintf_s(line + used, sizeof(line) - used, _TRUNCATE,
                            "\"%s\" ", parts[i]);
        if (n < 0) {
            return FALSE;
        }
        used += (size_t)n;
    }
    printf("--- Surucu kuruluyor (Wi-Fi simdi kapanacak) ---\n");
    if (!CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &startup,
                        &process)) {
        printf("Kurucu calistirilamadi, hata %lu\n", GetLastError());
        return FALSE;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    printf("Kurucu cikis kodu: %lu (0 tamam, 1 yeniden baslatma ister, "
           "2 hata)\n", code);
    return code == 0;
}

int main(int argc, char **argv)
{
    static FW_IMAGE fw;
    static BOOT boot;
    const char *error;
    ULONG raw_rev, rf_id, hw_rev;
    BOOL measured;
    BOOL memory_only;
    BOOL serve = FALSE, service = FALSE, station = FALSE, stay = FALSE;
    int serve_channel = 6, serve_seconds = 0, install_from = 0;
    int service_wait = 180;    /* seconds --service waits for the driver */
    const char *station_ssid = "";

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        printf("usage: fwboot <firmware file> "
               "[--dry | --memory | --install <command...>]\n");
        return 2;
    }
    g_dry = argc > 2 && (strcmp(argv[2], "--dry") == 0 ||
                         strcmp(argv[2], "--link-test") == 0);
    memory_only = argc > 2 && strcmp(argv[2], "--memory") == 0;

    error = FwLoad(argv[1], &fw);
    g_dump_fw = &fw;
    if (error != NULL) {
        printf("Firmware okunamadi: %s\n", error);
        return Fail("");
    }
    printf("Firmware: %s (LMAC %d, UMAC %d, sayfalama %d, phy 0x%08lx)\n",
           fw.version, fw.lmac_count, fw.umac_count, fw.paging_count,
           fw.phy_config);

    /* All memory is secured before the hardware is touched. */
    if (!AllocateBlocks() || !AllocateReceivePages() ||
        !BuildBootMemory(&fw, &boot, 0x351)) {
        FreeBlocks();
        return Fail("Yukleme bellegi hazirlanamadi.");
    }
    printf("Yukleme bellegi hazir: %d. blokta %zu KB kullanildi, "
           "context 0x%llx\n", g_current_block + 1, g_used / 1024,
           (unsigned long long)boot.context.physical);
    if ((g_dry || memory_only) && strcmp(argv[2], "--link-test") != 0) {
        FreeBlocks();
        printf("%s bitti, donanima dokunulmadi.\nSONUC: BASARILI\n",
               g_dry ? "Kuru calisma" : "Bellek denemesi");
        return 0;
    }
    /* The long-running link (linkmode.h): holds the memory just taken.
     * --link-test is the same with ordinary memory, to try the commands on a
     * PC without the driver. */
    if (argc > 3 && (strcmp(argv[2], "--link") == 0 ||
                     strcmp(argv[2], "--link-test") == 0)) {
        int code = LinkMode(&fw, &boot, argv[3]);

        FreeBlocks();
        return code;
    }

    if (argc > 3 && strcmp(argv[2], "--install") == 0) {
        install_from = 3;
    } else if (argc > 5 && strcmp(argv[2], "--serve-install") == 0) {
        serve = TRUE;
        serve_channel = atoi(argv[3]);
        serve_seconds = atoi(argv[4]);
        install_from = 5;
    } else if (argc > 8 && (strcmp(argv[2], "--bridge-install") == 0 ||
                            strcmp(argv[2], "--together-install") == 0)) {
        g_together = strcmp(argv[2], "--together-install") == 0;
        /* Windows uses the card's own Wi-Fi connection (bridge.h):
         * <ssid> <channel> <seconds> <wintun.dll> <command that installs the driver...> */
        station = TRUE;
        station_ssid = argv[3];
        serve_channel = atoi(argv[4]);
        g_bridge_seconds = (ULONG)atoi(argv[5]);
        strncpy_s(g_wintun_path, sizeof(g_wintun_path), argv[6], _TRUNCATE);
        install_from = 7;
    } else if (argc > 5 && (strcmp(argv[2], "--station-install") == 0 ||
                            strcmp(argv[2], "--station-hop-install") == 0)) {
        g_hop_test = strcmp(argv[2], "--station-hop-install") == 0;
        /* An experiment: join an open network as an ordinary Wi-Fi client
         * (station.h). <ssid> <channel> <command that installs the driver...> */
        station = TRUE;
        station_ssid = argv[3];
        serve_channel = atoi(argv[4]);
        install_from = 5;
    } else if (argc > 3 && strcmp(argv[2], "--service") == 0) {
        /* For the app: nobody installs anything from here. It prints
         * MEMORY_READY, waits for the driver to be put on the card, serves
         * the pipe, and ends when the client has left or on Ctrl+C. An
         * optional fourth argument is how many seconds it waits for the
         * driver (hwtest -Borrow holds the memory until a phone shows up). */
        serve = TRUE;
        service = TRUE;
        g_exit_on_leave = TRUE;
        serve_channel = atoi(argv[3]);
        if (argc > 4) {
            service_wait = atoi(argv[4]);
        }
        /* --stay: one borrowing after another with the same memory, which is
         * much easier to keep than to get again. */
        stay = argc > 5 && strcmp(argv[5], "--stay") == 0;
        SetConsoleCtrlHandler(OnBreak, TRUE);
    }
    if (install_from > 0) {
        if (!RunInstaller(argc - install_from, argv + install_from)) {
            FreeBlocks();
            return Fail("Surucu kurulamadi.");
        }
    }
    if (service) {
        /* The memory is held: whoever started this may now move the card to
         * the driver. It is waited for, three minutes unless told. */
        printf("MEMORY_READY\n");
    }
    for (;;) {
        g_device = OpenProbe(service ? service_wait * 10 : 100);
        if (g_device == INVALID_HANDLE_VALUE) {
            printf("Windows hatasi %lu\n", GetLastError());
            FreeBlocks();
            return Fail("Surucu acilamadi.");
        }
        raw_rev = Rd(AXPROBE_CSR_HW_REV);
        rf_id = Rd(AXPROBE_CSR_HW_RF_ID);
        /* The step moves into bits 2-3, as the OpenBSD driver does. */
        hw_rev = (raw_rev & 0xfff0) | ((((raw_rev << 2) & 0xc) >> 2) << 2);
        printf("HW_REV 0x%08lx -> 0x%03lx, RF_ID 0x%08lx\n", raw_rev, hw_rev,
               rf_id);
        if (g_io_failed || hw_rev != HW_REV_TYPE_QUZ ||
            ((rf_id >> 12) & 0xfff) != RF_TYPE_HR2) {
            CloseHandle(g_device);
            FreeBlocks();
            return Fail("Beklenen kart degil, hicbir sey yazilmadi.");
        }
        ((CONTEXT_INFO *)boot.context.view)->mac_id = (USHORT)raw_rev;
        printf("RF kapatma anahtari: %s\n",
               (Rd(AXPROBE_CSR_GP_CNTRL) & GP_HW_RF_KILL_SW) ? "acik (radyo serbest)"
                                                             : "KAPALI");

        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
        if (station) {
            measured = StationExperiment(&fw, &boot, hw_rev, raw_rev, station_ssid,
                                         serve_channel);
        } else if (serve) {
            BOOL stopped_ok;
            ULONG stopped = 0;
            DWORD got = 0;

            measured = ServeRadio(&fw, &boot, hw_rev, raw_rev, serve_channel,
                                  serve_seconds);
            stopped_ok = DeviceIoControl(g_device, IOCTL_AXPROBE_STOP, NULL, 0,
                                         &stopped, sizeof(stopped), &got, NULL);
            printf("DMA durdu: %s\n",
                   stopped_ok && stopped ? "evet" : "onay gelmedi, sifirlandi");
        } else {
            measured = AckStudy(&fw, &boot, hw_rev, raw_rev);
        }

        /* Closing the handle stops the chip once more, whatever happened. */
        CloseHandle(g_device);
        g_device = INVALID_HANDLE_VALUE;
        SetThreadExecutionState(ES_CONTINUOUS);
        if (!stay || !measured || g_stop) {
            break;
        }
        printf("RADIO_RELEASED\n");
        if (!WaitForNoProbe()) {
            break;
        }
        /* The next borrowing starts as the first did. */
        g_io_failed = FALSE;
        g_announced = FALSE;
        g_forwarded = g_filtered = g_sent_by_client = g_refused = 0;
        memcpy(g_own_address, "\x02\x00\x00\x00\x00\x01", 6);
        printf("MEMORY_READY\n");
    }
    Sleep(500);
    FreeBlocks();

    printf("SONUC: %s\n", measured ? "BASARILI" : "BASARISIZ");
    return measured ? 0 : 1;
}
