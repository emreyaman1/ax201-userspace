/*
 * fwboot: loads Intel's firmware into an AX201 (QuZ + HR) from user mode and
 * waits for its ALIVE message, then stops the chip again.
 *
 * The boot sequence, structure layouts and register names follow the OpenBSD
 * iwx driver (sys/dev/pci/if_iwx.c, if_iwxreg.h):
 * Copyright (c) 2014, 2016 genua gmbh, 2014 Fixup Software Ltd.,
 * 2017-2020 Stefan Sperling, 2007-2010 Damien Bergamini (ISC license), and
 * 2017-2019 Intel (dual BSD/GPLv2). Full notices: THIRD_PARTY_NOTICES.md.
 *
 * usage: fwboot <firmware file> [--dry]
 *   --dry builds everything in ordinary memory and touches no hardware.
 *
 * Messages are Turkish in ASCII.
 */
#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include "axprobe.h"
#include "fw.h"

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

/* ---- memory the chip can reach ---------------------------------------- */
#define BLOCK_COUNT  4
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
static int g_current_block;
static size_t g_used;
static BOOL g_dry;
static HANDLE g_device = INVALID_HANDLE_VALUE;
static BOOL g_io_failed;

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
    if (!EnableLockMemory()) {
        printf("Bellek kilitleme hakki yok.\n");
        return FALSE;
    }
    large.Type = MemExtendedParameterAttributeFlags;
    large.ULong64 = MEM_EXTENDED_PARAMETER_NONPAGED_LARGE;
    g_frame_count = BLOCK_COUNT;
    if (!AllocateUserPhysicalPages2(GetCurrentProcess(), &g_frame_count,
                                    g_frame, &large, 1) ||
        g_frame_count != BLOCK_COUNT) {
        printf("Bellek bloklari alinamadi, hata %lu\n", GetLastError());
        return FALSE;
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

/* Only after the chip has been stopped. */
static void FreeBlocks(void)
{
    int b;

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
} BOOT;

static void FillReceiveRing(const BOOT *boot)
{
    volatile ULONG64 *ring = (volatile ULONG64 *)boot->rx_free.view;
    int i;

    for (i = 0; i < RX_RING_COUNT; i++) {
        /* Low 12 bits of an entry name the buffer. */
        ring[i] = (boot->rx_buffers.physical +
                   (ULONG64)i * RX_BUFFER_BYTES) | (ULONG64)i;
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
    boot->rx_buffers = DmaAlloc((size_t)RX_RING_COUNT * RX_BUFFER_BYTES);
    boot->context = DmaAlloc(sizeof(CONTEXT_INFO));
    boot->rx_free = DmaAlloc(RX_RING_COUNT * sizeof(ULONG64));
    boot->rx_used = DmaAlloc(RX_RING_COUNT * sizeof(ULONG));
    boot->rx_status = DmaAlloc(16);
    boot->commands = DmaAlloc((size_t)TX_RING_COUNT * TFD_BYTES);
    if (!boot->rx_buffers.view || !boot->context.view || !boot->rx_free.view ||
        !boot->rx_used.view || !boot->rx_status.view || !boot->commands.view) {
        return FALSE;
    }
    memset(boot->rx_buffers.view, 0, (size_t)RX_RING_COUNT * RX_BUFFER_BYTES);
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

/* ---- waiting for ALIVE ------------------------------------------------ */

/* Prints the messages in one receive buffer. Returns the ALIVE status, or -1
 * if there is no ALIVE message in it. */
static int ReadBuffer(const UCHAR *buffer, int index)
{
    ULONG offset = 0;
    int alive = -1;

    while (offset + 8 <= RX_BUFFER_BYTES) {
        const UCHAR *p = buffer + offset;
        ULONG len_flags = FwLe32(p);
        ULONG code = p[4], group = p[5], idx = p[6], qid = p[7];
        ULONG length = 4 + (len_flags & 0x3fff);

        if (len_flags == RX_FRAME_INVALID ||
            (qid == 0 && idx == 0 && code == 0) || length < 8 ||
            length > RX_BUFFER_BYTES - offset) {
            break;
        }
        printf("  mesaj: tampon %d, kod 0x%02lx, grup 0x%02lx, %lu bayt\n",
               index, code, group, length);
        if (code == 0x01 && group == 0 && length >= 10) {
            alive = p[8] | (p[9] << 8);
        }
        offset += (length + RX_FRAME_ALIGN - 1) & ~(ULONG)(RX_FRAME_ALIGN - 1);
    }
    return alive;
}

static BOOL WaitForAlive(const BOOT *boot)
{
    volatile USHORT *status = (volatile USHORT *)boot->rx_status.view;
    ULONG64 start = Microseconds();
    BOOL ring_announced = FALSE;
    ULONG current = 0;

    while (Microseconds() - start < 2000000) {
        ULONG cause = Rd(CSR_INT);
        ULONG elapsed = (ULONG)((Microseconds() - start) / 1000);
        ULONG closed;

        if (g_io_failed || cause == 0xffffffff) {
            printf("Karta erisim koptu.\n");
            return FALSE;
        }
        if (!ring_announced && ((cause & INT_ALIVE) || elapsed >= 300)) {
            printf("%lu ms: alim tamponlari bildiriliyor (ALIVE kesmesi %s)\n",
                   elapsed, (cause & INT_ALIVE) ? "geldi" : "gorulmedi");
            /* The firmware has set up its receive hardware by now. */
            FillReceiveRing(boot);
            MemoryBarrier();
            Wr(RFH_Q0_FRBDCB_WIDX_TRG, 8);
            ring_announced = TRUE;
        }
        if (cause & (INT_SW_ERR | INT_HW_ERR)) {
            printf("%lu ms: kart hata bildirdi, CSR_INT = 0x%08lx\n", elapsed,
                   cause);
            return FALSE;
        }
        closed = status[0] & (RX_RING_COUNT - 1);
        while (current != closed) {
            int alive = ReadBuffer((const UCHAR *)boot->rx_buffers.view +
                                       (size_t)current * RX_BUFFER_BYTES,
                                   (int)current);

            if (alive >= 0) {
                printf("%lu ms: ALIVE mesaji, durum 0x%04x\n", elapsed, alive);
                return alive == ALIVE_STATUS_OK;
            }
            current = (current + 1) % RX_RING_COUNT;
        }
        Sleep(1);
    }
    printf("2 saniye icinde ALIVE mesaji gelmedi.\n");
    return FALSE;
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
}

static HANDLE OpenProbe(void)
{
    WCHAR list[1024];
    int attempt;

    for (attempt = 0; attempt < 40; attempt++) {
        list[0] = L'\0';
        if (CM_Get_Device_Interface_ListW(
                (LPGUID)&GUID_DEVINTERFACE_AXPROBE, NULL, list,
                ARRAYSIZE(list),
                CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS &&
            list[0] != L'\0') {
            return CreateFileW(list, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                               OPEN_EXISTING, 0, NULL);
        }
        Sleep(250);
    }
    SetLastError(ERROR_FILE_NOT_FOUND);
    return INVALID_HANDLE_VALUE;
}

static int Fail(const char *why)
{
    printf("%s\nSONUC: BASARISIZ\n", why);
    return 1;
}

int main(int argc, char **argv)
{
    static FW_IMAGE fw;
    static BOOT boot;
    const char *error;
    ULONG raw_rev, rf_id, hw_rev, stopped = 0;
    DWORD got = 0;
    BOOL alive = FALSE;

    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) {
        printf("usage: fwboot <firmware file> [--dry]\n");
        return 2;
    }
    g_dry = argc > 2 && strcmp(argv[2], "--dry") == 0;

    error = FwLoad(argv[1], &fw);
    if (error != NULL) {
        printf("Firmware okunamadi: %s\n", error);
        return Fail("");
    }
    printf("Firmware: %s (LMAC %d, UMAC %d, sayfalama %d, phy 0x%08lx)\n",
           fw.version, fw.lmac_count, fw.umac_count, fw.paging_count,
           fw.phy_config);

    /* All memory is secured before the hardware is touched. */
    if (!AllocateBlocks() || !BuildBootMemory(&fw, &boot, 0x351)) {
        FreeBlocks();
        return Fail("Yukleme bellegi hazirlanamadi.");
    }
    printf("Yukleme bellegi hazir: %d. blokta %zu KB kullanildi, "
           "context 0x%llx\n", g_current_block + 1, g_used / 1024,
           (unsigned long long)boot.context.physical);
    if (g_dry) {
        FreeBlocks();
        printf("Kuru calisma bitti, donanima dokunulmadi.\n"
               "SONUC: BASARILI\n");
        return 0;
    }

    g_device = OpenProbe();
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
    printf("--- kart baslatiliyor ---\n");
    if (StartHardware()) {
        printf("--- firmware yukleniyor ---\n");
        if (KickFirmware(&boot, hw_rev, fw.phy_config)) {
            alive = WaitForAlive(&boot);
        }
        PrintState(alive ? "calisiyor" : "hata aninda", &boot);
    }

    printf("--- kart durduruluyor ---\n");
    if (DeviceIoControl(g_device, IOCTL_AXPROBE_STOP, NULL, 0, &stopped,
                        sizeof(stopped), &got, NULL)) {
        printf("DMA durdu: %s\n", stopped ? "evet" : "onay gelmedi, sifirlandi");
    } else {
        printf("Durdurma istegi basarisiz, hata %lu\n", GetLastError());
    }
    /* Closing the handle stops the chip once more, whatever happened above. */
    CloseHandle(g_device);
    Sleep(500);
    FreeBlocks();
    SetThreadExecutionState(ES_CONTINUOUS);

    printf(alive ? "SONUC: BASARILI\n" : "SONUC: BASARISIZ\n");
    return alive ? 0 : 1;
}
