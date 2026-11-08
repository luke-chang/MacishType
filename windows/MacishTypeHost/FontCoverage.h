#pragma once

#include <functional>
#include <memory>
#include <thread>

#include "EventLoop.h"
#include "FontCoverageScan.h"

namespace MacishType::Windows {

// What the installed fonts can draw, read on a worker thread so the host
// starts without waiting on the fonts. Loop thread only.
class FontCoverage {
public:
    // `onScanned` runs on the loop thread with each scan's result in place.
    FontCoverage(EventLoop *loop,
                 std::function<void(const FontCoverageSnapshot &)> onScanned);
    ~FontCoverage();
    FontCoverage(const FontCoverage &) = delete;
    FontCoverage &operator=(const FontCoverage &) = delete;

    void Start();
    // Waits for a scan still running, so a caller never reads coverage that
    // has not been computed yet.
    const FontCoverageSnapshot &Snapshot();

private:
    void FinishScan();

    EventLoop *_loop;
    std::function<void(const FontCoverageSnapshot &)> _onScanned;
    FontCoverageSnapshot _snapshot;
    std::thread _worker;
    // Written by the worker, read once it has been joined.
    FontCoverageSnapshot _scanned;
    double _scanMilliseconds = 0;
    // A finished worker's post becomes a no-op once this is gone.
    std::shared_ptr<char> _alive = std::make_shared<char>('\0');
};

} // namespace MacishType::Windows
