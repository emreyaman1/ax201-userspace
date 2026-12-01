/* Shared between the driver and the user-mode tools. */
#pragma once

/* {8F3C1A52-6B7E-4D0B-9C55-2A1E7C9D4B10} */
DEFINE_GUID(GUID_DEVINTERFACE_AXPROBE,
    0x8f3c1a52, 0x6b7e, 0x4d0b, 0x9c, 0x55, 0x2a, 0x1e, 0x7c, 0x9d, 0x4b, 0x10);

/* In: ULONG register offset in BAR0. Out: ULONG value. */
#define IOCTL_AXPROBE_READ_REG \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)

/* In: AXPROBE_WRITE. */
#define IOCTL_AXPROBE_WRITE_REG \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)

/* Stops the chip's DMA and resets it. Out: ULONG, 1 if bus mastering was
 * confirmed stopped before the reset. The driver does the same by itself when
 * the handle is closed, including when the owning process dies. */
#define IOCTL_AXPROBE_STOP \
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

typedef struct _AXPROBE_WRITE {
    ULONG Offset;
    ULONG Value;
} AXPROBE_WRITE;

/* Control/status registers. Names follow Linux iwlwifi (iwl-csr.h). */
#define AXPROBE_CSR_HW_IF_CONFIG 0x000
#define AXPROBE_CSR_INT_MASK     0x00c
#define AXPROBE_CSR_RESET        0x020
#define AXPROBE_CSR_GP_CNTRL     0x024
#define AXPROBE_CSR_HW_REV       0x028
#define AXPROBE_CSR_HW_RF_ID     0x09c
