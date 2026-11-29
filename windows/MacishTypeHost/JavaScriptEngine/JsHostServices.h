#pragma once

namespace MacishType::Windows {

class FontCoverage;

// Process-wide; call once before any jshost use.
void InstallJsHostServices();
// Gives engines `coverage`, which outlives them. Until then, every code
// point counts as covered.
void ConnectFontCoverage(FontCoverage &coverage);
// Hands the new coverage to the loaded engines, whose listeners run before
// it returns. Not from inside a JS call.
void NotifyFontCoverageChanged();

} // namespace MacishType::Windows
