#include "FontCoverage.h"

#include <chrono>
#include <utility>

#include "../Common/Log.h"

namespace MacishType::Windows {

FontCoverage::FontCoverage(
    EventLoop *loop,
    std::function<void(const FontCoverageSnapshot &)> onScanned)
    : _loop(loop), _onScanned(std::move(onScanned)) {}

FontCoverage::~FontCoverage() {
    _alive.reset();
    if (_worker.joinable()) {
        _worker.join();
    }
}

void FontCoverage::Start() {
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

const FontCoverageSnapshot &FontCoverage::Snapshot() {
    FinishScan();
    return _snapshot;
}

void FontCoverage::FinishScan() {
    if (!_worker.joinable()) {
        return;
    }
    _worker.join();
    _snapshot = std::move(_scanned);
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
    _onScanned(_snapshot);
}

} // namespace MacishType::Windows
