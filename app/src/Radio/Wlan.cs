using System.Runtime.InteropServices;

namespace Axdrop.Radio;

/// <summary>The little of Windows' WLAN API the card switch needs: which saved network is in use,
/// and joining it again at once instead of waiting for Windows to get round to it.</summary>
public static class Wlan
{
    private const int CurrentConnection = 7, Connected = 1;
    private const int InterfaceSize = 16 + 512 + 4, ListHeader = 8, NameOffset = 8;

    /// <summary>The name of the saved network a Wi-Fi adapter is on, or null.</summary>
    public static string? ConnectedProfile()
    {
        if (WlanOpenHandle(2, IntPtr.Zero, out _, out var handle) != 0) return null;
        try
        {
            if (WlanEnumInterfaces(handle, IntPtr.Zero, out var list) != 0) return null;
            try
            {
                for (var i = 0; i < Marshal.ReadInt32(list); i++)
                {
                    var item = list + ListHeader + i * InterfaceSize;
                    var adapter = Marshal.PtrToStructure<Guid>(item);
                    if (WlanQueryInterface(handle, ref adapter, CurrentConnection, IntPtr.Zero, out _, out var data, IntPtr.Zero) != 0)
                        continue;
                    var name = Marshal.ReadInt32(data) == Connected ? Marshal.PtrToStringUni(data + NameOffset) : null;
                    WlanFreeMemory(data);
                    if (name is { Length: > 0 }) return name;
                }
                return null;
            }
            finally
            {
                WlanFreeMemory(list);
            }
        }
        finally
        {
            WlanCloseHandle(handle, IntPtr.Zero);
        }
    }

    /// <summary>Asks Windows to join `profile` on `adapter`. False while Windows cannot be asked.</summary>
    public static bool Connect(Guid adapter, string profile)
    {
        if (WlanOpenHandle(2, IntPtr.Zero, out _, out var handle) != 0) return false;
        try
        {
            var how = new Parameters { Profile = profile, BssType = 3 /* any */ };
            return WlanConnect(handle, ref adapter, ref how, IntPtr.Zero) == 0;
        }
        finally
        {
            WlanCloseHandle(handle, IntPtr.Zero);
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Parameters
    {
        public int Mode;        // 0: a saved profile
        [MarshalAs(UnmanagedType.LPWStr)] public string Profile;
        public IntPtr Ssid, Bssids;
        public int BssType;
        public uint Flags;
    }

    [DllImport("wlanapi.dll")]
    private static extern int WlanOpenHandle(uint version, IntPtr reserved, out uint negotiated, out IntPtr handle);
    [DllImport("wlanapi.dll")]
    private static extern int WlanCloseHandle(IntPtr handle, IntPtr reserved);
    [DllImport("wlanapi.dll")]
    private static extern int WlanEnumInterfaces(IntPtr handle, IntPtr reserved, out IntPtr list);
    [DllImport("wlanapi.dll")]
    private static extern int WlanQueryInterface(IntPtr handle, ref Guid adapter, int opcode, IntPtr reserved,
                                                 out int size, out IntPtr data, IntPtr valueType);
    [DllImport("wlanapi.dll")]
    private static extern int WlanConnect(IntPtr handle, ref Guid adapter, ref Parameters parameters, IntPtr reserved);
    [DllImport("wlanapi.dll")]
    private static extern void WlanFreeMemory(IntPtr memory);
}
