#include "core/button_manager.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace umi::core
{
    void button_manager::reset()
    {
        m_waiting = false;
        m_pixel_accurate = false;
        m_target_var = 0;
        m_hovered_index = -1;
        m_default_action.clear();
        m_buttons.clear();
    }

    void button_manager::add_sprite_button(int sprite_id, int btn_id, const std::string &hover_action)
    {
        button_entry b;
        b.btn_id = btn_id;
        b.sprite_id = sprite_id;
        b.hover_action = hover_action;
        m_buttons.push_back(std::move(b));
    }

    void button_manager::add_rect_button(int btn_id, int x, int y, int w, int h, const std::string &hover_action)
    {
        button_entry b;
        b.btn_id = btn_id;
        b.sprite_id = -1;
        b.x = x;
        b.y = y;
        b.w = w;
        b.h = h;
        b.hover_action = hover_action;
        m_buttons.push_back(std::move(b));
    }

    void button_manager::execute_exbtn_script(const std::string &script, umi::graphics::overlay_engine &overlay) const
    {
        size_t i = 0;
        while (i < script.size())
        {
            while (i < script.size() && (script[i] == ' ' || script[i] == '\t' || script[i] == ','))
                ++i;
            if (i >= script.size())
                break;

            const char op = static_cast<char>(std::toupper(static_cast<unsigned char>(script[i])));
            ++i;
            if (op != 'P' && op != 'C')
                continue;

            int first_id = 0;
            bool has_first = false;
            while (i < script.size() && std::isdigit(static_cast<unsigned char>(script[i])))
            {
                first_id = first_id * 10 + (script[i] - '0');
                has_first = true;
                ++i;
            }
            if (!has_first)
                continue;

            int last_id = first_id;
            if (i < script.size() && script[i] == '-')
            {
                ++i;
                last_id = 0;
                while (i < script.size() && std::isdigit(static_cast<unsigned char>(script[i])))
                {
                    last_id = last_id * 10 + (script[i] - '0');
                    ++i;
                }
            }

            const bool vis = (op == 'P');
            const int lo = std::min(first_id, last_id);
            const int hi = std::max(first_id, last_id);
            for (int id = lo; id <= hi; ++id)
                overlay.set_visible(id, vis);
        }
    }

    void button_manager::set_hovered(int index, umi::graphics::overlay_engine &overlay)
    {
        if (m_hovered_index == index)
            return;

        m_hovered_index = index;
        if (!m_default_action.empty())
            execute_exbtn_script(m_default_action, overlay);

        if (m_hovered_index >= 0 && m_hovered_index < int(m_buttons.size()))
        {
            const auto &btn = m_buttons[size_t(m_hovered_index)];
            if (!btn.hover_action.empty())
                execute_exbtn_script(btn.hover_action, overlay);
        }
    }

    void button_manager::begin_wait(int target_var, umi::graphics::overlay_engine &overlay)
    {
        m_target_var = target_var;
        m_waiting = true;
        m_hovered_index = -1;

        int mx = 0, my = 0;
        SDL_GetMouseState(&mx, &my);
        for (int i = int(m_buttons.size()) - 1; i >= 0; --i)
        {
            const auto &b = m_buttons[size_t(i)];
            if (b.sprite_id >= 0 && overlay.hit_test(b.sprite_id, mx, my, m_pixel_accurate))
            {
                set_hovered(i, overlay);
                break;
            }
        }
    }

    int button_manager::handle_event(const SDL_Event &e, umi::graphics::overlay_engine &overlay, int win_w, int win_h)
    {
        if (!m_waiting || m_buttons.empty())
            return 0;

        auto find_button_at = [&](int wx, int wy) -> int
        {
            const float vx = float(wx) * (1920.0f / float(std::max(1, win_w)));
            const float vy = float(wy) * (1080.0f / float(std::max(1, win_h)));

            for (int i = int(m_buttons.size()) - 1; i >= 0; --i)
            {
                const auto &b = m_buttons[size_t(i)];
                if (b.sprite_id >= 0)
                {
                    if (overlay.hit_test(b.sprite_id, wx, wy, m_pixel_accurate))
                        return i;
                }
                else
                {
                    if (vx >= float(b.x) && vx < float(b.x + b.w) &&
                        vy >= float(b.y) && vy < float(b.y + b.h))
                        return i;
                }
            }
            return -1;
        };

        if (e.type == SDL_MOUSEMOTION)
        {
            const int idx = find_button_at(e.motion.x, e.motion.y);
            set_hovered(idx, overlay);
        }
        else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT)
        {
            const int idx = find_button_at(e.button.x, e.button.y);
            if (idx >= 0)
            {
                const int chosen_id = m_buttons[size_t(idx)].btn_id;
                m_waiting = false;
                return chosen_id;
            }
        }
        else if (e.type == SDL_KEYDOWN && !e.key.repeat)
        {
            const SDL_Keycode sym = e.key.keysym.sym;
            const int count = int(m_buttons.size());

            if (sym == SDLK_RIGHT || sym == SDLK_UP)
            {
                int next = (m_hovered_index <= 0) ? (count - 1) : (m_hovered_index - 1);
                set_hovered(next, overlay);
            }
            else if (sym == SDLK_LEFT || sym == SDLK_DOWN)
            {
                int next = (m_hovered_index < 0 || m_hovered_index >= count - 1) ? 0 : (m_hovered_index + 1);
                set_hovered(next, overlay);
            }
            else if (sym == SDLK_RETURN || sym == SDLK_KP_ENTER || sym == SDLK_SPACE)
            {
                const int idx = (m_hovered_index >= 0) ? m_hovered_index : 0;
                const int chosen_id = m_buttons[size_t(idx)].btn_id;
                m_waiting = false;
                return chosen_id;
            }
        }

        return 0;
    }

} // namespace umi::core
