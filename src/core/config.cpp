#include "core/config.h"
#include "platform/include/filesystem.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace std_fs = std::filesystem;

namespace umi::core
{

    namespace
    {
        std::string trim(std::string_view sv)
        {
            size_t a = 0;
            while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
                ++a;
            size_t b = sv.size();
            while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
                --b;
            std::string res(sv.substr(a, b - a));
            if (res.size() >= 2 && res.front() == '"' && res.back() == '"')
                res = res.substr(1, res.size() - 2);
            return res;
        }

        std::string to_lower(std::string s)
        {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c)
                           { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        bool parse_bool(const std::string &v)
        {
            const std::string low = to_lower(v);
            return low == "true" || low == "1" || low == "yes" || low == "on";
        }
    } // namespace

    std_fs::path engine_config::resolve_script_path(int ep, int ch) const
    {
        return std_fs::path(path_to_scripts) / ("ch" + std::to_string(ep) + "-" + std::to_string(ch) + ".txt");
    }

    std_fs::path engine_config::resolve_locale_path(int ep, int ch) const
    {
        if (language.empty() || to_lower(language) == "jp")
            return {};

        const std::string lang_dir = to_lower(language);
        const std::string ep_dir = "ep" + std::to_string(ep);
        const std::string ch_file = "ch" + std::to_string(ch) + ".txt";

        std_fs::path p1 = std_fs::path(path_to_locales) / ep_dir / lang_dir / ch_file;
        if (umi::fs::exists(p1))
            return p1;

        std::string ep_upper = "EP" + std::to_string(ep);
        std::string lang_upper = lang_dir;
        std::transform(lang_upper.begin(), lang_upper.end(), lang_upper.begin(),
                       [](unsigned char c)
                       { return static_cast<char>(std::toupper(c)); });

        std_fs::path p2 = std_fs::path(path_to_locales) / ep_upper / lang_upper / ch_file;
        if (umi::fs::exists(p2))
            return p2;

        return p1;
    }

    std_fs::path engine_config::resolve_font_path() const
    {
        std_fs::path direct(font_file);
        if (direct.is_absolute() && umi::fs::exists(direct))
            return direct;

        std_fs::path in_fonts = std_fs::path(path_to_fonts) / font_file;
        if (umi::fs::exists(in_fonts))
            return in_fonts;

        if (umi::fs::exists("C:/Windows/Fonts/segoeui.ttf"))
            return "C:/Windows/Fonts/segoeui.ttf";

        return in_fonts;
    }

    bool save_default_config(const std_fs::path &ini_path)
    {
        engine_config def;
        std::ostringstream oss;
        oss << "; Umineko Rebuild Engine Configuration\n"
            << "[paths]\n"
            << "root_directory  = \"" << def.root_dir << "\"\n" 
            << "path_to_bg      = \"" << def.path_to_bg << "\"\n"
            << "path_to_sprites = \"" << def.path_to_sprites << "\"\n"
            << "path_to_voice   = \"" << def.path_to_voice << "\"\n"
            << "path_to_bgm     = \"" << def.path_to_bgm << "\"\n"
            << "path_to_se      = \"" << def.path_to_se << "\"\n"
            << "path_to_movie   = \"" << def.path_to_movie << "\"\n"
            << "path_to_fonts   = \"" << def.path_to_fonts << "\"\n"
            << "path_to_scripts = \"" << def.path_to_scripts << "\"\n"
            << "path_to_locales = \"" << def.path_to_locales << "\"\n"
            << "default_cfg     = \"" << def.default_cfg << "\"\n"
            << "includes_scripts= \"" << def.includes_scripts << "\"\n\n"
            << "[game]\n"
            << "language        = \"" << def.language << "\"\n"
            << "episode         = " << def.episode << "\n"
            << "chapter         = " << def.chapter << "\n"
            << "bg_quality      = \"" << def.bg_quality << "\"\n"
            << "costume_folder  = \"" << def.costume_folder << "\"\n"
            << "font_file       = \"" << def.font_file << "\"\n"
            << "font_size       = " << def.font_size << "\n\n"
            << "[video]\n"
            << "window_width    = " << def.window_width << "\n"
            << "window_height   = " << def.window_height << "\n"
            << "fullscreen      = " << (def.fullscreen ? "true" : "false") << "\n"
            << "vsync           = " << (def.vsync ? "true" : "false") << "\n\n"
            << "[audio]\n"
            << "master_volume   = " << def.master_volume << "\n"
            << "bgm_volume      = " << def.bgm_volume << "\n"
            << "se_volume       = " << def.se_volume << "\n"
            << "voice_volume    = " << def.voice_volume << "\n";

        const std::string text = oss.str();
        const std::vector<uint8_t> bytes(text.begin(), text.end());
        return umi::fs::write_binary(ini_path, bytes);
    }

    engine_config load_config(const std_fs::path &ini_path)
    {
        engine_config cfg;
        auto bin = umi::fs::read_binary(ini_path);
        if (!bin)
        {
            save_default_config(ini_path);
            return cfg;
        }

        const std::string raw(bin->begin(), bin->end());
        std::istringstream iss(raw);
        std::string line;

        while (std::getline(iss, line))
        {
            const size_t comment_pos = line.find_first_of(";#");
            if (comment_pos != std::string::npos)
                line.erase(comment_pos);

            const std::string clean = trim(line);
            if (clean.empty() || (clean.front() == '[' && clean.back() == ']'))
                continue;

            const size_t eq = clean.find('=');
            if (eq == std::string::npos)
                continue;

            const std::string key = to_lower(trim(std::string_view(clean).substr(0, eq)));
            const std::string val = trim(std::string_view(clean).substr(eq + 1));

            if (key == "root_directory")
                cfg.root_dir = val;
            else if (key == "path_to_bg")
                cfg.path_to_bg = val;
            else if (key == "path_to_sprites")
                cfg.path_to_sprites = val;
            else if (key == "path_to_voice")
                cfg.path_to_voice = val;
            else if (key == "path_to_bgm")
                cfg.path_to_bgm = val;
            else if (key == "path_to_se")
                cfg.path_to_se = val;
            else if (key == "path_to_anim")
                cfg.path_to_anim = val;
            else if (key == "path_to_movie")
                cfg.path_to_movie = val;
            else if (key == "path_to_fonts")
                cfg.path_to_fonts = val;
            else if (key == "path_to_scripts")
                cfg.path_to_scripts = val;
            else if (key == "path_to_locales")
                cfg.path_to_locales = val;
            else if (key == "default_cfg")
                cfg.default_cfg = val;
            else if (key == "includes_scripts")
                cfg.includes_scripts = val;
            else if (key == "language")
                cfg.language = val;
            else if (key == "episode")
                cfg.episode = std::atoi(val.c_str());
            else if (key == "chapter")
                cfg.chapter = std::atoi(val.c_str());
            else if (key == "bg_quality")
                cfg.bg_quality = val;
            else if (key == "costume_folder")
                cfg.costume_folder = val;
            else if (key == "font_file")
                cfg.font_file = val;
            else if (key == "font_size")
                cfg.font_size = static_cast<uint16_t>(std::atoi(val.c_str()));
            else if (key == "window_width")
                cfg.window_width = std::atoi(val.c_str());
            else if (key == "window_height")
                cfg.window_height = std::atoi(val.c_str());
            else if (key == "fullscreen")
                cfg.fullscreen = parse_bool(val);
            else if (key == "vsync")
                cfg.vsync = parse_bool(val);
            else if (key == "master_volume")
                cfg.master_volume = std::strtof(val.c_str(), nullptr);
            else if (key == "bgm_volume")
                cfg.bgm_volume = std::strtof(val.c_str(), nullptr);
            else if (key == "se_volume")
                cfg.se_volume = std::strtof(val.c_str(), nullptr);
            else if (key == "voice_volume")
                cfg.voice_volume = std::strtof(val.c_str(), nullptr);
        }

        return cfg;
    }

} // umi::core
