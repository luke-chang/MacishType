#pragma once

namespace MacishType::Windows {

// Routes the debug CRT's own failure reports — /RTC1's runtime checks, the
// STL's _ITERATOR_DEBUG_LEVEL assertions, _ASSERTE, the debug heap — to the
// MACISHTYPE_* facade. Their default destination is a message box, which a
// TIP raises inside whatever application has the focus.
//
// Call once per module, where the log sink is installed. A release CRT
// raises none of these.
void RouteCrtReportsToLog();

} // namespace MacishType::Windows
