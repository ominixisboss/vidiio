// Vidiio for Nintendo Switch: application shell.
#pragma once

#include <SDL2/SDL.h>

class App {
public:
    App(SDL_Renderer* renderer, SDL_Window* window);
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;
    App(App&&) = delete;
    App& operator=(App&&) = delete;

    bool init();
    void handleEvent(const SDL_Event& ev);
    void update(float dt);
    void render();
    void shutdown();

private:
    struct Impl;
    Impl* impl_;
};
