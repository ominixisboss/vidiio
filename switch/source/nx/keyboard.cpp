// System on-screen keyboard (libnx swkbd) wrapper.
#include "keyboard.h"

#include <switch.h>

#include "core/log.h"
#include "core/strutil.h"

#include <cstdio>
#include <string>

bool showKeyboard(const std::string& guide, std::string& out, const std::string& initial) {
    SwkbdConfig kbd;
    char buf[0x200] = {0};

    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, "Vidiio Search");
    swkbdConfigSetGuideText(&kbd, guide.c_str());
    swkbdConfigSetStringLenMax(&kbd, 100);
    if (!initial.empty()) swkbdConfigSetInitialText(&kbd, initial.c_str());

    applog::info("input", "keyboard: opening");
    const Result rc = swkbdShow(&kbd, buf, sizeof(buf));
    if (R_SUCCEEDED(rc)) {
        buf[sizeof(buf) - 1] = '\0';
        std::string text;
        for (const char* p = buf; *p; ++p) {
            const unsigned char c = static_cast<unsigned char>(*p);
            if (c >= 0x20) text.push_back(*p);  // drop control characters (CR/LF/TAB)
        }
        out = strutil::trim(text);
        char msg[64];
        std::snprintf(msg, sizeof(msg), "keyboard: closed ok (%u chars)", static_cast<unsigned>(out.size()));
        applog::info("input", msg);
        return !out.empty();
    }
    char msg[64];
    std::snprintf(msg, sizeof(msg), "keyboard: failed rc=0x%08X", static_cast<unsigned>(rc));
    applog::warn("input", msg);
    return false;
}
