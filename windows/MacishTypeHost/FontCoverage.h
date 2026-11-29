#pragma once

#include <functional>
#include <memory>
#include <thread>

#include "EventLoop.h"
#include "FontCoverageScan.h"
#include "RegistryWatcher.h"

namespace MacishType::Windows {

// What the installed fonts can draw, read on a worker thread so the host
// starts without waiting on the fonts, and read again when the fonts change.
// Loop thread only.
class FontCoverage {
public:
    // `onInstalled` runs on the loop thread with each new snapshot in place,
    // never from inside Snapshot() except for the first. `bitmapChanged` is
    // whether the bitmap differs from the one before; false for the first.
    using InstalledHandler =
        std::function<void(const FontCoverageSnapshot &, bool bitmapChanged)>;

    FontCoverage(EventLoop *loop, InstalledHandler onInstalled);
    ~FontCoverage();
    FontCoverage(const FontCoverage &) = delete;
    FontCoverage &operator=(const FontCoverage &) = delete;

    void Start();
    // Waits for the first scan if it is still running, so a caller never
    // reads coverage that has not been computed yet.
    const FontCoverageSnapshot &Snapshot();

private:
    void OnFontsChanged();
    void ScheduleSettledScan();
    void StartScan();
    void FinishScan();
    void Install(FontCoverageSnapshot snapshot, bool bitmapChanged);

    EventLoop *_loop;
    InstalledHandler _onInstalled;
    FontCoverageSnapshot _snapshot;
    bool _scannedOnce = false;
    std::thread _worker;
    // Written by the worker, read once it has been joined.
    FontCoverageSnapshot _scanned;
    double _scanMilliseconds = 0;
    // DirectWrite can lag the registry, even for only some of a batch of
    // fonts, so each change is scanned once more a little later.
    bool _recheckDue = false;
    // `_nextScan` is the wait for a change to settle, which a recheck must
    // not replace.
    bool _settling = false;
    EventLoop::Handle _nextScan;
    RegistryWatcher _userFonts;
    RegistryWatcher _machineFonts;
    // A finished worker's post becomes a no-op once this is gone.
    std::shared_ptr<char> _alive = std::make_shared<char>('\0');
};

} // namespace MacishType::Windows
