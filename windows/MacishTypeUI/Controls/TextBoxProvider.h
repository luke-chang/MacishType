#pragma once

#include "TextBox.h"

namespace MacishType::Windows {

// Answers UI Automation for a text box's edit window when the edit's own
// answer would be wrong; false leaves the message to the edit.
bool TextBoxGetObject(TextBox *box, WPARAM wParam, LPARAM lParam,
                      LRESULT &result);
void RaiseNumberChanged(TextBox *box, double before, double after);

} // namespace MacishType::Windows
