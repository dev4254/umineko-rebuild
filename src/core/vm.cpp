#include "core/vm.h"
#include "platform/include/filesystem.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <sstream>

namespace umi::core
{

    script_vm::~script_vm()
    {
        shutdown();
    }

    void script_vm::load_aliases(const std::filesystem::path &aliases_path)
    {
        auto bin = umi::fs::read_binary(aliases_path);
        if (!bin || bin->empty())
            return;

        std::string content;
        const auto &bytes = *bin;

        // 1. Check UTF-16LE BOM (FF FE)
        if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
        {
            content.reserve(bytes.size());
            for (size_t i = 2; i + 1 < bytes.size(); i += 2)
            {
                char16_t ch = static_cast<char16_t>(bytes[i] | (bytes[i + 1] << 8));
                if (ch < 0x80)
                {
                    content.push_back(static_cast<char>(ch));
                }
                else if (ch < 0x800)
                {
                    content.push_back(static_cast<char>(0xC0 | (ch >> 6)));
                    content.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
                }
                else
                {
                    content.push_back(static_cast<char>(0xE0 | (ch >> 12)));
                    content.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
                    content.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
                }
            }
        }
        else
        {
            // 2. UTF-8 (skip UTF-8 BOM EF BB BF if present)
            size_t offset = (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) ? 3 : 0;
            content.assign(reinterpret_cast<const char *>(bytes.data() + offset), bytes.size() - offset);
        }

        auto trim_ws = [](std::string_view sv) -> std::string
        {
            size_t a = 0;
            while (a < sv.size() && std::isspace(static_cast<unsigned char>(sv[a])))
                ++a;
            size_t b = sv.size();
            while (b > a && std::isspace(static_cast<unsigned char>(sv[b - 1])))
                --b;
            return std::string(sv.substr(a, b - a));
        };

        m_str_aliases.clear();
        std::istringstream iss(content);
        std::string line;
        while (std::getline(iss, line))
        {
            const size_t semi = line.find(';');
            if (semi != std::string::npos)
                line.erase(semi);

            const std::string clean = trim_ws(line);
            if (clean.rfind("stralias", 0) == 0 && clean.size() > 8 &&
                std::isspace(static_cast<unsigned char>(clean[8])))
            {
                const size_t comma = clean.find(',', 8);
                const size_t q1 = (comma != std::string::npos) ? clean.find('"', comma) : std::string::npos;
                const size_t q2 = (q1 != std::string::npos) ? clean.find('"', q1 + 1) : std::string::npos;
                if (comma != std::string::npos && q2 != std::string::npos)
                {
                    const std::string key = trim_ws(std::string_view(clean).substr(8, comma - 8));
                    const std::string val = clean.substr(q1 + 1, q2 - q1 - 1);
                    if (!key.empty() && !val.empty())
                        m_str_aliases[key] = val;
                }
            }
        }

        std::cout << "[VM] Loaded " << m_str_aliases.size()
                  << " straliases from " << aliases_path.filename().string() << "\n";
    }

    void script_vm::show_audio_toast(const std::string &label)
    {
        std::cout << "[AUDIO] " << label << "\n";
    }

    bool script_vm::init(const engine_config &cfg)
    {
        shutdown();
        m_cfg = cfg;
        m_win_w = cfg.window_width;
        m_win_h = cfg.window_height;

        SDL_SetMainReady();
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_TIMER) < 0)
        {
            std::cerr << "[VM ERROR] SDL_Init failed: " << SDL_GetError() << "\n";
            return false;
        }

        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

        Uint32 win_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE;
        if (cfg.fullscreen)
            win_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

        m_window = SDL_CreateWindow(
            "Umineko Rebuild",
            SDL_WINDOWPOS_CENTERED,
            SDL_WINDOWPOS_CENTERED,
            m_win_w,
            m_win_h,
            win_flags);
        if (!m_window)
        {
            shutdown();
            return false;
        }

        Uint32 ren_flags = SDL_RENDERER_ACCELERATED;
        if (cfg.vsync)
            ren_flags |= SDL_RENDERER_PRESENTVSYNC;

        m_ren = SDL_CreateRenderer(m_window, -1, ren_flags);
        if (!m_ren)
        {
            shutdown();
            return false;
        }

        SDL_GetWindowSize(m_window, &m_win_w, &m_win_h);

        std::filesystem::path bg_p(cfg.path_to_bg);
        if (bg_p.filename().empty())
            bg_p = bg_p.parent_path();
        const std::string assets_parent = bg_p.parent_path().string();

        // Initialize Audio subsystem with exact config.ini directories
        if (!m_audio.init(assets_parent))
        {
            shutdown();
            return false;
        }
        m_audio.set_category_dirs(cfg.path_to_bgm, cfg.path_to_se, cfg.path_to_voice);
        m_audio.set_master_volume(cfg.master_volume);
        m_audio.set_all_volumes(cfg.bgm_volume, cfg.se_volume, cfg.voice_volume);

        // Initialize Video subsystem
        if (!m_video.init(m_ren, cfg.path_to_movie, m_win_w, m_win_h))
        {
            shutdown();
            return false;
        }

        // Initialize Background engine
        if (!m_bg.init(m_ren, m_win_w, m_win_h, assets_parent))
        {
            shutdown();
            return false;
        }
        m_bg.set_bg_subdir(bg_p.filename().string());
        m_bg.set_anim_dir(cfg.path_to_anim);
        m_bg.set_quality(cfg.bg_quality);
        m_bg.set_aspect_mode(umi::graphics::aspect_mode::fit);

        // Initialize Sprite & Mouth engines
        if (!m_sprites.init(m_ren, cfg.path_to_sprites, m_win_w, m_win_h) ||
            !m_mouths.init(m_ren, cfg.path_to_sprites, m_win_w, m_win_h, cfg.default_cfg))
        {
            shutdown();
            return false;
        }
        m_sprites.set_costume_folder(cfg.costume_folder);

        // Initialize Screen FX & Weather engine
        if (!m_eq.init(m_ren, m_win_w, m_win_h))
        {
            shutdown();
            return false;
        }

        // Initialize Fonts & SDF Text Boxes
        const std::string font_path = cfg.resolve_font_path().string();
        if (!m_text.init(m_ren, font_path, cfg.font_size) ||
            !m_name_text.init(m_ren, font_path, uint16_t(cfg.font_size + 2)) ||
            !m_backlog_text.init(m_ren, font_path, uint16_t(std::max<int>(18, cfg.font_size - 2))) ||
            !m_settings_text.init(m_ren, font_path, uint16_t(cfg.font_size)))
        {
            std::cerr << "[VM ERROR] Failed to load font: " << font_path << "\n";
            shutdown();
            return false;
        }

        if (!m_toast_text.init(m_ren, font_path, uint16_t(std::max<int>(16, cfg.font_size - 6))))
        {
            shutdown();
            return false;
        }
        auto toast_style = umi::graphics::frame_style::nameplate();
        toast_style.fill = SDL_Color{12, 16, 28, 215};
        toast_style.fill_bottom = SDL_Color{8, 10, 18, 225};
        m_toast_box.set_style(toast_style);
        m_toast_box.set_fade_time(0.15f, 0.35f);

        m_text.set_line_spacing(1.22f);
        m_dialogue_box.set_style(umi::graphics::frame_style::adv_default());
        m_dialogue_box.set_fade_time(0.16f, 0.14f);
        m_dialogue_box.set_slide(0, 8);

        m_name_box.set_style(umi::graphics::frame_style::nameplate());
        m_name_box.set_fade_time(0.14f, 0.12f);

        m_backlog_text.set_line_spacing(1.25f);
        auto overlay_style = umi::graphics::frame_style::adv_default();
        overlay_style.fill = SDL_Color{14, 14, 24, 240};
        overlay_style.fill_bottom = SDL_Color{10, 10, 18, 245};
        m_backlog_box.set_style(overlay_style);
        m_backlog_box.set_fade_time(0.0f, 0.0f);

        m_settings_text.set_line_spacing(1.35f);
        m_settings_box.set_style(overlay_style);
        m_settings_box.set_fade_time(0.0f, 0.0f);

        update_ui_layout();

        m_speaker_aliases = {
            {"kin", "Kinzo"},
            {"ki2", "Kinzo"},
            {"kra", "Krauss"},
            {"nat", "Natsuhi"},
            {"jes", "Jessica"},
            {"eva", "Eva"},
            {"ev2", "Eva-Beatrice"},
            {"ev3", "Eva"},
            {"hid", "Hideyoshi"},
            {"geo", "George"},
            {"rud", "Rudolf"},
            {"kir", "Kyrie"},
            {"but", "Battler"},
            {"bu2", "Battler"},
            {"bu3", "Black Battler"},
            {"enj", "Ange"},
            {"en2", "Ange"},
            {"en3", "Ange"},
            {"ros", "Rosa"},
            {"mar", "Maria"},
            {"rio", "Lion"},
            {"gen", "Genji"},
            {"sha", "Shannon"},
            {"sh2", "Shannon"},
            {"kan", "Kanon"},
            {"ka2", "Kanon"},
            {"goh", "Gohda"},
            {"kum", "Kumasawa"},
            {"kum2", "Kumasawa"},
            {"ku2", "Clair"},
            {"cla", "Clair"},
            {"nan", "Nanjo"},
            {"na2", "Nanjo"},
            {"nan2", "Masayuki Nanjo"},
            {"bea", "Beatrice"},
            {"be2", "Beatrice"},
            {"be3", "Beatrice"},
            {"be4", "Beatrice"},
            {"be5", "Beatrice"},
            {"ber", "Bernkastel"},
            {"be_k", "Bernkastel"},
            {"lam", "Lambdadelta"},
            {"wal", "Virgilia"},
            {"ron", "Ronove"},
            {"gap", "Gaap"},
            {"sak", "Sakutarou"},
            {"fea", "Featherine"},
            {"zep", "Zepar"},
            {"fur", "Furfur"},
            {"rg1", "Lucifer"},
            {"rg2", "Leviathan"},
            {"rg3", "Satan"},
            {"rg4", "Belphegor"},
            {"rg5", "Mammon"},
            {"rg6", "Beelzebub"},
            {"rg7", "Asmodeus"},
            {"s41", "Chiester 410"},
            {"s45", "Chiester 45"},
            {"s00", "Chiester 00"},
            {"s55", "Chiester 556"},
            {"s56", "Chiester 556"},
            {"eri", "Erika"},
            {"dla", "Dlanor"},
            {"ger", "Gertrude"},
            {"cor", "Cornelia"},
            {"wil", "Willard"},
            {"ama", "Amakusa"},
            {"oko", "Okonogi"},
            {"kas", "Kasumi"},
            {"kaw", "Kawabata"},
            {"pro", "Prof. Ootsuki"},
            {"oot", "Prof. Ootsuki"},
            {"sab", "Sabakichi"},
            {"kuw", "Kuwabara"},
            {"toh", "Tohya Hachijo"},
            {"toy", "Tohya Hachijo"},
            {"iku", "Ikuko Hachijo"},
            {"tak", "Takano"},
            {"goa", "Goat Attendant"},
            {"mob", "???"},
            {"hat", "???"},
            {"unk", "???"},
            {"non", ""},
            {"narrator", ""},
            {"", ""},
            {"00", ""},
            {"01", "Kinzo"},
            {"02", "Krauss"},
            {"03", "Natsuhi"},
            {"04", "Jessica"},
            {"05", "Eva"},
            {"06", "Hideyoshi"},
            {"07", "George"},
            {"08", "Rudolf"},
            {"09", "Kyrie"},
            {"10", "Battler"},
            {"11", "Ange"},
            {"12", "Rosa"},
            {"13", "Maria"},
            {"14", "Genji"},
            {"15", "Shannon"},
            {"16", "Kanon"},
            {"17", "Gohda"},
            {"18", "Kumasawa"},
            {"19", "Nanjo"},
            {"20", "Amakusa"},
            {"21", "Okonogi"},
            {"22", "Kasumi"},
            {"23", "Kawabata"},
            {"24", "Prof. Ootsuki"},
            {"25", "Sabakichi"},
            {"26", "Kuwabara"},
            {"27", "Beatrice"},
            {"28", "Bernkastel"},
            {"29", "Lambdadelta"},
            {"30", "Virgilia"},
            {"31", "Ronove"},
            {"32", "Gaap"},
            {"33", "Sakutarou"},
            {"34", "Eva-Beatrice"},
            {"35", "Chiester 410"},
            {"36", "Chiester 45"},
            {"37", "Chiester 00"},
            {"38", "Lucifer"},
            {"39", "Leviathan"},
            {"40", "Satan"},
            {"41", "Belphegor"},
            {"42", "Mammon"},
            {"43", "Beelzebub"},
            {"44", "Asmodeus"},
            {"45", "Goat Attendant"},
            {"46", "Erika"},
            {"47", "Dlanor"},
            {"48", "Gertrude"},
            {"49", "Cornelia"},
            {"50", "Featherine"},
            {"51", "Zepar"},
            {"52", "Furfur"},
            {"53", "Willard"},
            {"54", "Lion"},
            {"55", "Clair"},
            {"56", "Tohya Hachijo"},
            {"57", "Ikuko Hachijo"},
            {"58", "Masayuki Nanjo"},
            {"59", "Chiester 556"},
            {"60", "???"}};

        if (!cfg.aliases_script.empty() && umi::fs::exists(cfg.aliases_script))
            load_aliases(cfg.aliases_script);
        m_window_open = true;
        return true;
    }
    void script_vm::shutdown()
    {
        m_toast_box.release();
        m_toast_text.shutdown();
        m_settings_box.release();
        m_settings_text.shutdown();
        m_backlog_box.release();
        m_backlog_text.shutdown();
        m_dialogue_box.release();
        m_name_box.release();
        m_name_text.shutdown();
        m_text.shutdown();
        m_eq.shutdown();
        m_mouths.shutdown();
        m_sprites.shutdown();
        m_bg.shutdown();
        m_video.shutdown();
        m_audio.shutdown();
        if (m_ren)
        {
            SDL_DestroyRenderer(m_ren);
            m_ren = nullptr;
        }
        if (m_window)
        {
            SDL_DestroyWindow(m_window);
            m_window = nullptr;
        }
        SDL_Quit();
        m_window_open = false;
    }
    void script_vm::set_master_volume(float vol)
    {
        m_cfg.master_volume = std::clamp(vol, 0.0f, 1.0f);
        m_audio.set_master_volume(m_cfg.master_volume);
    }
    void script_vm::set_bgm_volume(float vol)
    {
        m_cfg.bgm_volume = std::clamp(vol, 0.0f, 1.0f);
        m_audio.set_bgm_volume(m_cfg.bgm_volume);
    }
    void script_vm::set_se_volume(float vol)
    {
        m_cfg.se_volume = std::clamp(vol, 0.0f, 1.0f);
        m_audio.set_se_volume(m_cfg.se_volume);
    }
    void script_vm::set_voice_volume(float vol)
    {
        m_cfg.voice_volume = std::clamp(vol, 0.0f, 1.0f);
        m_audio.set_voice_volume(m_cfg.voice_volume);
    }
    bool script_vm::load_chapter(int episode, int chapter)
    {
        const auto script_p = m_cfg.resolve_script_path(episode, chapter);
        const auto locale_p = m_cfg.resolve_locale_path(episode, chapter);
        return load_script_files(script_p, locale_p);
    }
    bool script_vm::load_script_files(const std::filesystem::path &script_path, const std::filesystem::path &loc_path)
    {
        if (!umi::fs::exists(script_path))
        {
            std::cerr << "[VM ERROR] Script not found: " << script_path << "\n";
            return false;
        }
        m_audio.clear_cache();
        m_bg.clear_cache();
        m_eq.clear_all_rain();
        m_backlog.clear();
        close_backlog();
        close_settings();
        m_script = umi::load_and_parse_script(script_path, loc_path);
        umi::log_unknown_commands(m_script, script_path.filename().string());
        m_pc = 0;
        m_call_stack.clear();
        m_current_speaker.clear();
        m_wait_state = m_script.commands.empty() ? vm_wait_state::finished : vm_wait_state::running;
        m_ui_hidden = false;
        m_pending_box_hide = false;
        m_async_d_step = 0;
        m_waiting_d_target = -1;
        m_quake_amp_x = 0;
        m_quake_amp_y = 0;
        m_quake_cycle_ms = 50;
        switch_to_nvl_mode(false);
        m_text.clear();
        m_name_text.clear();
        m_dialogue_box.hide_now();
        m_name_box.hide_now();
        std::cout << "[VM] Loaded " << script_path.filename().string()
                  << " (" << m_script.commands.size() << " commands, "
                  << m_script.labels.size() << " labels)\n";
        return !m_script.commands.empty();
    }
    bool script_vm::jump_to_label(const std::string &label)
    {
        std::string clean = label;
        if (!clean.empty() && clean.front() == '*')
            clean.erase(0, 1);
        auto it = m_script.labels.find(clean);
        if (it == m_script.labels.end())
        {
            std::cerr << "[VM WARN] Label not found: *" << clean << "\n";
            return false;
        }
        m_pc = it->second;
        m_wait_state = vm_wait_state::running;
        return true;
    }
    std::string script_vm::resolve_speaker_name(const std::string &char_id) const
    {
        if (char_id.empty() || char_id == "non" || char_id == "narrator")
            return "";
        auto it = m_speaker_aliases.find(char_id);
        return (it != m_speaker_aliases.end()) ? it->second : char_id;
    }
    void script_vm::update_ui_layout()
    {
        if (m_nvl_mode)
        {
            const int margin_x = int(float(m_win_w) * 0.12f);
            const int margin_y = int(float(m_win_h) * 0.10f);
            m_dialogue_box.set_rect(SDL_Rect{0, 0, m_win_w, m_win_h});
            m_dialogue_box.set_padding(margin_x, margin_y, margin_x, margin_y);
            const SDL_Rect cr = m_dialogue_box.content_rect();
            m_text.set_box(cr.x, cr.y, cr.w);
        }
        else
        {
            const int box_x = int(float(m_win_w) * 0.06f);
            const int box_y = int(float(m_win_h) * 0.69f);
            const int box_w = m_win_w - box_x * 2;
            const int box_h = int(float(m_win_h) * 0.26f);
            m_dialogue_box.set_rect(SDL_Rect{box_x, box_y, box_w, box_h});
            m_dialogue_box.set_padding(28, 22, 28, 20);
            const SDL_Rect cr = m_dialogue_box.content_rect();
            m_text.set_box(cr.x, cr.y, cr.w);
            const int name_w = int(float(m_win_w) * 0.22f);
            const int name_h = int(float(m_win_h) * 0.055f);
            m_name_box.set_rect(SDL_Rect{box_x + 16, box_y - name_h + 4, name_w, name_h});
            m_name_box.set_padding(16, 8, 16, 6);
            const SDL_Rect ncr = m_name_box.content_rect();
            m_name_text.set_box(ncr.x, ncr.y, ncr.w);
        }
        const int bl_x = int(float(m_win_w) * 0.08f);
        const int bl_y = int(float(m_win_h) * 0.07f);
        const int bl_w = m_win_w - bl_x * 2;
        const int bl_h = int(float(m_win_h) * 0.86f);
        m_backlog_box.set_rect(SDL_Rect{bl_x, bl_y, bl_w, bl_h});
        m_backlog_box.set_padding(32, 28, 32, 28);
        const SDL_Rect bcr = m_backlog_box.content_rect();
        m_backlog_text.set_box(bcr.x, bcr.y, bcr.w);
        if (m_backlog_open)
            rebuild_backlog_view();
        const int st_w = int(float(m_win_w) * 0.46f);
        const int st_h = int(float(m_win_h) * 0.44f);
        const int st_x = (m_win_w - st_w) / 2;
        const int st_y = (m_win_h - st_h) / 2;
        m_settings_box.set_rect(SDL_Rect{st_x, st_y, st_w, st_h});
        m_settings_box.set_padding(32, 28, 32, 28);
        const SDL_Rect scr = m_settings_box.content_rect();
        m_settings_text.set_box(scr.x, scr.y, scr.w);
        if (m_settings_open)
            rebuild_settings_view();
        const int tw = int(float(m_win_w) * 0.36f);
        const int th = int(float(m_win_h) * 0.065f);
        m_toast_box.set_rect(SDL_Rect{m_win_w - tw - 20, 20, tw, th});
        m_toast_box.set_padding(14, 8, 14, 8);
        const SDL_Rect tcr = m_toast_box.content_rect();
        m_toast_text.set_box(tcr.x, tcr.y, tcr.w);
    }
    void script_vm::switch_to_nvl_mode(bool nvl)
    {
        if (m_nvl_mode == nvl)
            return;
        m_nvl_mode = nvl;
        m_text.clear();
        if (m_nvl_mode)
        {
            m_dialogue_box.set_style(umi::graphics::frame_style::nvl_fullscreen());
            m_name_box.hide_now();
        }
        else
        {
            m_dialogue_box.set_style(umi::graphics::frame_style::adv_default());
        }
        update_ui_layout();
    }
    // --- Backlog (Dialogue History) -------------------------------------------
    void script_vm::push_backlog(
        const std::string &speaker,
        const std::string &text,
        parse_types::truth_color truth,
        const std::string &v_char,
        const std::string &v_file)
    {
        if (!m_backlog.empty() &&
            m_backlog.back().speaker_name == speaker &&
            m_backlog.back().truth == truth &&
            v_file.empty())
        {
            m_backlog.back().text += " " + text;
            return;
        }
        constexpr size_t k_max_backlog = 300;
        if (m_backlog.size() >= k_max_backlog)
            m_backlog.erase(m_backlog.begin());
        m_backlog.push_back(backlog_entry{speaker, text, truth, v_char, v_file});
    }
    void script_vm::open_backlog()
    {
        if (m_backlog.empty() || m_backlog_open)
            return;
        close_settings();
        m_backlog_open = true;
        m_auto_mode = false;
        m_skip_mode = false;
        constexpr size_t k_visible_items = 6;
        m_backlog_scroll = (m_backlog.size() > k_visible_items)
                               ? (m_backlog.size() - k_visible_items)
                               : 0;
        m_backlog_box.show_now();
        rebuild_backlog_view();
    }
    void script_vm::close_backlog()
    {
        if (!m_backlog_open)
            return;
        m_backlog_open = false;
        m_backlog_box.hide_now();
        m_backlog_text.clear();
    }
    void script_vm::rebuild_backlog_view()
    {
        m_backlog_text.clear();
        const SDL_Rect bcr = m_backlog_box.content_rect();
        m_backlog_text.set_box(bcr.x, bcr.y, bcr.w);
        const uint16_t inst = static_cast<uint16_t>(umi::graphics::text_speed::instant);
        m_backlog_text.print(
            "--- DIALOGUE HISTORY (UP/DOWN or Wheel = Scroll | V = Replay Voice | ESC / RMB = Close) ---\n\n",
            umi::graphics::text_color_id::gray,
            inst);
        constexpr size_t k_visible_items = 6;
        const size_t end_idx = std::min(m_backlog.size(), m_backlog_scroll + k_visible_items);
        for (size_t i = m_backlog_scroll; i < end_idx; ++i)
        {
            const auto &entry = m_backlog[i];
            if (!entry.speaker_name.empty())
            {
                m_backlog_text.print("[" + entry.speaker_name + "] ", umi::graphics::text_color_id::yellow, inst);
            }
            if (!entry.voice_file_id.empty())
            {
                m_backlog_text.print("(voice) ", umi::graphics::text_color_id::gray, inst);
            }
            umi::graphics::text_color_id col = umi::graphics::text_color_id::white;
            if (entry.truth == parse_types::truth_color::RED)
                col = umi::graphics::text_color_id::red;
            else if (entry.truth == parse_types::truth_color::BLUE)
                col = umi::graphics::text_color_id::blue;
            else if (entry.truth == parse_types::truth_color::GOLD)
                col = umi::graphics::text_color_id::yellow;
            m_backlog_text.print(entry.text + "\n\n", col, inst);
        }
    }
    // --- Audio Settings Overlay -----------------------------------------------
    void script_vm::open_settings()
    {
        if (m_settings_open)
            return;
        close_backlog();
        m_settings_open = true;
        m_auto_mode = false;
        m_skip_mode = false;
        m_settings_box.show_now();
        rebuild_settings_view();
    }
    void script_vm::close_settings()
    {
        if (!m_settings_open)
            return;
        m_settings_open = false;
        m_settings_box.hide_now();
        m_settings_text.clear();
    }
    void script_vm::rebuild_settings_view()
    {
        m_settings_text.clear();
        const SDL_Rect scr = m_settings_box.content_rect();
        m_settings_text.set_box(scr.x, scr.y, scr.w);
        const uint16_t inst = static_cast<uint16_t>(umi::graphics::text_speed::instant);
        m_settings_text.print(
            "=== AUDIO SETTINGS ===\n\n",
            umi::graphics::text_color_id::yellow,
            inst);
        const char *labels[4] = {"Master Volume", "BGM Volume", "SE Volume", "Voice Volume"};
        const float values[4] = {
            m_cfg.master_volume,
            m_cfg.bgm_volume,
            m_cfg.se_volume,
            m_cfg.voice_volume};
        for (int i = 0; i < 4; ++i)
        {
            const bool selected = (m_settings_cursor == i);
            const int pct = int(std::lround(values[i] * 100.0f));
            const int filled = std::clamp(pct / 5, 0, 20);
            std::string bar = "[";
            for (int b = 0; b < 20; ++b)
                bar += (b < filled) ? "#" : "-";
            bar += "] " + std::to_string(pct) + "%\n";
            std::string prefix = selected ? "> " : "  ";
            umi::graphics::text_color_id col = selected
                                                   ? umi::graphics::text_color_id::yellow
                                                   : umi::graphics::text_color_id::white;
            m_settings_text.print(prefix + labels[i] + ": " + bar, col, inst);
        }
        m_settings_text.print(
            "\nUP/DOWN: Select  |  LEFT/RIGHT: Adjust  |  O / ESC: Close",
            umi::graphics::text_color_id::gray,
            inst);
    }
    // --- Dialogue & Segment Progression ---------------------------------------
    void script_vm::begin_dialogue(const parse_types::dialogue &dlg)
    {
        m_active_dialogue = dlg;
        m_segment_index = 0;
        m_pending_box_hide = false;
        m_async_d_step = 0;
        m_waiting_d_target = -1;
        if (!m_nvl_mode)
            m_text.clear();
        m_ui_hidden = false;
        m_dialogue_box.show();
        std::string speaker_name = resolve_speaker_name(m_current_speaker);
        if (speaker_name.empty() && !dlg.segments.empty() && !dlg.segments[0].voice_char_id.empty())
        {
            speaker_name = resolve_speaker_name(dlg.segments[0].voice_char_id);
        }
        if (!m_nvl_mode && !speaker_name.empty())
        {
            m_name_text.clear();
            m_name_text.print(
                speaker_name,
                umi::graphics::text_color_id::yellow,
                static_cast<uint16_t>(umi::graphics::text_speed::instant));
            m_name_box.show();
        }
        else
        {
            m_name_box.hide();
        }
        present_next_segment();
        // For async dialogue (d2), allow script commands up to wait_on_d to execute immediately
        if (dlg.is_async && m_wait_state == vm_wait_state::wait_dialogue)
        {
            m_wait_state = vm_wait_state::running;
        }
    }
    void script_vm::present_next_segment()
    {
        while (m_segment_index < m_active_dialogue.segments.size())
        {
            const auto &seg = m_active_dialogue.segments[m_segment_index++];
            if (!seg.voice_file_id.empty() && !m_skip_mode)
            {
                m_audio.play_voice(seg.voice_char_id, seg.voice_file_id, 100);
            }
            if (!seg.voice_file_id.empty())
            {
                m_audio.play_voice(seg.voice_char_id, seg.voice_file_id, 100);
            }
            if (seg.pause_ms > 0)
                m_text.add_pause(seg.pause_ms);
            umi::graphics::text_color_id col = umi::graphics::text_color_id::white;
            if (seg.truth == parse_types::truth_color::RED)
            {
                col = umi::graphics::text_color_id::red;
                if (!m_skip_mode)
                    m_eq.trigger_flash(255, 40, 40, 160);
            }
            else if (seg.truth == parse_types::truth_color::BLUE)
            {
                col = umi::graphics::text_color_id::blue;
                if (!m_skip_mode)
                    m_eq.trigger_flash(60, 140, 255, 220);
            }
            else if (seg.truth == parse_types::truth_color::GOLD)
            {
                col = umi::graphics::text_color_id::yellow;
                if (!m_skip_mode)
                    m_eq.trigger_flash(255, 215, 60, 240);
            }
            const uint16_t speed = m_skip_mode
                                       ? static_cast<uint16_t>(umi::graphics::text_speed::instant)
                                       : static_cast<uint16_t>(umi::graphics::text_speed::normal);
            m_text.print(seg.text, col, speed);
            if (!seg.text.empty())
            {
                std::string spk = resolve_speaker_name(m_current_speaker);
                if (spk.empty() && !seg.voice_char_id.empty())
                    spk = resolve_speaker_name(seg.voice_char_id);
                push_backlog(
                    spk,
                    seg.text,
                    seg.truth,
                    seg.voice_char_id,
                    seg.voice_file_id);
            }
            if (seg.end_act == parse_types::segment_end_act::CONTINUE ||
                seg.end_act == parse_types::segment_end_act::ASYNC_MARKER)
            {
                continue;
            }
            m_wait_state = vm_wait_state::wait_dialogue;
            m_auto_next_ms = 0;
            return;
        }
        if (m_active_dialogue.is_async)
            m_async_d_step = 999;
        if (m_nvl_mode)
            m_text.print("\n", umi::graphics::text_color_id::white, 0);
        m_wait_state = vm_wait_state::running;
    }
    // --- Command Execution ----------------------------------------------------
    void script_vm::step_commands()
    {
        int safety_budget = 4000;
        const uint64_t start_ms = SDL_GetTicks64();

        while (m_wait_state == vm_wait_state::running && m_pc < m_script.commands.size() && --safety_budget > 0)
        {
            const auto &cmd = m_script.commands[m_pc++];
            execute_command(cmd);

            // Keep 60 FPS during Ctrl-skip by yielding frame if asset loading took > 8ms
            if (m_skip_mode && (SDL_GetTicks64() - start_ms) >= 8)
                break;
        }

        if (m_pending_box_hide && m_wait_state != vm_wait_state::wait_dialogue)
        {
            m_dialogue_box.hide();
            m_name_box.hide();
            m_pending_box_hide = false;
        }
        if (m_pc >= m_script.commands.size() && m_wait_state == vm_wait_state::running)
        {
            m_wait_state = vm_wait_state::finished;
        }
    }

    void script_vm::execute_command(const parse_types::command &cmd)
    {
        std::visit([&](const auto &c)
                   {
                       using T = std::decay_t<decltype(c)>;
                       if constexpr (std::is_same_v<T, parse_types::lbg>)
                       {
                           m_bg.load_bg(c.slot, c.img_name);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::bg>)
                        {
                            if (!c.img_path.empty() && c.img_path[0] == '#')
                            {
                                uint32_t rgb = 0;
                                if (c.img_path.size() >= 7)
                                    rgb = uint32_t(std::strtoul(c.img_path.c_str() + 1, nullptr, 16));
                                const uint8_t r = uint8_t((rgb >> 16) & 0xFF);
                                const uint8_t g = uint8_t((rgb >> 8) & 0xFF);
                                const uint8_t b = uint8_t(rgb & 0xFF);
                                m_bg.load_color("s0_0", r, g, b);
                            }
                            else
                            {
                                m_bg.clear_slot("s0_0");
                                std::string img = c.img_path;
                                if (auto it = m_str_aliases.find(img); it != m_str_aliases.end())
                                    img = it->second;
                                m_bg.load_bg("s0_3", img);
                            }

                            const int dur = m_skip_mode ? 0 : c.duration_ms;
                            m_bg.flush(c.effect_id, dur);
                            m_sprites.flush(dur, m_skip_mode);
                            if (!m_skip_mode && dur > 0 && (m_bg.is_transitioning() || m_sprites.is_animating()))
                                m_wait_state = vm_wait_state::wait_flush;
                        }


                       else if constexpr (std::is_same_v<T, parse_types::lss>)
                       {
                           m_sprites.load_sprite(c.slot, c.char_id, c.pose_name);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::csp_slot>)
                       {
                           m_sprites.clear_sprite(c.slot);
                           m_bg.clear_slot(c.slot);
                           m_eq.clear_rain(c.slot);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::csp>)
                       {
                           if (c.sprite_id == -1)
                           {
                               m_sprites.clear_all();
                               m_eq.clear_all_rain();
                           }
                           else if (c.sprite_id <= -10 && c.sprite_id >= -19)
                           {
                               // csp -10 -> s0_*, csp -11 -> s1_*, csp -12 -> s2_*
                               const int set_idx = -c.sprite_id - 10;
                               const std::string prefix = "s" + std::to_string(set_idx) + "_";

                               std::vector<std::string> to_clear;
                               for (const auto &spr : m_sprites.get_active_sprites())
                               {
                                   if (spr.slot.starts_with(prefix))
                                       to_clear.push_back(spr.slot);
                               }
                               for (const auto &slot_name : to_clear)
                                   m_sprites.clear_sprite(slot_name);

                               for (int layer = 0; layer <= 32; ++layer)
                                   m_bg.clear_slot(prefix + std::to_string(layer));
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::spt>)
                       {
                           if (c.prop_name == "alpha")
                           {
                               m_sprites.set_sprite_alpha(c.slot, c.value, 0);
                               m_bg.set_slot_alpha(c.slot, uint8_t(std::clamp(c.value, 0, 255)));
                           }
                           else if (c.prop_name == "breakup")
                           {
                               m_sprites.set_sprite_breakup(c.slot, c.value, 0);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::aspt2>)
                       {
                           const int dur = m_skip_mode ? 0 : c.duration_ms;
                           if (c.move_type == "xpos")
                               m_sprites.set_sprite_x(c.slot, c.x, dur);
                           else if (c.move_type == "ypos")
                               m_sprites.set_sprite_y(c.slot, c.y, dur);
                           else if (c.move_type == "scalex")
                               m_sprites.set_sprite_scale_x(c.slot, c.x, dur);
                           else if (c.move_type == "scaley")
                               m_sprites.set_sprite_scale_y(c.slot, c.x, dur);
                           else if (c.move_type == "alpha")
                           {
                               m_sprites.set_sprite_alpha(c.slot, c.x, dur);
                               m_bg.set_slot_alpha(c.slot, uint8_t(std::clamp(c.x, 0, 255)));
                           }
                           else if (c.move_type == "breakup")
                               m_sprites.set_sprite_breakup(c.slot, c.x, dur);
                           else if (c.move_type == "darken_r")
                               m_sprites.set_sprite_darken(c.slot, uint8_t(c.x), uint8_t(c.x), uint8_t(c.x));
                       }

                       else if constexpr (std::is_same_v<T, parse_types::flush>)
                       {
                           const int dur = m_skip_mode ? 0 : c.duration;
                           m_bg.flush(c.effect_id, dur);
                           m_sprites.flush(dur, m_skip_mode);
                           if (!m_skip_mode && dur > 50)
                           {
                               m_wait_state = vm_wait_state::wait_flush;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::print_frame>)
                       {
                           const int dur = m_skip_mode ? 0 : c.duration_ms;
                           m_bg.flush(c.effect_id, dur);
                           m_sprites.flush(dur, m_skip_mode);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::waits>)
                       {
                           if (!m_skip_mode && c.duration_ms > 0)
                           {
                               m_wait_until_ms = SDL_GetTicks64() + uint64_t(c.duration_ms);
                               m_wait_state = vm_wait_state::wait_timer;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::monocro>)
                       {
                           m_eq.set_monochrome(c.enabled, c.r, c.g, c.b);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::rumble>)
                       {
                           if (!m_skip_mode && !m_eq.is_shaking())
                               m_eq.trigger_shake(c.intensity * 4, c.intensity * 4, c.duration_ms, 45, true);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::agpt>)
                       {
                           if (c.prop_name == "quakexcycle" || c.prop_name == "quakeycycle")
                           {
                               m_quake_cycle_ms = std::max(16, c.target_value);
                           }
                           else if (c.prop_name == "quakexamp")
                           {
                               if (c.duration_ms > 0 && !m_skip_mode)
                               {
                                   const int amp = (m_quake_amp_x > 0) ? m_quake_amp_x : c.target_value;
                                   m_eq.trigger_shake(amp, m_quake_amp_y, c.duration_ms, m_quake_cycle_ms, true);
                                   m_quake_amp_x = 0;
                               }
                               else
                               {
                                   m_quake_amp_x = c.target_value;
                               }
                           }
                           else if (c.prop_name == "quakeyamp")
                           {
                               if (c.duration_ms > 0 && !m_skip_mode)
                               {
                                   const int amp = (m_quake_amp_y > 0) ? m_quake_amp_y : c.target_value;
                                   m_eq.trigger_shake(m_quake_amp_x, amp, c.duration_ms, m_quake_cycle_ms, true);
                                   m_quake_amp_y = 0;
                               }
                               else
                               {
                                   m_quake_amp_y = c.target_value;
                               }
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::rain_load>)
                       {
                           m_eq.load_rain(c.slot);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::rain_params>)
                       {
                           m_eq.set_rain_params(c.slot, c.density, c.speed, c.angle);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::rain_state>)
                       {
                           m_eq.set_rain_paused(c.slot, c.paused);
                       }
                    else if constexpr (std::is_same_v<T, parse_types::z_order_override>)
                    {
                        const auto &[moved_slot, ref_slot] = c;
                        if (ref_slot == "s0_1")
                            m_eq.set_rain_behind_bg(moved_slot, true);
                        m_sprites.set_z_order_override(moved_slot, ref_slot);
                        m_bg.set_z_order_override(moved_slot, ref_slot);
                    }

                       else if constexpr (std::is_same_v<T, parse_types::screen_fx>)
                       {
                           if (!m_skip_mode)
                               m_eq.trigger_screen_fx(c.fx_name, c.param);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::bgmplay>)
                       {
                           const std::string key = "bgm_" + std::to_string(c.track_id);
                           auto it = m_str_aliases.find(key);
                           if (it != m_str_aliases.end())
                           {
                               std::filesystem::path p = std::filesystem::path(m_cfg.path_to_bgm) /
                                                         std::filesystem::path(it->second).filename();
                               m_audio.play_bgm_file(c.track_id, p.string(), c.volume, c.loop);
                               show_audio_toast("BGM #" + std::to_string(c.track_id) + " -> " + p.filename().string());
                           }
                           else
                           {
                               m_audio.play_bgm(c.track_id, c.volume, c.loop);
                               show_audio_toast("BGM #" + std::to_string(c.track_id) + " (direct)");
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::bgmstop>)
                       {
                           m_audio.stop_bgm();
                       }
                       else if constexpr (std::is_same_v<T, parse_types::bgmfade>)
                       {
                           m_audio.fade_bgm(0, m_skip_mode ? 0 : c.duration_ms);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::vol_bgm>)
                       {
                           if (c.volume >= 0)
                               m_audio.fade_bgm(c.volume, m_skip_mode ? 0 : c.duration_ms);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::meplay>)
                       {
                           const std::string id_str = std::to_string(c.sound_id);
                           auto it = m_str_aliases.find("me_" + id_str);
                           if (it == m_str_aliases.end())
                               it = m_str_aliases.find("se_" + id_str);
                           if (it != m_str_aliases.end())
                           {
                               const std::string fname = std::filesystem::path(it->second).filename().string();
                               const std::filesystem::path p = std::filesystem::path(m_cfg.path_to_se) / fname;
                               m_audio.play_se_file(c.channel + 16, p.string(), c.volume, true);
                               show_audio_toast("ME #" + id_str + " -> " + fname);
                           }
                           else
                           {
                               m_audio.play_me(c.channel, c.sound_id, c.volume, true);
                               show_audio_toast("ME #" + id_str + " (direct)");
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::seplay>)
                       {
                           const std::string key = "se_" + std::to_string(c.sound_id);
                           auto it = m_str_aliases.find(key);
                           if (it != m_str_aliases.end())
                           {
                               const std::string fname = std::filesystem::path(it->second).filename().string();
                               const std::filesystem::path p = std::filesystem::path(m_cfg.path_to_se) / fname;
                               m_audio.play_se_file(c.channel, p.string(), c.volume, false);
                               show_audio_toast("SE #" + std::to_string(c.sound_id) + " -> " + fname);
                           }
                           else
                           {
                               m_audio.play_se(c.channel, c.sound_id, c.volume, false);
                               show_audio_toast("SE #" + std::to_string(c.sound_id) + " (direct)");
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::sestop>)
                       {
                           if (c.channel < 0)
                               m_audio.stop_all_se();
                           else
                               m_audio.stop_se(c.channel);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::mestop>)
                       {
                           if (c.channel < 0)
                           {
                               for (int ch = 0; ch < 16; ++ch)
                               {
                                   m_audio.stop_me(ch);
                                   m_audio.stop_se(ch + 16);
                               }
                           }
                           else
                           {
                               m_audio.stop_me(c.channel);
                               m_audio.stop_se(c.channel + 16);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::vol_me>)
                       {
                           const int dur = m_skip_mode ? 0 : c.duration_ms;
                           if (c.volume < 0 || c.volume == 0)
                           {
                               m_audio.fade_me(c.channel, 0, dur);
                               if (dur == 0)
                               {
                                   m_audio.stop_me(c.channel);
                                   m_audio.stop_se(c.channel + 16);
                               }
                               else
                               {
                                   m_audio.stop_se(c.channel + 16);
                               }
                           }
                           else
                           {
                               m_audio.fade_me(c.channel, c.volume, dur);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::vol_mix_fade>)
                       {
                           const int dur = m_skip_mode ? 0 : c.duration_ms;
                           m_audio.fade_bgm(0, dur);
                           for (int ch = 0; ch < 16; ++ch)
                           {
                               m_audio.fade_me(ch, 0, dur);
                               if (dur == 0)
                                   m_audio.stop_se(ch + 16);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::movie>)
                       {
                           m_dialogue_box.hide_now();
                           m_name_box.hide_now();
                           const auto mode = c.click_to_skip
                                                 ? umi::skip_mode::enter_or_mouse
                                                 : umi::skip_mode::none;
                           if (m_video.play(c.file_path, mode))
                           {
                               m_wait_state = vm_wait_state::wait_video;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::speaker>)
                       {
                           m_current_speaker = (c.char_id == "non") ? "" : c.char_id;
                           switch_to_nvl_mode(false);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::set_window_mode>)
                       {
                           if (c.is_simple)
                           {
                               switch_to_nvl_mode(true);
                           }
                           else
                           {
                               m_current_speaker.clear();
                               m_name_box.hide();
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::textoff>)
                       {
                           m_text.clear();
                           m_pending_box_hide = true;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::texton>)
                       {
                           m_pending_box_hide = false;
                           m_dialogue_box.show();
                       }
                       else if constexpr (std::is_same_v<T, parse_types::dialogue>)
                       {
                           begin_dialogue(c);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::wait_on_d>)
                       {
                           if (!m_skip_mode && c.marker_index >= 0 && m_async_d_step <= c.marker_index)
                           {
                               m_waiting_d_target = c.marker_index;
                               m_wait_state = vm_wait_state::wait_dialogue;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::d_continue>)
                       {
                           if (m_segment_index < m_active_dialogue.segments.size())
                           {
                               m_wait_state = vm_wait_state::wait_dialogue;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::jump>)
                       {
                           if (c.is_gosub)
                               m_call_stack.push_back(m_pc);
                           jump_to_label(c.target_label);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::ret>)
                       {
                           if (!m_call_stack.empty())
                           {
                               m_pc = m_call_stack.back();
                               m_call_stack.pop_back();
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::sptwait>)
                       {
                           if (!m_skip_mode && m_sprites.is_animating())
                               m_wait_state = vm_wait_state::wait_flush;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::gptwait>)
                       {
                           if (!m_skip_mode && m_eq.is_shaking())
                               m_wait_state = vm_wait_state::wait_flush;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::set_var>)
                       {
                           if (c.is_add)
                               m_int_vars[c.var_index] += c.value;
                           else
                               m_int_vars[c.var_index] = c.value;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::cond_jump>)
                       {
                           const int lhs = m_int_vars[c.var_index];
                           bool cond = false;
                           switch (c.op)
                           {
                           case parse_types::cmp_op::EQ:
                               cond = (lhs == c.compare_value);
                               break;
                           case parse_types::cmp_op::NEQ:
                               cond = (lhs != c.compare_value);
                               break;
                           case parse_types::cmp_op::LT:
                               cond = (lhs < c.compare_value);
                               break;
                           case parse_types::cmp_op::GT:
                               cond = (lhs > c.compare_value);
                               break;
                           case parse_types::cmp_op::LTE:
                               cond = (lhs <= c.compare_value);
                               break;
                           case parse_types::cmp_op::GTE:
                               cond = (lhs >= c.compare_value);
                               break;
                           }
                           if (cond)
                           {
                               if (c.is_gosub)
                                   m_call_stack.push_back(m_pc);
                               jump_to_label(c.target_label);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::spriteset_enable>)
                       {

                       }
                       else if constexpr (std::is_same_v<T, parse_types::aspritesetpt>)
                       {
                           const int dur = m_skip_mode ? 0 : c.duration_ms;
                           const std::string prefix = "s" + std::to_string(c.set_id) + "_";
                           for (const auto &spr : m_sprites.get_active_sprites())
                           {
                               if (spr.slot.starts_with(prefix))
                               {
                                   if (c.move_type == "xpos")
                                       m_sprites.set_sprite_x(spr.slot, c.value, dur);
                                   else if (c.move_type == "ypos")
                                       m_sprites.set_sprite_y(spr.slot, c.value, dur);
                                   else if (c.move_type == "alpha")
                                       m_sprites.set_sprite_alpha(spr.slot, c.value, dur);
                                   else if (c.move_type == "breakup")
                                       m_sprites.set_sprite_breakup(spr.slot, c.value, dur);
                               }
                           }
                           if (c.move_type == "alpha")
                           {
                               const uint8_t a = uint8_t(std::clamp(c.value, 0, 255));
                               for (int layer = 0; layer <= 32; ++layer)
                                   m_bg.set_slot_alpha(prefix + std::to_string(layer), a);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::spritesetptwait>)
                       {
                           if (!m_skip_mode && (m_sprites.is_animating() || m_bg.is_transitioning()))
                               m_wait_state = vm_wait_state::wait_flush;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::reset_set>)
                       {
                           const std::string prefix = "s" + std::to_string(c.set_id) + "_";
                           std::vector<std::string> to_clear;
                           for (const auto &spr : m_sprites.get_active_sprites())
                           {
                               if (spr.slot.starts_with(prefix))
                                   to_clear.push_back(spr.slot);
                           }
                           for (const auto &slot_name : to_clear)
                           {
                               m_sprites.clear_sprite(slot_name);
                           }
                           for (int layer = 0; layer <= 32; ++layer)
                           {
                               m_bg.clear_slot(prefix + std::to_string(layer));
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::skip_off>)
                       {
                           m_skip_allowed = false;
                           m_skip_mode = false;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::skip_on>)
                       {
                           m_skip_allowed = true;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::log_reset>)
                       {
                           m_backlog.clear();
                           m_backlog_scroll = 0;
                           close_backlog();
                       }
                       else if constexpr (std::is_same_v<T, parse_types::anim2>)
                       {
                           std::string anim_id = c.anim_name;
                           if (auto it = m_str_aliases.find(anim_id); it != m_str_aliases.end())
                               anim_id = it->second;
                           m_bg.play_anim(c.slot, anim_id, c.mode);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::waitvideo>)
                       {
                           if (!m_skip_mode && m_bg.is_anim_playing())
                               m_wait_state = vm_wait_state::wait_flush;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::blend_mode2>)
                       {
                           m_sprites.set_sprite_blend_mode(c.slot, c.mode);
                           m_bg.set_slot_blend_mode(c.slot, c.mode);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::set_scale_center>)
                       {
                           m_sprites.set_scale_center(c.slot, c.cx, c.cy);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::vsp2>)
                       {
                           m_sprites.set_sprite_visible(c.slot, c.visible);
                           m_bg.set_slot_visible(c.slot, c.visible);
                       } },
                   cmd);
    }
    // --- Event Handling, Update & Render --------------------------------------
    void script_vm::handle_event(const SDL_Event &e)
    {
        if (e.type == SDL_QUIT)
        {
            m_window_open = false;
            return;
        }
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_RESIZED)
        {
            m_win_w = e.window.data1;
            m_win_h = e.window.data2;
            m_bg.set_screen_size(m_win_w, m_win_h);
            m_sprites.set_screen_size(m_win_w, m_win_h);
            m_mouths.set_screen_size(m_win_w, m_win_h);
            m_eq.set_screen_size(m_win_w, m_win_h);
            update_ui_layout();
            return;
        }
        if (m_settings_open)
        {
            if (e.type == SDL_KEYDOWN)
            {
                const SDL_Keycode key = e.key.keysym.sym;
                if (key == SDLK_ESCAPE || key == SDLK_o || key == SDLK_RETURN)
                {
                    close_settings();
                }
                else if (key == SDLK_UP)
                {
                    m_settings_cursor = (m_settings_cursor + 3) % 4;
                    rebuild_settings_view();
                }
                else if (key == SDLK_DOWN)
                {
                    m_settings_cursor = (m_settings_cursor + 1) % 4;
                    rebuild_settings_view();
                }
                else if (key == SDLK_LEFT || key == SDLK_RIGHT)
                {
                    const float delta = (key == SDLK_RIGHT) ? 0.05f : -0.05f;
                    if (m_settings_cursor == 0)
                        set_master_volume(m_cfg.master_volume + delta);
                    else if (m_settings_cursor == 1)
                        set_bgm_volume(m_cfg.bgm_volume + delta);
                    else if (m_settings_cursor == 2)
                        set_se_volume(m_cfg.se_volume + delta);
                    else if (m_settings_cursor == 3)
                        set_voice_volume(m_cfg.voice_volume + delta);
                    rebuild_settings_view();
                }
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT)
            {
                close_settings();
            }
            return;
        }
        if (m_backlog_open)
        {
            constexpr size_t k_visible_items = 6;
            const size_t max_scroll = (m_backlog.size() > k_visible_items)
                                          ? (m_backlog.size() - k_visible_items)
                                          : 0;
            if (e.type == SDL_KEYDOWN)
            {
                const SDL_Keycode key = e.key.keysym.sym;
                if (key == SDLK_ESCAPE || key == SDLK_BACKSPACE)
                {
                    close_backlog();
                }
                else if (key == SDLK_UP)
                {
                    if (m_backlog_scroll > 0)
                    {
                        --m_backlog_scroll;
                        rebuild_backlog_view();
                    }
                }
                else if (key == SDLK_DOWN)
                {
                    if (m_backlog_scroll < max_scroll)
                    {
                        ++m_backlog_scroll;
                        rebuild_backlog_view();
                    }
                    else
                    {
                        close_backlog();
                    }
                }
                else if (key == SDLK_v)
                {
                    const size_t end_idx = std::min(m_backlog.size(), m_backlog_scroll + k_visible_items);
                    for (size_t i = end_idx; i > m_backlog_scroll; --i)
                    {
                        const auto &ent = m_backlog[i - 1];
                        if (!ent.voice_file_id.empty())
                        {
                            m_audio.play_voice(ent.voice_char_id, ent.voice_file_id, 100);
                            break;
                        }
                    }
                }
            }
            else if (e.type == SDL_MOUSEWHEEL)
            {
                if (e.wheel.y > 0 && m_backlog_scroll > 0)
                {
                    --m_backlog_scroll;
                    rebuild_backlog_view();
                }
                else if (e.wheel.y < 0)
                {
                    if (m_backlog_scroll < max_scroll)
                    {
                        ++m_backlog_scroll;
                        rebuild_backlog_view();
                    }
                    else
                    {
                        close_backlog();
                    }
                }
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_RIGHT)
            {
                close_backlog();
            }
            return;
        }
        if ((e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_UP) ||
            (e.type == SDL_MOUSEWHEEL && e.wheel.y > 0))
        {
            open_backlog();
            return;
        }
        if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_o)
        {
            open_settings();
            return;
        }
        if (m_wait_state == vm_wait_state::wait_video)
        {
            m_video.handle_event(e);
            return;
        }
        if (e.type == SDL_KEYDOWN)
        {
            const SDL_Keycode key = e.key.keysym.sym;
            if (key == SDLK_ESCAPE)
            {
                m_window_open = false;
                return;
            }
            if (key == SDLK_a)
            {
                m_auto_mode = !m_auto_mode;
                std::cout << "[VM] Auto mode: " << (m_auto_mode ? "ON" : "OFF") << "\n";
                return;
            }
            if (key == SDLK_LCTRL || key == SDLK_RCTRL)
            {
                if (m_skip_allowed)
                    m_skip_mode = true;
                return;
            }
            if (key == SDLK_h)
            {
                m_ui_hidden = !m_ui_hidden;
                return;
            }
        }
        else if (e.type == SDL_KEYUP)
        {
            const SDL_Keycode key = e.key.keysym.sym;
            if (key == SDLK_LCTRL || key == SDLK_RCTRL)
            {
                m_skip_mode = false;
                return;
            }
        }
        const bool advance_clicked =
            (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) ||
            (e.type == SDL_KEYDOWN && (e.key.keysym.sym == SDLK_SPACE ||
                                       e.key.keysym.sym == SDLK_RETURN ||
                                       e.key.keysym.sym == SDLK_KP_ENTER));

        if (advance_clicked)
        {
            if (m_ui_hidden)
            {
                m_ui_hidden = false;
                return;
            }
            if (m_wait_state == vm_wait_state::wait_dialogue)
            {
                if (m_text.next())
                {
                    m_audio.stop_voice();
                    if (m_active_dialogue.is_async && m_waiting_d_target >= 0)
                    {
                        ++m_async_d_step;
                        m_waiting_d_target = -1;
                        m_wait_state = vm_wait_state::running;
                    }
                    else
                    {
                        const auto &prev_seg = m_active_dialogue.segments[m_segment_index - 1];
                        if (prev_seg.end_act == parse_types::segment_end_act::WAIT_CLEAR && !m_nvl_mode)
                            m_text.clear();
                        present_next_segment();
                    }
                }
            }
            else if (m_wait_state == vm_wait_state::wait_flush)
            {
                m_bg.finish_transition();
                m_sprites.flush(0, true);
                m_wait_state = vm_wait_state::running;
            }
            else if (m_wait_state == vm_wait_state::wait_timer)
            {
                m_wait_state = vm_wait_state::running;
            }
        }
    }
    void script_vm::update()
    {
        if (m_backlog_open)
        {
            m_audio.update();
            m_backlog_box.update();
            m_backlog_text.update();
            return;
        }
        if (m_settings_open)
        {
            m_audio.update();
            m_settings_box.update();
            m_settings_text.update();
            return;
        }
        const uint64_t now = SDL_GetTicks64();
        if (m_wait_state == vm_wait_state::wait_video)
        {
            m_video.update();
            if (!m_video.is_playing())
                m_wait_state = vm_wait_state::running;
        }
        else if (m_wait_state == vm_wait_state::wait_timer)
        {
            if (now >= m_wait_until_ms || m_skip_mode)
                m_wait_state = vm_wait_state::running;
        }
        /*else if (m_wait_state == vm_wait_state::wait_flush)
        {
            if ((!m_bg.is_transitioning() && !m_sprites.is_animating() && !m_eq.is_shaking()) || m_skip_mode)
                m_wait_state = vm_wait_state::running;
        }*/
        else if (m_wait_state == vm_wait_state::wait_flush)
        {
            if ((!m_bg.is_transitioning() && !m_bg.is_anim_playing() && !m_sprites.is_animating() && !m_eq.is_shaking()) || m_skip_mode)
                m_wait_state = vm_wait_state::running;
        }

        else if (m_wait_state == vm_wait_state::wait_dialogue)
        {
            if (m_skip_mode)
            {
                m_text.skip();
                if (now >= m_skip_next_ms)
                {
                    m_skip_next_ms = now + 45; // ~22 lines/sec smooth VN skip
                    m_audio.stop_voice();
                    if (m_active_dialogue.is_async && m_waiting_d_target >= 0)
                    {
                        ++m_async_d_step;
                        m_waiting_d_target = -1;
                        m_wait_state = vm_wait_state::running;
                    }
                    else
                    {
                        if (m_segment_index > 0)
                        {
                            const auto &prev_seg = m_active_dialogue.segments[m_segment_index - 1];
                            if (prev_seg.end_act == parse_types::segment_end_act::WAIT_CLEAR && !m_nvl_mode)
                                m_text.clear();
                        }
                        present_next_segment();
                    }
                }
            }

            else if (m_auto_mode && m_text.is_finished() && !m_audio.is_voice_playing())
            {
                if (m_auto_next_ms == 0)
                    m_auto_next_ms = now + 900;
                else if (now >= m_auto_next_ms)
                {
                    m_auto_next_ms = 0;
                    if (m_active_dialogue.is_async && m_waiting_d_target >= 0)
                    {
                        ++m_async_d_step;
                        m_waiting_d_target = -1;
                        m_wait_state = vm_wait_state::running;
                    }
                    else
                    {
                        present_next_segment();
                    }
                }
            }
        }
        if (m_wait_state == vm_wait_state::running)
            step_commands();
        m_mouths.set_talking_state(m_current_speaker, m_audio.is_voice_playing());
        m_audio.update();
        m_bg.update();
        m_sprites.update();
        m_mouths.update();
        m_eq.update();
        m_text.update();
        m_name_text.update();
        if (m_toast_hide_ms > 0 && SDL_GetTicks64() >= m_toast_hide_ms)
        {
            m_toast_box.hide();
            m_toast_hide_ms = 0;
        }
        m_toast_box.update();
        m_toast_text.update();
        m_dialogue_box.update();
        m_name_box.update();
    }
    void script_vm::render()
    {
        if (!m_ren)
            return;
        SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 255);
        SDL_RenderClear(m_ren);
        if (m_wait_state == vm_wait_state::wait_video && m_video.is_playing())
        {
            m_video.render();
            SDL_RenderPresent(m_ren);
            return;
        }
        // 1. Stage layers with camera shake viewport
        const SDL_Point cam = m_eq.get_camera_offset();
        const SDL_Rect stage_vp{cam.x, cam.y, m_win_w, m_win_h};
        SDL_RenderSetViewport(m_ren, &stage_vp);
        m_eq.render_window_weather();
        if (m_bg.has_visible_window_bg())
            m_eq.render_window_weather();
        m_bg.render();
        m_eq.render_back_weather();
        m_sprites.render();
        m_mouths.render(m_sprites.get_active_sprites());
        // 2. Full-screen overlays (foreground rain, flashes, monochrome)
        SDL_RenderSetViewport(m_ren, nullptr);
        m_eq.render_front_fx();
        // 3. Dialogue UI layer (toggleable with 'H')
        if (!m_ui_hidden)
        {
            m_dialogue_box.render(m_ren);
            m_text.set_opacity(m_dialogue_box.alpha());
            m_text.render();
            if (!m_nvl_mode)
            {
                m_name_box.render(m_ren);
                m_name_text.set_opacity(m_name_box.alpha());
                m_name_text.render();
            }
        }
        // 4. Backlog (History) overlay
        if (m_backlog_open)
        {
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 185);
            const SDL_Rect full{0, 0, m_win_w, m_win_h};
            SDL_RenderFillRect(m_ren, &full);
            m_backlog_box.render(m_ren);
            m_backlog_text.set_opacity(m_backlog_box.alpha());
            m_backlog_text.render();
        }
        // 5. Audio Settings overlay
        if (m_settings_open)
        {
            SDL_SetRenderDrawBlendMode(m_ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 185);
            const SDL_Rect full{0, 0, m_win_w, m_win_h};
            SDL_RenderFillRect(m_ren, &full);
            m_settings_box.render(m_ren);
            m_settings_text.set_opacity(m_settings_box.alpha());
            m_settings_text.render();
        }
        SDL_RenderPresent(m_ren);
    }
    void script_vm::run_main_loop()
    {
        SDL_Event event;
        constexpr uint32_t k_active_frame_ms = 16; // 60 fps during animations
        constexpr uint32_t k_idle_frame_ms = 50;   // 20 fps without

        while (is_running())
        {
            const uint64_t frame_start = SDL_GetTicks64();

            const bool is_scene_active =
                m_skip_mode ||
                m_bg.is_transitioning() ||
                m_sprites.is_animating() ||
                m_mouths.is_animating() ||
                m_eq.is_shaking() ||
                !m_text.is_finished() ||
                (m_wait_state == vm_wait_state::wait_video);

            if (is_scene_active)
            {
                while (SDL_PollEvent(&event))
                    handle_event(event);
            }
            else
            {
                // sleep
                if (SDL_WaitEventTimeout(&event, int(k_idle_frame_ms)))
                {
                    handle_event(event);
                    while (SDL_PollEvent(&event))
                        handle_event(event);
                }
            }

            const Uint32 win_flags = SDL_GetWindowFlags(m_window);
            if (win_flags & SDL_WINDOW_MINIMIZED)
            {
                SDL_Delay(65);
                continue;
            }

            update();
            render();

            const uint32_t target_ms = is_scene_active ? k_active_frame_ms : k_idle_frame_ms;
            const uint64_t frame_elapsed = SDL_GetTicks64() - frame_start;
            if (frame_elapsed < target_ms)
            {
                SDL_Delay(uint32_t(target_ms - frame_elapsed));
            }
        }
    }

} // namespace umi::core
