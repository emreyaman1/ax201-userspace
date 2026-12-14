using System.Diagnostics;
using System.Runtime.InteropServices;

namespace Axdrop.Radio;

/// <summary>The little of Windows' WLAN API the card switch needs: which saved network and access
/// point are in use, and joining them again at once instead of waiting for Windows to.</summary>
public static class Wlan
{
    private const int InterfaceStateOf = 6, CurrentConnection = 7, Connected = 1, Disconnected = 4;
    private const int InterfaceSize = 16 + 512 + 4, ListHeader = 8, NameOffset = 8;
    // After the state and mode (8), the name (512), the network's name (36) and its kind (4).
    private const int AccessPointOffset = 560;

    /// <summary>A saved network and the access point (6 bytes) of it that is in use.</summary>
    public sealed record Joined(string Profile, byte[] AccessPoint);

    /// <summary>What a Wi-Fi adapter is on, or null.</summary>
    public static Joined? Current()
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
                    var point = new byte[6];
                    if (name is not null) Marshal.Copy(data + AccessPointOffset, point, 0, point.Length);
                    WlanFreeMemory(data);
                    if (name is { Length: > 0 }) return new Joined(name, point);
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

    /// <summary>Asks Windows to join `profile` on `adapter`, on that access point if one is given,
    /// and waits for the outcome. False when it did not come to a connection.</summary>
    public static bool Join(Guid adapter, string profile, byte[]? accessPoint)
    {
        if (WlanOpenHandle(2, IntPtr.Zero, out _, out var handle) != 0) return false;
        var list = IntPtr.Zero;
        try
        {
            if (accessPoint is { Length: 6 })
            {
                // DOT11_BSSID_LIST with one entry: an NDIS object header, two counts, the address.
                list = Marshal.AllocHGlobal(20);
                Marshal.WriteInt32(list, 0, 0x80 | (1 << 8) | (20 << 16));
                Marshal.WriteInt32(list, 4, 1);
                Marshal.WriteInt32(list, 8, 1);
                Marshal.Copy(accessPoint, 0, list + 12, 6);
            }
            var how = new Parameters { Profile = profile, Bssids = list, BssType = 3 /* any */ };
            if (WlanConnect(handle, ref adapter, ref how, IntPtr.Zero) != 0)
            {
                _ = WlanScan(handle, ref adapter, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
                return false;
            }
            var clock = Stopwatch.StartNew();
            while (clock.Elapsed < TimeSpan.FromSeconds(6))
            {
                Thread.Sleep(50);
                if (WlanQueryInterface(handle, ref adapter, InterfaceStateOf, IntPtr.Zero, out _, out var data, IntPtr.Zero) != 0)
                    continue;
                var state = Marshal.ReadInt32(data);
                WlanFreeMemory(data);
                if (state == Connected) return true;
                // It takes a moment to leave this state; still in it after that, the attempt is over.
                if (state == Disconnected && clock.Elapsed > TimeSpan.FromMilliseconds(600))
                {
                    _ = WlanScan(handle, ref adapter, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
                    return false;
                }
            }
            return false;
        }
        finally
        {
            if (list != IntPtr.Zero) Marshal.FreeHGlobal(list);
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
    private static extern int WlanScan(IntPtr handle, ref Guid adapter, IntPtr ssid, IntPtr data, IntPtr reserved);
    [DllImport("wlanapi.dll")]
    private static extern void WlanFreeMemory(IntPtr memory);
}
