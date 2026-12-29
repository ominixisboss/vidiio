// System on-screen keyboard (libnx swkbd) wrapper.
#pragma once

#include <string>

// Result of opening the Switch software keyboard.
enum class KeyboardResult {
    Ok,        // the viewer confirmed; out holds the text (may be empty)
    Cancelled, // the viewer closed the keyboard without confirming
    Failed,    // the keyboard applet could not open (for example in applet mode)
};

// Opens the Switch software keyboard. guide is the hint line, initial is the text already in
// the field (may be empty). Returns Ok and sets out when the viewer confirmed.
KeyboardResult showKeyboard(const std::string& guide, std::string& out,
                            const std::string& initial = std::string());
