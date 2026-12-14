#pragma once

#include <SDL2/SDL.h>

namespace umi 
{

namespace platform
{
    enum class input_action
    {
        none,
        advance,
        back,
        open_settings,
        open_backlog,
        toggle_auto,
        toggle_skip,
        toggle_ui,
        scroll_up,
        scroll_down
    };

    struct input_event
    {
        input_action action = input_action::none;
        bool pressed = false;
        bool released = false;
    };

    input_event translate_event(const SDL_Event &event);
}

} // umi
