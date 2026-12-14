#pragma once

#include <SDL2/SDL.h>
#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

#include "graphics/sprite/sprite.h"

namespace umi::graphics
{

    class mouth_engine
    {
    public:
        mouth_engine() = default;
        ~mouth_engine();

        mouth_engine(const mouth_engine &) = delete;
        mouth_engine &operator=(const mouth_engine &) = delete;

        // sprites_base_dir = path to sprites folder (e.g. "D:/umineko/game/assets/sprites/")
        // default_cfg_path = optional explicit path to default.txt (auto-detected if empty)
        bool init(
            SDL_Renderer *renderer,
            const std::string &sprites_base_dir = "D:/umineko/game/assets/sprites/",
            int screen_w = 1920,
            int screen_h = 1080,
            const std::string &default_cfg_path = "");
        void shutdown();

        void set_screen_size(int w, int h);
        void set_talking_state(const std::string &speaker_char_id, bool is_voice_playing);
        void set_mouth_offset(const std::string &char_or_pose_key, int offset_x, int offset_y);

        void update();
        void render(const std::vector<active_sprite_info> &active_sprites);

        bool is_animating() const { return m_is_talking; }

    private:
        struct mouth_sheet
        {
            SDL_Texture *frame_tex[3] = {nullptr, nullptr, nullptr};
            int frame_w[3] = {0, 0, 0};
            int frame_h = 0;
            int matched_x = 0; // Mouth X offset relative to body sprite top-left
            int matched_y = 0; // Mouth Y offset relative to body sprite top-left
        };

        bool load_anchors_from_file(const std::string &filepath);
        const mouth_sheet *load_or_get_sheet(const std::string &char_id, const std::string &pose_name);

        SDL_Renderer *m_ren = nullptr;
        std::string m_base_dir;
        int m_screen_w = 1920;
        int m_screen_h = 1080;

        std::unordered_map<std::string, mouth_sheet> m_cache;
        std::unordered_map<std::string, SDL_Point> m_offsets;

        std::string m_current_speaker;
        bool m_is_talking = false;
        int m_current_frame = 0;
        size_t m_pattern_step = 0;
        uint64_t m_next_frame_ms = 0;
        std::mt19937 m_rng{std::random_device{}()};
    };

} // namespace umi::graphics
