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

        // sprites_base_dir = path to sprites folder 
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
        void bind_slot_char(const std::string &slot, const std::string &char_id);

        void update();
        void render(const std::vector<active_sprite_info> &active_sprites);

        bool is_animating() const { return m_is_talking; }
        void clear_cache();

        void set_voice_amplitudes(std::vector<uint8_t> amps)
        {
            m_amplitudes = std::move(amps);
            m_voice_start_ms = SDL_GetTicks64();
        }

    private:
        std::vector<uint8_t> m_amplitudes;
        uint64_t m_voice_start_ms = 0;

        struct mouth_sheet
        {
            SDL_Texture *frame_tex[3] = {nullptr, nullptr, nullptr};
            int frame_w[3] = {0, 0, 0};
            int frame_h = 0;
            int matched_x = 0; // mouth X offset relative to body sprite top-left
            int matched_y = 0; // mouth Y offset relative to body sprite top-left
        };

        bool load_anchors_from_file(const std::string &filepath);
        const mouth_sheet *load_or_get_sheet(const std::string &char_id, const std::string &pose_name, bool grayscale = false);

        SDL_Renderer *m_ren = nullptr;
        std::string m_base_dir;
        int m_screen_w = 1920;
        int m_screen_h = 1080;

        std::unordered_map<std::string, mouth_sheet> m_cache;
        std::unordered_map<std::string, SDL_Point> m_offsets;
        static std::string normalize_char_id(const std::string &char_id);
        std::unordered_map<std::string, std::string> m_slot_char_overrides;

        std::string m_current_speaker;
        bool m_is_talking = false;
        int m_current_frame = 0;
        size_t m_pattern_step = 0;
        uint64_t m_next_frame_ms = 0;
        std::mt19937 m_rng{std::random_device{}()};

        umi::core::texture_gc m_gc{4 * 1024 * 1024, 10000};  // 4 MB
        uint64_t m_last_gc_ms = 0;
    };

} // namespace umi::graphics
