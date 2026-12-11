/*
 * axprobe: a UMDF 2 driver that maps BAR0 of an Intel AX201 and lets an
 * administrator read and write its registers. It takes no interrupts and sets
 * up no DMA itself; a user-mode tool may do so through the registers, so the
 * driver stops the chip whenever that tool's handle goes away.
 */
#include <windows.h>
#include <wdf.h>
#include <initguid.h>
#include "axprobe.h"

typedef struct _DEVICE_CONTEXT {
    PUCHAR Bar0;
    SIZE_T Bar0Length;
} DEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE EvtReleaseHardware;
EVT_WDF_DEVICE_D0_EXIT EvtD0Exit;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtIoDeviceControl;
EVT_WDF_FILE_CLEANUP EvtFileCleanup;

/* Bits of CSR_RESET and CSR_GP_CNTRL, named as in Linux iwlwifi. */
#define RESET_SW_RESET        0x00000080
#define RESET_MASTER_DISABLED 0x00000100
#define RESET_STOP_MASTER     0x00000200
#define GP_CNTRL_INIT_DONE    0x00000004

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;

    WDF_DRIVER_CONFIG_INIT(&config, EvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES,
                           &config, WDF_NO_HANDLE);
}

NTSTATUS EvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_QUEUE_CONFIG queue;
    WDF_FILEOBJECT_CONFIG file;
    WDFDEVICE device;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = EvtReleaseHardware;
    pnp.EvtDeviceD0Exit = EvtD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp);

    WDF_FILEOBJECT_CONFIG_INIT(&file, WDF_NO_EVENT_CALLBACK,
                               WDF_NO_EVENT_CALLBACK, EvtFileCleanup);
    WdfDeviceInitSetFileObjectConfig(DeviceInit, &file,
                                     WDF_NO_OBJECT_ATTRIBUTES);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DEVICE_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = EvtIoDeviceControl;
    status = WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES,
                              WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return WdfDeviceCreateDeviceInterface(device, &GUID_DEVINTERFACE_AXPROBE,
                                          NULL);
}

static ULONG ReadReg(WDFDEVICE device, ULONG offset)
{
    return WDF_READ_REGISTER_ULONG(
        device, (PULONG)(GetContext(device)->Bar0 + offset));
}

static void WriteReg(WDFDEVICE device, ULONG offset, ULONG value)
{
    WDF_WRITE_REGISTER_ULONG(
        device, (PULONG)(GetContext(device)->Bar0 + offset), value);
}

/* Ends all DMA: ask the chip to stop mastering the bus, then reset it. */
static ULONG StopChip(WDFDEVICE device)
{
    ULONG stopped = 0;
    int i;

    WriteReg(device, AXPROBE_CSR_INT_MASK, 0);
    WriteReg(device, AXPROBE_CSR_RESET,
             ReadReg(device, AXPROBE_CSR_RESET) | RESET_STOP_MASTER);
    for (i = 0; i < 100 && !stopped; i++) {
        stopped = (ReadReg(device, AXPROBE_CSR_RESET) &
                   RESET_MASTER_DISABLED) != 0;
        if (!stopped) {
            Sleep(1);
        }
    }
    WriteReg(device, AXPROBE_CSR_RESET,
             ReadReg(device, AXPROBE_CSR_RESET) | RESET_SW_RESET);
    Sleep(10);
    WriteReg(device, AXPROBE_CSR_GP_CNTRL,
             ReadReg(device, AXPROBE_CSR_GP_CNTRL) &
                 ~(ULONG)GP_CNTRL_INIT_DONE);
    return stopped;
}

NTSTATUS EvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw,
                            WDFCMRESLIST Translated)
{
    DEVICE_CONTEXT *context = GetContext(Device);
    ULONG i;

    UNREFERENCED_PARAMETER(Raw);

    /* The first memory resource is BAR0, the register window. */
    for (i = 0; i < WdfCmResourceListGetCount(Translated); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d =
            WdfCmResourceListGetDescriptor(Translated, i);
        PVOID base = NULL;
        NTSTATUS status;

        if (d == NULL || d->Type != CmResourceTypeMemory) {
            continue;
        }
        status = WdfDeviceMapIoSpace(Device, d->u.Memory.Start,
                                     d->u.Memory.Length, MmNonCached, &base);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        context->Bar0 = (PUCHAR)base;
        context->Bar0Length = d->u.Memory.Length;
        return STATUS_SUCCESS;
    }
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

NTSTATUS EvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    DEVICE_CONTEXT *context = GetContext(Device);

    UNREFERENCED_PARAMETER(Translated);

    if (context->Bar0 != NULL) {
        StopChip(Device);
        WdfDeviceUnmapIoSpace(Device, context->Bar0, context->Bar0Length);
        context->Bar0 = NULL;
        context->Bar0Length = 0;
    }
    return STATUS_SUCCESS;
}

/* Sleep, hibernation or removal: the DMA stops before the card loses power.
 * The program using it starts the card again afterwards. */
NTSTATUS EvtD0Exit(WDFDEVICE Device, WDF_POWER_DEVICE_STATE TargetState)
{
    UNREFERENCED_PARAMETER(TargetState);
    if (GetContext(Device)->Bar0 != NULL) {
        StopChip(Device);
    }
    return STATUS_SUCCESS;
}

VOID EvtFileCleanup(WDFFILEOBJECT FileObject)
{
    WDFDEVICE device = WdfFileObjectGetDevice(FileObject);

    if (GetContext(device)->Bar0 != NULL) {
        StopChip(device);
    }
}

static BOOLEAN IsRegister(const DEVICE_CONTEXT *context, ULONG offset)
{
    return context->Bar0 != NULL && (offset & 3) == 0 &&
           offset < context->Bar0Length &&
           context->Bar0Length - offset >= sizeof(ULONG);
}

VOID EvtIoDeviceControl(WDFQUEUE Queue, WDFREQUEST Request,
                        size_t OutputLength, size_t InputLength, ULONG Code)
{
    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    DEVICE_CONTEXT *context = GetContext(device);
    PVOID input = NULL;
    PVOID output = NULL;
    ULONG_PTR written = 0;
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;

    UNREFERENCED_PARAMETER(OutputLength);
    UNREFERENCED_PARAMETER(InputLength);

    if (Code == IOCTL_AXPROBE_READ_REG) {
        status = WdfRequestRetrieveInputBuffer(Request, sizeof(ULONG), &input,
                                               NULL);
        if (NT_SUCCESS(status)) {
            /* Input and output share one buffer: read the offset first. */
            ULONG offset = *(ULONG *)input;

            status = WdfRequestRetrieveOutputBuffer(Request, sizeof(ULONG),
                                                    &output, NULL);
            if (NT_SUCCESS(status)) {
                if (IsRegister(context, offset)) {
                    *(ULONG *)output = ReadReg(device, offset);
                    written = sizeof(ULONG);
                } else {
                    status = STATUS_INVALID_PARAMETER;
                }
            }
        }
    } else if (Code == IOCTL_AXPROBE_WRITE_REG) {
        status = WdfRequestRetrieveInputBuffer(Request, sizeof(AXPROBE_WRITE),
                                               &input, NULL);
        if (NT_SUCCESS(status)) {
            const AXPROBE_WRITE *w = (const AXPROBE_WRITE *)input;

            if (IsRegister(context, w->Offset)) {
                WriteReg(device, w->Offset, w->Value);
            } else {
                status = STATUS_INVALID_PARAMETER;
            }
        }
    } else if (Code == IOCTL_AXPROBE_STOP) {
        status = WdfRequestRetrieveOutputBuffer(Request, sizeof(ULONG),
                                                &output, NULL);
        if (NT_SUCCESS(status)) {
            if (context->Bar0 != NULL) {
                *(ULONG *)output = StopChip(device);
                written = sizeof(ULONG);
            } else {
                status = STATUS_DEVICE_NOT_READY;
            }
        }
    }
    WdfRequestCompleteWithInformation(Request, status, written);
}
