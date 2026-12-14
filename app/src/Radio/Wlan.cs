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
    public sealed record Joined(string Profile, byte[] AccessPoint, Guid Adapter);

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
                    if (name is { Length: > 0 }) return new Joined(name, point, adapter);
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

    /// <summary>Whether `adapter` has heard that access point lately; a request for one it has
    /// not is refused. Without an address, whether it has heard anything. Asks for a scan if not.</summary>
    public static bool Hears(Guid adapter, byte[]? accessPoint)
    {
        const int entry = 360, address = 40;    // WLAN_BSS_ENTRY, after the name (36) and the phy (4)
        if (WlanOpenHandle(2, IntPtr.Zero, out _, out var handle) != 0) return false;
        try
        {
            if (WlanGetNetworkBssList(handle, ref adapter, IntPtr.Zero, 3, false, IntPtr.Zero, out var list) != 0) return false;
            try
            {
                var heard = new byte[6];
                for (var i = 0; i < Marshal.ReadInt32(list, 4); i++)
                {
                    Marshal.Copy(list + ListHeader + i * entry + address, heard, 0, heard.Length);
                    if (accessPoint is null || heard.AsSpan().SequenceEqual(accessPoint)) return true;
                }
                return false;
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

    public static void Scan(Guid adapter)
    {
        if (WlanOpenHandle(2, IntPtr.Zero, out _, out var handle) != 0) return;
        _ = WlanScan(handle, ref adapter, IntPtr.Zero, IntPtr.Zero, IntPtr.Zero);
        WlanCloseHandle(handle, IntPtr.Zero);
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
            var underWay = false;
            while (clock.Elapsed < TimeSpan.FromSeconds(8))
            {
                Thread.Sleep(50);
                if (WlanQueryInterface(handle, ref adapter, InterfaceStateOf, IntPtr.Zero, out _, out var data, IntPtr.Zero) != 0)
                    continue;
                var state = Marshal.ReadInt32(data);
                WlanFreeMemory(data);
                if (state == Connected) return true;
                // Windows stays "disconnected" for seconds while it looks for the network: a new
                // request made then would only cancel this one.
                if (state != Disconnected) underWay = true;
                else if (underWay || clock.Elapsed > TimeSpan.FromSeconds(5)) return false;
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
    private static extern int WlanGetNetworkBssList(IntPtr handle, ref Guid adapter, IntPtr ssid, int bssType,
                                                    [MarshalAs(UnmanagedType.Bool)] bool secured, IntPtr reserved, out IntPtr list);
    [DllImport("wlanapi.dll")]
    private static extern void WlanFreeMemory(IntPtr memory);
}
