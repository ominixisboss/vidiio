// Vidiio for Nintendo Switch: entry point.
// SDL2 window + renderer, libnx platform init, and the main loop.

#include "app.h"

#include <SDL2/SDL.h>
#include <switch.h>

#include <cstdio>

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    // Romfs holds the bundled font (romfs:/font.ttf).
    romfsInit();
    // libcurl needs the BSD socket service.
    socketInitializeDefault();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) != 0) {
        std::printf("SDL_Init failed: %s\n", SDL_GetError());
        socketExit();
        romfsExit();
        return 1;
    }

    SDL_Window* window = SDL_CreateWindow("Vidiio", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                                          SDL_WINDOW_SHOWN);
    if (!window) {
        std::printf("SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        socketExit();
        romfsExit();
        return 1;
    }

    SDL_Renderer* renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) {
        renderer = SDL_CreateRenderer(window, -1, 0);
    }
    if (!renderer) {
        std::printf("SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        socketExit();
        romfsExit();
        return 1;
    }

    App app(renderer, window);
    if (!app.init()) {
        std::printf("App init failed\n");
        app.shutdown();
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
        socketExit();
        romfsExit();
        return 1;
    }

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

    app.shutdown();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    socketExit();
    romfsExit();
    return 0;
}
