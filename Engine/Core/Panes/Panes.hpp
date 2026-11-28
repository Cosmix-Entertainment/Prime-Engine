
#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_video.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>

#include "../OS/IO/O/log/log.hpp"

#include "../../../third_party/glad/include/glad/glad.h"

namespace Prime::Panes {

    static std::string GetSDLVersion();

    struct NWindow {
        SDL_Window *window;
        SDL_GLContext gl;
        int width, height;
        float r, g, b;
        bool should_close;
        std::string name;
    };

    struct C {
        static C& gI() {
            static C instance;
            return instance;
        }

        static std::vector<NWindow*> gWindows;

        C(const C&) = delete;
        C& operator=(const C&) = delete;
        C(C&&) = delete;
        C& operator=(const C&&) = delete;

        bool Initialize();
        void Deinitialize();

        bool Poll();

        void RenderWindow(NWindow *window);

        NWindow* CreateWindow(int width, int height, float r, float g, float b, const char *title = "Default");
        void DestroyWindow(NWindow *window);

        private:
            C() = default;
            ~C() = default;
    };

}