// System on-screen keyboard (libnx swkbd) wrapper.
#pragma once

#include <string>

// Opens the Switch software keyboard with a guide line. Returns true when the user
// confirmed text; out receives the trimmed text (never empty on success).
bool showKeyboard(const std::string& guide, std::string& out);
