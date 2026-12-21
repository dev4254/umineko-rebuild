#pragma once

#include <SDL2/SDL.h>
#include <string>
#include <vector>

#include "graphics/overlay/overlay.h"

namespace umi::core
{
    class button_manager
    {
    public:
        void reset();
        void set_pixel_accurate(bool enabled) { m_pixel_accurate = enabled; }
        void set_default_action(const std::string &action) { m_default_action = action; }

        void add_sprite_button(int sprite_id, int btn_id, const std::string &hover_action = "");
        void add_rect_button(int btn_id, int x, int y, int w, int h, const std::string &hover_action = "");

        void begin_wait(int target_var, umi::graphics::overlay_engine &overlay);
        bool is_waiting() const { return m_waiting; }

        // returns > 0 when clicked or 0 if a click is expected
        int handle_event(const SDL_Event &e, umi::graphics::overlay_engine &overlay, int win_w, int win_h);
        int target_var() const { return m_target_var; }

    private:
        struct button_entry
        {
            int btn_id = 0;
            int sprite_id = -1;
            int x = 0;
            int y = 0;
            int w = 0;
            int h = 0;
            std::string hover_action;
        };

        void execute_exbtn_script(const std::string &script, umi::graphics::overlay_engine &overlay) const;
        void set_hovered(int index, umi::graphics::overlay_engine &overlay);

        bool m_waiting = false;
        bool m_pixel_accurate = false;
        int m_target_var = 0;
        int m_hovered_index = -1;
        std::string m_default_action;
        std::vector<button_entry> m_buttons;
    };

} // namespace umi::core
