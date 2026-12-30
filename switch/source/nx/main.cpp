// Vidiio for Nintendo Switch: entry point.
// The same file builds the Switch-only Vidiio Anime NRO (see core/edition.h).
// SDL2 window + renderer, libnx platform init, and the main loop.

#include "app.h"

#include "core/edition.h"
#include "core/log.h"
#include "sdmigrate.h"

#include <SDL2/SDL.h>
#include <switch.h>

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    // Diagnostics go to the SD card. A failed run leaves the log there for reporting.
    // Every app file lives in sdmc:/switch/vidiio/. Create the folder and move files that
    // older builds left directly in sdmc:/switch/ before the log opens there.
    const std::string moved = sdmigrate::run();

    const bool logOpen = applog::openFile(kLogPath);
    applog::info("main", std::string("=== ") + kAppName + " for Nintendo Switch 1.0.0 starting ===");
    applog::info("storage", std::string("data folder: ") + kDataDir);
    if (!moved.empty()) applog::info("storage", moved);
    if (!logOpen) std::printf("could not open %s\n", kLogPath);

    // Launch context: applet mode (Album icon) has much less RAM than application mode.
    const AppletType appletType = appletGetAppletType();
    const char* modeName = "unknown";
    switch (appletType) {
        case AppletType_Application: modeName = "Application (full memory)"; break;
        case AppletType_SystemApplication: modeName = "SystemApplication"; break;
        case AppletType_SystemApplet: modeName = "SystemApplet"; break;
        case AppletType_LibraryApplet: modeName = "LibraryApplet (applet mode, less memory)"; break;
        case AppletType_OverlayApplet: modeName = "OverlayApplet"; break;
        default: break;
    }
    const u32 hosVer = hosversionGet();
    applog::info("main", std::string("mode=") + modeName + " | HOS " +
                             std::to_string(HOSVER_MAJOR(hosVer)) + "." +
                             std::to_string(HOSVER_MINOR(hosVer)) + "." +
                             std::to_string(HOSVER_MICRO(hosVer)) + " | Atmosphere " +
                             (hosversionIsAtmosphere() ? "yes" : "no"));

    // Romfs holds the bundled font (romfs:/font.ttf).
    Result romfsRc = romfsInit();
    applog::info("main", std::string("romfsInit: ") + (R_SUCCEEDED(romfsRc) ? "ok" : "failed") +
                            " (" + std::to_string(romfsRc) + ")");

    // libcurl and the torrent engine need the BSD socket service. socketInitializeDefault()
    // gives the whole process about 2.3 MB of socket buffers; the torrent engine (dozens of
    // peer sockets, trackers and the local HTTP server) runs out of that pool, and socket()
    // then fails with ENOBUFS. Use a larger pool and more IPC sessions, with smaller
    // fallbacks when the memory cannot be allocated.
    struct SocketProfile {
        unsigned int tcp_tx_buf_size;
        unsigned int tcp_rx_buf_size;
        unsigned int tcp_tx_buf_max_size;
        unsigned int tcp_rx_buf_max_size;
        unsigned int udp_tx_buf_size;
        unsigned int udp_rx_buf_size;
        unsigned int sb_efficiency;
        unsigned int sessions;
    };
    static const SocketProfile kSocketProfiles[] = {
        // About 14 MB: enough for 30+ peer sockets, trackers and mpv's local HTTP connection.
        {0x4000, 0x40000, 0x10000, 0x180000, 0x4000, 0x20000, 8, 16},
        // About 2.6 MB, if the big pool cannot be allocated.
        {0x4000, 0x8000, 0x10000, 0x80000, 0x4000, 0x10000, 4, 8},
        // libnx default (about 2.3 MB).
        {0x8000, 0x10000, 0x40000, 0x40000, 0x2400, 0xA500, 4, 3},
    };
    bool sockOk = false;
    Result sockRc = 1;
    for (const SocketProfile& p : kSocketProfiles) {
        SocketInitConfig cfg = *socketGetDefaultInitConfig();
        cfg.tcp_tx_buf_size = p.tcp_tx_buf_size;
        cfg.tcp_rx_buf_size = p.tcp_rx_buf_size;
        cfg.tcp_tx_buf_max_size = p.tcp_tx_buf_max_size;
        cfg.tcp_rx_buf_max_size = p.tcp_rx_buf_max_size;
        cfg.udp_tx_buf_size = p.udp_tx_buf_size;
        cfg.udp_rx_buf_size = p.udp_rx_buf_size;
        cfg.sb_efficiency = p.sb_efficiency;
        cfg.num_bsd_sessions = p.sessions;
        cfg.bsd_service_type = BsdServiceType_User;
        // Same size formula as libnx's bsdInitialize().
        const unsigned int txMax = p.tcp_tx_buf_max_size ? p.tcp_tx_buf_max_size : p.tcp_tx_buf_size;
        const unsigned int rxMax = p.tcp_rx_buf_max_size ? p.tcp_rx_buf_max_size : p.tcp_rx_buf_size;
        const unsigned int sum = (txMax + rxMax + p.udp_tx_buf_size + p.udp_rx_buf_size + 0xFFFu) & ~0xFFFu;
        const unsigned int poolKb = (p.sb_efficiency * sum) / 1024;
        sockRc = socketInitialize(&cfg);
        if (R_SUCCEEDED(sockRc)) {
            sockOk = true;
            applog::info("main", "socketInitialize: ok (pool " + std::to_string(poolKb) + " KB, sessions " +
                                     std::to_string(p.sessions) + ", sb_efficiency " +
                                     std::to_string(p.sb_efficiency) + ")");
            break;
        }
        applog::warn("main", "socketInitialize: failed (" + std::to_string(sockRc) + ") for pool " +
                                 std::to_string(poolKb) + " KB, trying a smaller pool");
    }
    if (!sockOk) {
        applog::error("main", "socketInitialize: failed (" + std::to_string(sockRc) +
                                  "), network and torrents will not work");
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) != 0) {
        applog::error("main", std::string("SDL_Init failed: ") + SDL_GetError());
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        socketExit();
        romfsExit();
        applog::info("main", "exit 1");
        applog::close();
        return 1;
    }
    applog::info("main", "SDL_Init ok");

    SDL_Window* window = SDL_CreateWindow(kAppName, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                                          SDL_WINDOW_SHOWN);
    if (!window) {
        applog::error("main", std::string("SDL_CreateWindow failed: ") + SDL_GetError());
        std::printf("SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        socketExit();
        romfsExit();
        applog::info("main", "exit 1");
        applog::close();
        return 1;
    }
    applog::info("main", "window created: 1280x720");

    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (renderer) {
        applog::info("main", "renderer: accelerated + vsync");
    } else {
        applog::warn("main", std::string("accelerated renderer failed (") + SDL_GetError() +
                                 "), trying software");
        renderer = SDL_CreateRenderer(window, -1, 0);
        if (renderer) applog::info("main", "renderer: software fallback");
    }
    if (!renderer) {
        applog::error("main", std::string("SDL_CreateRenderer failed: ") + SDL_GetError());
        std::printf("SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        socketExit();
        romfsExit();
        applog::info("main", "exit 1");
        applog::close();
        return 1;
    }

    // Keep the screen awake while Vidiio is open. Media playback state stops the system
    // from dimming the screen and from auto-sleep; auto-sleep off backs that up. Both work
    // in applet mode (LibraryApplet) and application mode. The log records the results.
    const Result mediaRc = appletSetMediaPlaybackState(true);
    const Result autoSleepRc = appletSetAutoSleepDisabled(true);
    applog::info("main", std::string("keep awake: media playback ") +
                             (R_SUCCEEDED(mediaRc) ? "ok" : "failed") + " (" +
                             std::to_string(mediaRc) + "), auto sleep off " +
                             (R_SUCCEEDED(autoSleepRc) ? "ok" : "failed") + " (" +
                             std::to_string(autoSleepRc) + ")");

    // Log which SDL renderer and GL driver are in use (useful for playback diagnostics).
    {
        SDL_RendererInfo info;
        if (SDL_GetRendererInfo(renderer, &info) == 0 && info.name) {
            applog::info("main", std::string("renderer name: ") + info.name + " | flags " +
                                     std::to_string(static_cast<unsigned>(info.flags)));
        }
        typedef const unsigned char*(SDLCALL * GlGetStringFn)(unsigned int);
        GlGetStringFn glGetString =
            reinterpret_cast<GlGetStringFn>(SDL_GL_GetProcAddress("glGetString"));
        if (glGetString) {
            const unsigned char* ver = glGetString(0x1F02);  // GL_VERSION
            const unsigned char* ren = glGetString(0x1F01);  // GL_RENDERER
            applog::info("main", std::string("GL: ") + (ver ? reinterpret_cast<const char*>(ver) : "?") +
                                     " | " + (ren ? reinterpret_cast<const char*>(ren) : "?"));
        }
    }

    App app(renderer, window);
    if (!app.init()) {
        applog::error("main", "App init failed");
        std::printf("App init failed\n");
        app.shutdown();
        appletSetMediaPlaybackState(false);
        appletSetAutoSleepDisabled(false);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        socketExit();
        romfsExit();
        applog::info("main", "exit 1");
        applog::close();
        return 1;
    }
    applog::info("main", "app ready");

    bool running = true;
    Uint32 last = SDL_GetTicks();
    while (running) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_QUIT) {
                running = false;
                break;
            }
            app.handleEvent(ev);
        }
        if (!running) break;

        Uint32 now = SDL_GetTicks();
        float dt = static_cast<float>(now - last) / 1000.0f;
        last = now;
        if (dt > 0.1f) dt = 0.1f;
        if (dt < 0.0f) dt = 0.0f;

        app.update(dt);
        app.render();
        SDL_RenderPresent(renderer);

        // Cap at about 60 fps when vsync is not throttling us.
        Uint32 spent = SDL_GetTicks() - now;
        if (spent < 15) SDL_Delay(15 - spent);
    }

    applog::info("main", "main loop ended");
    app.shutdown();
    // Give the screen's dimming and auto-sleep back to the system on exit.
    appletSetMediaPlaybackState(false);
    appletSetAutoSleepDisabled(false);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    socketExit();
    romfsExit();
    applog::info("main", "exit 0");
    applog::close();
    return 0;
}
