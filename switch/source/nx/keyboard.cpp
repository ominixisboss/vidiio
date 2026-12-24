// System on-screen keyboard (libnx swkbd) wrapper.
#include "keyboard.h"

#include <switch.h>

#include "core/strutil.h"

bool showKeyboard(const std::string& guide, std::string& out) {
    SwkbdConfig kbd;
    char buf[0x200] = {0};

    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetGuideText(&kbd, guide.c_str());
    Result rc = swkbdShow(&kbd, buf, sizeof(buf) - 1);
    if (R_SUCCEEDED(rc)) {
        buf[sizeof(buf) - 1] = '\0';
        out = strutil::trim(std::string(buf));
        return !out.empty();
    }
    return false;
}
