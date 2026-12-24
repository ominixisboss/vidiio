// System on-screen keyboard (libnx swkbd) wrapper.
#pragma once

#include <string>

// Opens the Switch software keyboard. guide is the hint line, initial is the text already in
// the field (may be empty). Returns true and sets out when the user confirmed a non-empty string.
bool showKeyboard(const std::string& guide, std::string& out, const std::string& initial = std::string());
