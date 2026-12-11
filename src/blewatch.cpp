/*
 * blewatch: says when an iPhone nearby has its AirDrop share sheet open. The
 * phone then sends a Bluetooth Low Energy advertisement with Apple's
 * identifier and the message type 5 (AirDrop); each time one is heard, at most
 * once a second, a line "AIRDROP <signal in dBm>" goes to standard output. The
 * link (linkmode.h) then listens on AWDL's channel in time. Bluetooth has its
 * own radio and driver: this works whatever the Wi-Fi card is doing.
 *
 *   blewatch           until standard input closes
 *   blewatch --diag    also "APPLE <type>" for the other Apple messages, once
 *                      each (types only, never their contents)
 */
#include <windows.h>
#include <cstdio>
#include <atomic>
#include <set>
#include <thread>
#include <vector>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace winrt;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Storage::Streams;

static const uint16_t APPLE = 0x004c;
static const int NEAR_DBM = -80;        /* a phone behind a wall is ignored */

static std::atomic<ULONGLONG> g_said;
static bool g_diag;
static std::set<int> g_types;
static SRWLOCK g_lock = SRWLOCK_INIT;

static void Say(const char *line)
{
    AcquireSRWLockExclusive(&g_lock);
    fputs(line, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    ReleaseSRWLockExclusive(&g_lock);
}

/* Apple's data is a list of (type, length, bytes). */
static void Heard(BluetoothLEAdvertisementReceivedEventArgs const &args)
{
    int16_t dbm = args.RawSignalStrengthInDBm();

    for (auto const &item : args.Advertisement().ManufacturerData()) {
        if (item.CompanyId() != APPLE) {
            continue;
        }
        IBuffer data = item.Data();
        std::vector<uint8_t> bytes(data.Length());

        if (bytes.empty()) {
            continue;
        }
        DataReader::FromBuffer(data).ReadBytes(bytes);
        for (size_t at = 0; at + 2 <= bytes.size(); at += 2 + bytes[at + 1]) {
            uint8_t type = bytes[at];

            if (g_diag) {
                bool fresh;

                AcquireSRWLockExclusive(&g_lock);
                fresh = g_types.insert(type).second;
                ReleaseSRWLockExclusive(&g_lock);
                if (fresh) {
                    char line[32];

                    sprintf_s(line, "APPLE %u", type);
                    Say(line);
                }
            }
            if (type == 0x05 && dbm >= NEAR_DBM) {
                ULONGLONG now = GetTickCount64();
                ULONGLONG before = g_said.load();

                if (now - before >= 1000 &&
                    g_said.compare_exchange_strong(before, now)) {
                    char line[32];

                    sprintf_s(line, "AIRDROP %d", dbm);
                    Say(line);
                }
            }
        }
    }
}

int main(int argc, char **argv)
{
    g_diag = argc > 1 && strcmp(argv[1], "--diag") == 0;
    init_apartment();

    BluetoothLEAdvertisementWatcher watcher;
    std::atomic<bool> stopped{ false };
    std::atomic<int> error{ 0 };

    watcher.ScanningMode(BluetoothLEScanningMode::Active);
    watcher.Received([](auto const &, auto const &args) {
        try {
            Heard(args);
        } catch (hresult_error const &) {
        }
    });
    watcher.Stopped([&](auto const &,
                        BluetoothLEAdvertisementWatcherStoppedEventArgs const &args) {
        error = static_cast<int>(args.Error());
        stopped = true;
    });

    /* The parent closes our input when it is done with us. */
    std::atomic<bool> done{ false };
    std::thread input([&] {
        while (fgetc(stdin) != EOF) {
        }
        done = true;
    });

    bool running = false;
    ULONGLONG retry = 0;

    while (!done) {
        if (!running && GetTickCount64() >= retry) {
            try {
                stopped = false;
                watcher.Start();
                running = true;
                Say("BLE listening");
            } catch (hresult_error const &failure) {
                char line[64];

                sprintf_s(line, "BLE unavailable 0x%08x",
                          static_cast<unsigned>(failure.code()));
                Say(line);
                retry = GetTickCount64() + 15000;
            }
        }
        if (running && stopped) {
            char line[64];

            sprintf_s(line, "BLE stopped %d", error.load());
            Say(line);              /* Bluetooth off, say: try again later */
            running = false;
            retry = GetTickCount64() + 15000;
        }
        Sleep(200);
    }
    if (running) {
        watcher.Stop();
    }
    input.join();
    return 0;
}
