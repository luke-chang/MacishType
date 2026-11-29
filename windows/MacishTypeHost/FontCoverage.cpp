#include "FontCoverage.h"

#include <chrono>
#include <utility>

#include "../Common/Log.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_CurrentVersionKeyPath[] =
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
constexpr wchar_t c_FontsKeyPath[] =
    L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts";
// The registry changes before DirectWrite sees the font, by over a second.
constexpr auto c_SettleDelay = std::chrono::seconds(2);
constexpr auto c_RecheckDelay = std::chrono::seconds(5);

// A user who has never installed a font may have no Fonts key, and it is
// Windows' to create: its parent then tells when one appears.
LSTATUS WatchFontsKey(HKEY root, RegistryKey &key, HANDLE event) {
    constexpr DWORD c_NotifyFilter = REG_NOTIFY_CHANGE_NAME |
                                     REG_NOTIFY_CHANGE_LAST_SET |
                                     REG_NOTIFY_THREAD_AGNOSTIC;
    LSTATUS status = ERROR_SUCCESS;
    key = RegistryKey::Open(root, c_FontsKeyPath, KEY_NOTIFY, &status);
    if (status == ERROR_FILE_NOT_FOUND) {
        key = RegistryKey::Open(root, c_CurrentVersionKeyPath, KEY_NOTIFY,
                                &status);
    }
    if (!key) {
        return status;
    }
    return RegNotifyChangeKeyValue(key.Get(), FALSE, c_NotifyFilter, event,
                                   TRUE);
}

} // namespace

FontCoverage::FontCoverage(EventLoop *loop, InstalledHandler onInstalled)
    : _loop(loop), _onInstalled(std::move(onInstalled)),
      _userFonts(
          loop, "the user's fonts key",
          [](RegistryKey &key, HANDLE event) {
              return WatchFontsKey(HKEY_CURRENT_USER, key, event);
          },
          [this] { OnFontsChanged(); }),
      _machineFonts(
          loop, "the machine's fonts key",
          [](RegistryKey &key, HANDLE event) {
              return WatchFontsKey(HKEY_LOCAL_MACHINE, key, event);
          },
          [this] { OnFontsChanged(); }) {}

FontCoverage::~FontCoverage() {
    _alive.reset();
    if (_worker.joinable()) {
        _worker.join();
    }
}

void FontCoverage::Start() {
    // Watched before the scan reads, so a change landing in between counts.
    bool userWatched = _userFonts.Start();
    bool machineWatched = _machineFonts.Start();
    if (!userWatched || !machineWatched) {
        MACISHTYPE_NOTICE() << "font changes apply after a restart";
    }
    StartScan();
}

const FontCoverageSnapshot &FontCoverage::Snapshot() {
    if (!_scannedOnce) {
        FinishScan();
    }
    return _snapshot;
}

void FontCoverage::OnFontsChanged() {
    _recheckDue = true;
    ScheduleSettledScan();
}

void FontCoverage::ScheduleSettledScan() {
    _settling = true;
    _nextScan = _loop->PostDelayed(c_SettleDelay, [this] {
        _settling = false;
        StartScan();
    });
}

void FontCoverage::StartScan() {
    if (_worker.joinable()) {
        ScheduleSettledScan();
        return;
    }
    _worker = std::thread([this, alive = std::weak_ptr<char>(_alive)] {
        auto start = std::chrono::steady_clock::now();
        _scanned = ScanFontCoverage();
        _scanMilliseconds = std::chrono::duration<double, std::milli>(
                                std::chrono::steady_clock::now() - start)
                                .count();
        _loop->Post([this, alive] {
            if (!alive.expired()) {
                FinishScan();
            }
        });
    });
}

void FontCoverage::FinishScan() {
    if (!_worker.joinable()) {
        return;
    }
    _worker.join();
    FontCoverageSnapshot scanned = std::move(_scanned);
    if (!_scannedOnce) {
        _scannedOnce = true;
        Install(std::move(scanned), false);
    } else if (scanned.Failed()) {
        MACISHTYPE_NOTICE() << "could not read the installed fonts again; "
                               "keeping the coverage from the last scan";
    } else if (bool bitmapChanged = scanned.planes != _snapshot.planes;
               bitmapChanged || !SameFontSupplement(*scanned.supplement,
                                                    *_snapshot.supplement)) {
        Install(std::move(scanned), bitmapChanged);
    } else {
        MACISHTYPE_INFO() << "font scan found the coverage unchanged";
    }
    if (_recheckDue && !_settling) {
        _recheckDue = false;
        _nextScan = _loop->PostDelayed(c_RecheckDelay, [this] { StartScan(); });
    }
}

void FontCoverage::Install(FontCoverageSnapshot snapshot, bool bitmapChanged) {
    _snapshot = std::move(snapshot);
    if (_snapshot.Failed()) {
        MACISHTYPE_NOTICE() << "could not read the installed fonts; "
                               "candidates are not filtered by font";
    } else {
        size_t ranges = 0;
        for (const FontSupplementFamily &family : *_snapshot.supplement) {
            ranges += family.ranges.size();
        }
        MACISHTYPE_INFO() << "font coverage: " << _snapshot.codePoints
                          << " code points, supplement of "
                          << _snapshot.supplement->size() << " families and "
                          << ranges << " ranges, "
                          << static_cast<int>(_scanMilliseconds) << " ms";
    }
    _onInstalled(_snapshot, bitmapChanged);
}

} // namespace MacishType::Windows
