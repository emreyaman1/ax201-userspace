/* Reads the identification registers through the axprobe driver. */
#include <windows.h>
#include <winioctl.h>
#include <cfgmgr32.h>
#include <initguid.h>
#include <stdio.h>
#include "axprobe.h"

static HANDLE OpenProbe(void)
{
    WCHAR list[1024];
    int attempt;

    /* The device interface appears a moment after the driver starts. */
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

int main(void)
{
    static const struct { const char *name; ULONG offset; } registers[] = {
        { "HW_IF_CONFIG", AXPROBE_CSR_HW_IF_CONFIG },
        { "GP_CNTRL    ", AXPROBE_CSR_GP_CNTRL },
        { "HW_REV      ", AXPROBE_CSR_HW_REV },
        { "HW_RF_ID    ", AXPROBE_CSR_HW_RF_ID },
    };
    HANDLE probe = OpenProbe();
    int failed = 0;
    size_t i;

    if (probe == INVALID_HANDLE_VALUE) {
        printf("SONUC: surucu acilamadi, Windows hatasi %lu\n", GetLastError());
        return 1;
    }
    for (i = 0; i < ARRAYSIZE(registers); i++) {
        ULONG offset = registers[i].offset;
        ULONG value = 0;
        DWORD got = 0;

        if (!DeviceIoControl(probe, IOCTL_AXPROBE_READ_REG, &offset,
                             sizeof(offset), &value, sizeof(value), &got,
                             NULL) || got != sizeof(value)) {
            printf("%s okunamadi, Windows hatasi %lu\n", registers[i].name,
                   GetLastError());
            failed = 1;
            continue;
        }
        printf("%s (0x%03lx) = 0x%08lx\n", registers[i].name, offset, value);
        /* All ones means the bus read did not reach the device. */
        if (value == 0xffffffff) {
            failed = 1;
        }
    }
    CloseHandle(probe);
    printf(failed ? "SONUC: BASARISIZ\n" : "SONUC: BASARILI\n");
    return failed;
}
