#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace umi::core
{

    struct engine_config
    {
        // pathes to assets and scripts 
        std::string root_dir = "D:/umineko-rebuild/scritpts";
        std::string path_to_bg = "D:/umineko/game/assets/bg";
        std::string path_to_sprites = "D:/umineko/game/assets/sprites";
        std::string path_to_voice = "D:/umineko/game/assets/voice";
        std::string path_to_bgm = "D:/umineko/game/assets/bgm";
        std::string path_to_se = "D:/umineko/game/assets/se";
        std::string path_to_movie = "D:/umineko/game/assets/movie";
        std::string path_to_fonts = "D:/umineko/game/assets/fonts";
        std::string path_to_scripts = "D:/umineko/game/scripts/story";
        std::string path_to_locales = "D:/umineko/game/scripts";
        std::string default_cfg = "D:/umineko/game/scripts/story/default.txt";
        std::string path_to_anim = "D:/umineko/game/assets/effect";
        std::string includes_scripts = "D:/umineko-rebuild/scripts/include";

        // default settings of language and graphics 
        std::string language = "en";
        int episode = 6;
        int chapter = 15;
        std::string bg_quality = "1080p";
        std::string costume_folder = "1";
        std::string font_file = "default.ttf";
        uint16_t font_size = 26;

        int window_width = 1920;
        int window_height = 1080;
        bool fullscreen = false;
        bool vsync = true;

        float master_volume = 1.0f;
        float bgm_volume = 0.65f;
        float se_volume = 0.85f;
        float voice_volume = 1.0f;

        std::filesystem::path resolve_script_path(int ep, int ch) const;
        std::filesystem::path resolve_locale_path(int ep, int ch) const;
        std::filesystem::path resolve_font_path() const;
    };

    engine_config load_config(const std::filesystem::path &ini_path = "config.ini");
    bool save_default_config(const std::filesystem::path &ini_path);

} // namespace umi::core
