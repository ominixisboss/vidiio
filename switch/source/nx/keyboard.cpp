// System on-screen keyboard (libnx swkbd) wrapper.
#include "keyboard.h"

#include <switch.h>

#include "core/edition.h"
#include "core/log.h"
#include "core/strutil.h"

#include <cstdio>
#include <new>
#include <string>

KeyboardResult showKeyboard(const std::string& guide, std::string& out, const std::string& initial) {
    char buf[0x200] = {0};

    applog::info("input", "keyboard: opening");
    // swkbdCreate() must come before swkbdConfigMakePresetDefault() and swkbdShow(): it sets
    // the config version and allocates the work buffer swkbdShow() hands to the applet. A
    // config without it has garbage here and crashes the app when the search bar opens.
    SwkbdConfig* kbd = new SwkbdConfig();
    Result rc = swkbdCreate(kbd, 0);
    if (R_FAILED(rc)) {
        delete kbd;
        char msg[80];
        std::snprintf(msg, sizeof(msg), "keyboard: swkbdCreate failed rc=0x%08X", static_cast<unsigned>(rc));
        applog::warn("input", msg);
        return KeyboardResult::Failed;
    }

    swkbdConfigMakePresetDefault(kbd);
    const std::string header = std::string(kAppName) + " Search";
    swkbdConfigSetHeaderText(kbd, header.c_str());
    swkbdConfigSetGuideText(kbd, guide.c_str());
    swkbdConfigSetStringLenMax(kbd, 100);
    if (!initial.empty()) swkbdConfigSetInitialText(kbd, initial.c_str());

    rc = swkbdShow(kbd, buf, sizeof(buf));
    swkbdClose(kbd);
    delete kbd;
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
        return KeyboardResult::Ok;
    }
    // libnx returns LibAppletBadExit when the viewer closes the keyboard: that is a cancel,
    // not a failure to open, so the app must not show its own keyboard.
    if (rc == MAKERESULT(Module_Libnx, LibnxError_LibAppletBadExit)) {
        applog::info("input", "keyboard: closed (cancelled)");
        return KeyboardResult::Cancelled;
    }
    char msg[64];
    std::snprintf(msg, sizeof(msg), "keyboard: failed rc=0x%08X", static_cast<unsigned>(rc));
    applog::warn("input", msg);
    return KeyboardResult::Failed;
}
