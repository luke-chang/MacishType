#pragma once

namespace MacishType::Windows {

class FontCoverage;

// Process-wide; call once before any jshost use.
void InstallJsHostServices();
// Gives engines `coverage`, which outlives them. Until then, every code
// point counts as covered.
void ConnectFontCoverage(FontCoverage &coverage);

} // namespace MacishType::Windows
