#include "core/vm.h"
#include "stb/stb_image.h"
#include "platform/include/filesystem.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <sstream>

namespace umi::core
{
    extern "C"
    {
        struct stb_vorbis;
        struct stb_vorbis_info
        {
            unsigned int sample_rate;
            int channels;
            unsigned int setup_memory_required;
            unsigned int setup_temp_memory_required;
            unsigned int temp_memory_required;
            int max_frame_size;
        };
        stb_vorbis *stb_vorbis_open_filename(const char *filename, int *error, const void *alloc_buffer);
        stb_vorbis_info stb_vorbis_get_info(stb_vorbis *f);
        int stb_vorbis_get_samples_short_interleaved(stb_vorbis *f, int channels, short *buffer, int num_shorts);
        void stb_vorbis_close(stb_vorbis *f);
    }

    void script_vm::clear_shsm()
    {
        if (m_shsm.tex)
        {
            SDL_DestroyTexture(m_shsm.tex);
            m_shsm.tex = nullptr;
        }
        m_shsm.tex_w = 0;
        m_shsm.tex_h = 0;
        m_shsm.active = false;
    }

    std::vector<uint8_t> script_vm::extract_voice_amplitudes(
        const std::string &char_id,
        const std::string &voice_id) const
    {
        std::vector<uint8_t> timeline;
        if (voice_id.empty())
            return timeline;

        std::filesystem::path p;
        const std::filesystem::path base_dir(m_cfg.path_to_voice);

        for (const auto &cand : {
                 base_dir / char_id / (voice_id + ".ogg"),
                 base_dir / (voice_id + ".ogg")})
        {
            if (!char_id.empty() || cand != base_dir / char_id / (voice_id + ".ogg"))
            {
                if (std::filesystem::exists(cand))
                {
                    p = cand;
                    break;
                }
            }
        }

        if (p.empty() && std::filesystem::exists(base_dir))
        {
            const std::string target_name = voice_id + ".ogg";
            std::error_code ec;
            for (const auto &entry : std::filesystem::recursive_directory_iterator(base_dir, ec))
            {
                if (entry.is_regular_file(ec) && entry.path().filename() == target_name)
                {
                    p = entry.path();
                    break;
                }
            }
        }

        if (p.empty())
        {
            std::cerr << "[LIPSYNC WARN] Voice file not found: " << voice_id << ".ogg in " << base_dir << "\n";
            return timeline;
        }

        int err = 0;
        stb_vorbis *v = stb_vorbis_open_filename(p.string().c_str(), &err, nullptr);
        if (!v)
            return timeline;

        const stb_vorbis_info info = stb_vorbis_get_info(v);
        if (info.sample_rate == 0 || info.channels <= 0)
        {
            stb_vorbis_close(v);
            return timeline;
        }

        const int samples_per_step = std::max(1, int(info.sample_rate / 25));
        const int shorts_per_step = samples_per_step * info.channels;
        std::vector<short> pcm_chunk(size_t(shorts_per_step), 0);

        std::vector<float> rms_values;
        while (true)
        {
            const int n = stb_vorbis_get_samples_short_interleaved(v, info.channels, pcm_chunk.data(), shorts_per_step);
            if (n <= 0)
                break;

            double sum_sq = 0.0;
            const int total_shorts = n * info.channels;
            for (int i = 0; i < total_shorts; ++i)
            {
                const double s = double(pcm_chunk[size_t(i)]) / 32768.0;
                sum_sq += s * s;
            }
            rms_values.push_back(float(std::sqrt(sum_sq / double(std::max(1, total_shorts)))));
        }
        stb_vorbis_close(v);

        timeline.reserve(rms_values.size());
        uint8_t prev_state = 0;

        for (size_t i = 0; i < rms_values.size(); ++i)
        {
            const float r = rms_values[i];

            float local_peak = 0.022f;
            const size_t win_start = (i >= 12) ? (i - 12) : 0;
            for (size_t j = win_start; j <= i; ++j)
            {
                if (rms_values[j] > local_peak)
                    local_peak = rms_values[j];
            }

            if (r < 0.008f)
            {
                timeline.push_back(0);
                prev_state = 0;
                continue;
            }

            const float norm = std::min(1.0f, r / local_peak);
            const float prev_r = (i > 0) ? rms_values[i - 1] : 0.0f;
            const bool syllable_dip = (prev_r > 0.015f) && (r < prev_r * 0.68f);

            uint8_t state = 0;
            if (syllable_dip)
            {
                // from 2 we jump to 1
                state = (prev_state == 2) ? 1 : 0;
            }
            else if (norm >= 0.52f)
            {
                state = 2; // open
            }
            else if (norm >= 0.20f)
            {
                state = 1; // slightly open
            }
            else
            {
                state = 0; // closed 
            }

            timeline.push_back(state);
            prev_state = state;
        }

        return timeline;
    }

    script_vm::~script_vm()
    {
        shutdown();
    }

    void script_vm::show_audio_toast(const std::string &label)
    {
        std::cout << "[AUDIO] " << label << "\n";
    }

    void script_vm::load_functions_lib(const std::filesystem::path &lib_path)
    {
        if (lib_path.empty() || !umi::fs::exists(lib_path))
            return;

        m_stdlib = umi::load_and_parse_script(lib_path, {}, {}, lib_path.parent_path());
        std::cout << "[VM] Loaded functions library " << lib_path.filename().string()
                  << " (" << m_stdlib.commands.size() << " commands, "
                  << m_stdlib.labels.size() << " functions/labels)\n";
    }

    std::string script_vm::resolve_str(const std::string &raw) const
    {
        if (raw.rfind("@arr:", 0) == 0)
        {
            const size_t p1 = 5;
            const size_t p2 = raw.find(':', p1);
            const size_t p3 = (p2 != std::string::npos) ? raw.find(':', p2 + 1) : std::string::npos;
            if (p2 != std::string::npos && p3 != std::string::npos)
            {
                const std::string name = raw.substr(p1, p2 - p1);
                const int lit = std::atoi(raw.substr(p2 + 1, p3 - p2 - 1).c_str());
                const int v_idx = std::atoi(raw.substr(p3 + 1).c_str());
                const int idx = lit + ((v_idx >= 0 && size_t(v_idx) < m_int_vars.size()) ? m_int_vars[size_t(v_idx)] : 0);

                if (auto sit = m_str_arrays.find(name); sit != m_str_arrays.end())
                {
                    if (idx >= 0 && size_t(idx) < sit->second.size())
                        return sit->second[size_t(idx)];
                    return "";
                }
                if (auto iit = m_int_arrays.find(name); iit != m_int_arrays.end())
                {
                    if (idx >= 0 && size_t(idx) < iit->second.size())
                        return std::to_string(iit->second[size_t(idx)]);
                    return "0";
                }
            }
            return "";
        }

        if (raw.empty())
            return raw;
        if (raw[0] == '$')
        {
            const size_t idx = size_t(std::atoi(raw.c_str() + 1));
            return (idx < m_str_vars.size()) ? m_str_vars[idx] : std::string{};
        }
        if (raw[0] == '%')
        {
            const size_t idx = size_t(std::atoi(raw.c_str() + 1));
            return (idx < m_int_vars.size()) ? std::to_string(m_int_vars[idx]) : "0";
        }
        if (auto sit = m_str_aliases.find(raw); sit != m_str_aliases.end())
            return sit->second;
        if (auto nit = m_num_aliases.find(raw); nit != m_num_aliases.end())
            return std::to_string(nit->second);
        return raw;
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

        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");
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

        // initialize audio subsystem with exact config.ini directories
        if (!m_audio.init(assets_parent))
        {
            shutdown();
            return false;
        }
        m_audio.set_category_dirs(cfg.path_to_bgm, cfg.path_to_se, cfg.path_to_voice);
        m_audio.set_master_volume(cfg.master_volume);
        m_audio.set_all_volumes(cfg.bgm_volume, cfg.se_volume, cfg.voice_volume);

        // initialize video subsystem
        if (!m_video.init(m_ren, cfg.path_to_movie, m_win_w, m_win_h))
        {
            shutdown();
            return false;
        }

        // Initialize background engine
        if (!m_bg.init(m_ren, m_win_w, m_win_h, assets_parent))
        {
            shutdown();
            return false;
        }
        m_bg.set_bg_subdir(bg_p.filename().string());
        m_bg.set_anim_dir(cfg.path_to_anim);
        m_bg.set_quality(cfg.bg_quality);
        m_bg.set_aspect_mode(umi::graphics::aspect_mode::fit);
        m_overlay.init(m_ren, assets_parent, cfg.resolve_font_path().string(), m_win_w, m_win_h);

        // initialize sprite & mouth engines
        if (!m_sprites.init(m_ren, cfg.path_to_sprites, m_win_w, m_win_h) ||
            !m_mouths.init(m_ren, cfg.path_to_sprites, m_win_w, m_win_h, cfg.default_cfg))
        {
            shutdown();
            return false;
        }
        m_sprites.set_costume_folder(cfg.costume_folder);

        m_bg.load_default_pivots(cfg.default_cfg);
        m_sprites.load_sprite_anchors(cfg.default_cfg);

        // initialize screen FX & weather engine
        if (!m_eq.init(m_ren, m_win_w, m_win_h))
        {
            shutdown();
            return false;
        }

        // initialize fonts and SDF Text Boxes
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
            // Umineko characters 
            {"kin", "Kinzo"},
            {"ki2", "Kinzo"},
            {"kin2", "Kinzo"},
            {"kra", "Krauss"},
            {"kr2", "Krauss"},
            {"nat", "Natsuhi"},
            {"na3", "Natsuhi"},
            {"jes", "Jessica"},
            {"je2", "Jessica"},
            {"eva", "Eva"},
            {"ev2", "Eva-Beatrice"},
            {"ev3", "Eva"},
            {"eva_b", "Eva-Beatrice"},
            {"hid", "Hideyoshi"},
            {"hi2", "Hideyoshi"},
            {"geo", "George"},
            {"ge2", "George"},
            {"rud", "Rudolf"},
            {"ru2", "Rudolf"},
            {"kir", "Kyrie"},
            {"ki3", "Kyrie"},
            {"but", "Battler"},
            {"bu2", "Battler"},
            {"bu3", "Black Battler"},
            {"but2", "Battler"},
            {"but3", "Black Battler"},
            {"enj", "Ange"},
            {"en2", "Ange"},
            {"en3", "Ange"},
            {"ros", "Rosa"},
            {"ro2", "Rosa"},
            {"mar", "Maria"},
            {"ma2", "Maria"},
            {"rio", "Lion"},
            {"lio", "Lion"},
            {"gen", "Genji"},
            {"ge3", "Genji"},
            {"sha", "Shannon"},
            {"sh2", "Shannon"},
            {"kan", "Kanon"},
            {"ka2", "Kanon"},
            {"goh", "Gohda"},
            {"kum", "Kumasawa"},
            {"kum2", "Kumasawa"},
            {"ku2", "Clair"},
            {"cur", "Clair"},
            {"nan", "Nanjo"},
            {"na2", "Nanjo"},
            {"nan2", "Masayuki Nanjo"},
            {"bea", "Beatrice"},
            {"be2", "Beatrice"},
            {"be3", "Beatrice"},
            {"be4", "Beatrice"},
            {"be5", "Beatrice"},
            {"bea_k", "Beatrice"},
            {"ber", "Bernkastel"},
            {"be_k", "Bernkastel"},
            {"lam", "Lambdadelta"},
            {"wal", "Virgilia"},
            {"vir", "Virgilia"},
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

            // voice ID 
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
            {"60", "???"},
            {"99", "???"}};

        if (!cfg.includes_scripts.empty())
        {
            const std::filesystem::path inc_dir(cfg.includes_scripts);
            const std::filesystem::path main_umi = inc_dir / "include.umi";
            if (umi::fs::exists(main_umi))
            {
                m_stdlib = umi::load_and_parse_script(main_umi, {}, {}, inc_dir);
                std::cout << "[VM] Loaded stdlib " << main_umi.filename().string()
                          << " (" << m_stdlib.commands.size() << " commands, "
                          << m_stdlib.labels.size() << " functions/labels)\n";
            }
            else
            {
                std::cerr << "[VM WARN] Main include file not found: " << main_umi << "\n";
            }
        }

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
        m_overlay.shutdown();
        clear_select();

        if (m_ren)
        {
            if (m_stage_cache_tex)
            {
                SDL_DestroyTexture(m_stage_cache_tex);
                m_stage_cache_tex = nullptr;
            }
            m_stage_cache_valid = false;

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
        const std::filesystem::path run_path =
            std::filesystem::path(m_cfg.root_dir) /
            (std::to_string(episode) + "-" + std::to_string(chapter) + ".umi");

        return load_script_files(run_path);
    }

    bool script_vm::load_script_files(const std::filesystem::path &script_path)
    {
        if (!umi::fs::exists(script_path))
        {
            std::cerr << "[VM ERROR] Script not found: " << script_path << "\n";
            return false;
        }
        m_audio.clear_cache();
        m_bg.clear_cache();
        m_eq.clear_all_particles();
        m_mouths.clear_cache();
        m_backlog.clear();
        m_buttons.reset();
        close_backlog();
        close_settings();

        const std::filesystem::path inc_dir = m_cfg.includes_scripts.empty()
                                                  ? script_path.parent_path()
                                                  : std::filesystem::path(m_cfg.includes_scripts);

        m_script = umi::load_and_parse_script(script_path, m_stdlib.defines, m_stdlib.changes, inc_dir);

        if (!m_stdlib.commands.empty())
        {
            // we put a protective end at the end of the chapter plot so that it does not fall into the library of functions
            m_script.commands.push_back(parse_types::end{});

            const size_t base_offset = m_script.commands.size();
            m_script.commands.insert(
                m_script.commands.end(),
                m_stdlib.commands.begin(),
                m_stdlib.commands.end());

            for (size_t i = base_offset; i < m_script.commands.size(); ++i)
            {
                if (auto *fl = std::get_if<parse_types::for_loop>(&m_script.commands[i]))
                    fl->end_pc += base_offset;
                else if (auto *fe = std::get_if<parse_types::for_end>(&m_script.commands[i]))
                    fe->start_pc += base_offset;
                else if (auto *ic = std::get_if<parse_types::if_cmd>(&m_script.commands[i]); ic && ic->skip_to_pc > 0)
                    ic->skip_to_pc += base_offset;
                else if (auto *ec = std::get_if<parse_types::else_cmd>(&m_script.commands[i]); ec && ec->skip_to_pc > 0)
                    ec->skip_to_pc += base_offset;
            }

            for (const auto &[lbl_name, lbl_idx] : m_stdlib.labels)
            {
                // do not overwrite the plot tags of the chapter itself if the names suddenly coincide
                if (m_script.labels.find(lbl_name) == m_script.labels.end())
                    m_script.labels[lbl_name] = base_offset + lbl_idx;
            }
        }

        umi::log_unknown_commands(m_script, script_path.filename().string());

        std::fill(m_int_vars.begin(), m_int_vars.end(), 0);
        for (auto &s : m_str_vars)
            s.clear();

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
        for (char &ch : clean)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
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
    // ------------------------------------------------- Audio Settings Overlay -----------------------------------------------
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

    void script_vm::clear_select()
    {
        for (auto &item : m_select_items)
        {
            if (item)
            {
                item->box.release();
                item->label.shutdown();
            }
        }
        m_select_items.clear();
        m_select_cursor = 0;
    }

    void script_vm::update_select_layout()
    {
        if (m_select_items.empty())
            return;

        const size_t count = m_select_items.size();
        const int btn_w = int(float(m_win_w) * 0.56f);
        const int btn_h = int(float(m_win_h) * 0.068f);
        const int gap = int(float(m_win_h) * 0.018f);

        const int total_h = int(count) * btn_h + int(count > 0 ? count - 1 : 0) * gap;
        const int area_h = m_ui_hidden ? m_win_h : int(float(m_win_h) * 0.66f);
        const int start_x = (m_win_w - btn_w) / 2;
        const int start_y = std::max(24, (area_h - total_h) / 2);

        const uint16_t inst = static_cast<uint16_t>(umi::graphics::text_speed::instant);

        for (size_t i = 0; i < count; ++i)
        {
            auto &item = *m_select_items[i];
            const bool selected = (int(i) == m_select_cursor);

            item.rect = SDL_Rect{start_x, start_y + int(i) * (btn_h + gap), btn_w, btn_h};
            item.box.set_rect(item.rect);
            item.box.set_padding(24, 10, 24, 10);

            auto style = umi::graphics::frame_style::nameplate();
            if (selected)
            {
                style.fill = SDL_Color{28, 36, 68, 240};
                style.fill_bottom = SDL_Color{16, 22, 44, 245};
                style.border = SDL_Color{255, 215, 90, 255};
                style.border_width = 2;
            }
            else
            {
                style.fill = SDL_Color{14, 16, 28, 220};
                style.fill_bottom = SDL_Color{10, 12, 22, 230};
                style.border = SDL_Color{120, 130, 160, 200};
                style.border_width = 1;
            }
            item.box.set_style(style);

            item.box.set_style(style);

            const SDL_Rect cr = item.box.content_rect();
            item.label.set_box(cr.x, cr.y, cr.w);
            item.label.clear();

            const std::string prefix = selected ? ">  " : "   ";
            const auto col = selected ? umi::graphics::text_color_id::yellow
                                      : umi::graphics::text_color_id::white;
            item.label.print(prefix + item.text, col, inst);
        }
    }

    void script_vm::begin_select(const parse_types::select &sel)
    {
        clear_select();
        if (sel.options.empty())
            return;

        if (m_skip_mode)
        {
            jump_to_label(sel.options[0].target_label);
            return;
        }

        m_auto_mode = false;
        const std::string font_path = m_cfg.resolve_font_path().string();
        const uint16_t font_sz = uint16_t(m_cfg.font_size);

        m_select_items.reserve(sel.options.size());
        for (size_t i = 0; i < sel.options.size(); ++i)
        {
            std::string txt = sel.options[i].text;
            if (txt.size() >= 2 && txt.front() == '"' && txt.back() == '"')
                txt = txt.substr(1, txt.size() - 2);
            else
                txt = resolve_str(txt);

            auto item = std::make_unique<select_item_ui>();
            item->text = std::move(txt);
            item->target_label = sel.options[i].target_label;
            item->label.init(m_ren, font_path, font_sz);
            item->box.set_fade_time(0.12f, 0.0f);
            item->box.show();
            item->box.show_now();
            m_select_items.push_back(std::move(item));
        }

        m_select_cursor = 0;
        update_select_layout();
        m_wait_state = vm_wait_state::wait_select;
        m_stage_cache_valid = false;
    }

    // --------------------------------- Dialogue & Segment Progression ---------------------------------------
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
                if (!seg.voice_char_id.empty())
                    m_current_speaker = seg.voice_char_id;

                auto amps = extract_voice_amplitudes(seg.voice_char_id, seg.voice_file_id);
                m_audio.play_voice(seg.voice_char_id, seg.voice_file_id, 100);
                m_mouths.set_voice_amplitudes(std::move(amps));
                m_mouths.set_talking_state(m_current_speaker, true);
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

    // -------------------------- Command Execution --------------------------------------------
    void script_vm::step_commands()
    {
        int safety_budget = 1000000000;
        const uint64_t start_ms = SDL_GetTicks64();

        while (m_wait_state == vm_wait_state::running && m_pc < m_script.commands.size() && --safety_budget > 0)
        {
            const auto &cmd = m_script.commands[m_pc++];
            execute_command(cmd);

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
        auto resolve_slot = [&](const std::string &raw) -> std::string
        {
            if (raw.empty())
                return raw;
            if (raw[0] == '%')
                return std::to_string(m_int_vars[std::atoi(raw.c_str() + 1)]);
            if (raw[0] == '$')
                return m_str_vars[std::atoi(raw.c_str() + 1)];
            if (auto nit = m_num_aliases.find(raw); nit != m_num_aliases.end())
                return std::to_string(nit->second);
            if (auto sit = m_str_aliases.find(raw); sit != m_str_aliases.end())
                return sit->second;
            return raw;
        };

        auto resolve_str = [&](const std::string &raw) -> std::string
        {
            return this->resolve_str(raw);
        };

        auto eval = [&](const parse_types::int_arg &arg) -> int
        {
            if (!arg.arr_name.empty())
            {
                const int idx = arg.arr_idx_lit +
                                ((arg.arr_idx_var >= 0 && size_t(arg.arr_idx_var) < m_int_vars.size())
                                     ? m_int_vars[size_t(arg.arr_idx_var)]
                                     : 0);
                int elem_val = 0;
                if (auto it = m_int_arrays.find(arg.arr_name); it != m_int_arrays.end())
                {
                    if (idx >= 0 && size_t(idx) < it->second.size())
                        elem_val = it->second[size_t(idx)];
                }
                return arg.literal + arg.var_sign * elem_val;
            }

            int val = arg.literal;
            if (arg.var_idx >= 0 && size_t(arg.var_idx) < m_int_vars.size())
                val += arg.var_sign * m_int_vars[size_t(arg.var_idx)];
            return val;
        };

        auto invoke_script_func = [&](const std::string &raw_name, const std::vector<std::string> &args) -> bool
        {
            std::string fn_key = raw_name;
            for (char &ch : fn_key)
                ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (!fn_key.empty() && fn_key.front() == '&')
                fn_key.erase(0, 1);

            const std::string label_key = "&" + fn_key;
            auto it = m_script.labels.find(label_key);
            if (it == m_script.labels.end())
                return false;

            for (int k = 0; k < 10; ++k)
            {
                m_int_vars[900 + k] = 0;
                m_str_vars[900 + k].clear();
            }

            for (size_t i = 0; i < args.size() && i < 10; ++i)
            {
                // string arguments of functions $900-$909
                std::string str_val = args[i];
                if (str_val.size() >= 2 && str_val.front() == '"' && str_val.back() == '"')
                    str_val = str_val.substr(1, str_val.size() - 2);
                else if (!str_val.empty() && str_val[0] == '$')
                    str_val = m_str_vars[std::atoi(str_val.c_str() + 1)];
                else if (auto sait = m_str_aliases.find(str_val); sait != m_str_aliases.end())
                    str_val = sait->second;
                m_str_vars[900 + int(i)] = str_val;

                // numerical 
                int val = 0;
                const std::string &a_raw = args[i];
                if (!a_raw.empty() && a_raw[0] == '%')
                {
                    val = m_int_vars[std::atoi(a_raw.c_str() + 1)];
                }
                else if (auto ait = m_num_aliases.find(a_raw); ait != m_num_aliases.end())
                {
                    val = ait->second;
                }
                else if (a_raw.size() >= 4 && (a_raw[0] == 's' || a_raw[0] == 'S') &&
                         std::isdigit(static_cast<unsigned char>(a_raw[1])) && a_raw[2] == '_')
                {
                    const int set_idx = a_raw[1] - '0';
                    const int layer_idx = std::atoi(a_raw.c_str() + 3);
                    val = set_idx * 1000 + layer_idx;
                }
                else
                {
                    val = std::atoi(a_raw.c_str());
                }
                m_int_vars[900 + int(i)] = val;
            }

            m_call_stack.push_back(m_pc);
            m_pc = it->second;
            m_wait_state = vm_wait_state::running;
            return true;
        };

        // hot cycles and arithmetic commands for performance 
        if (const auto *c = std::get_if<parse_types::mov>(&cmd))
        {
            if (!c->is_str)
            {
                m_int_vars[size_t(c->var_index)] = eval(c->value);
                return;
            }
        }
        else if (const auto *c = std::get_if<parse_types::add>(&cmd))
        {
            if (!c->is_str)
            {
                m_int_vars[size_t(c->var_index)] += eval(c->value);
                return;
            }
        }
        else if (const auto *c = std::get_if<parse_types::sub>(&cmd))
        {
            m_int_vars[size_t(c->var_index)] -= eval(c->value);
            return;
        }
        else if (const auto *c = std::get_if<parse_types::mul>(&cmd))
        {
            m_int_vars[size_t(c->var_index)] *= eval(c->value);
            return;
        }
        else if (const auto *c = std::get_if<parse_types::div>(&cmd))
        {
            const int divisor = eval(c->value);
            if (divisor != 0)
                m_int_vars[size_t(c->var_index)] /= divisor;
            return;
        }
        else if (const auto *c = std::get_if<parse_types::mod_cmd>(&cmd))
        {
            const int d = eval(c->divisor);
            if (d != 0)
                m_int_vars[size_t(c->var_index)] %= d;
            return;
        }
        else if (const auto *c = std::get_if<parse_types::inc>(&cmd))
        {
            m_int_vars[size_t(c->var_index)] += 1;
            return;
        }
        else if (const auto *c = std::get_if<parse_types::dec>(&cmd))
        {
            m_int_vars[size_t(c->var_index)] -= 1;
            return;
        }
        else if (const auto *c = std::get_if<parse_types::for_loop>(&cmd))
        {
            if (m_int_vars[size_t(c->var_index)] > eval(c->limit_val) && c->end_pc > 0)
                m_pc = c->end_pc;
            return;
        }
        else if (const auto *c = std::get_if<parse_types::for_end>(&cmd))
        {
            m_int_vars[size_t(c->var_index)] += 1;
            m_pc = c->start_pc;
            return;
        }
        else if (const auto *c = std::get_if<parse_types::else_cmd>(&cmd))
        {
            if (c->skip_to_pc > 0)
                m_pc = c->skip_to_pc;
            return;
        }
        else if (std::holds_alternative<parse_types::if_end>(cmd))
        {
            return;
        }
        else if (const auto *c = std::get_if<parse_types::if_cmd>(&cmd))
        {
            auto eval_cond = [&](const parse_types::cond_expr &expr) -> bool
            {
                if (expr.is_str)
                {
                    const std::string &lhs = (expr.lhs_str_var >= 0) ? m_str_vars[size_t(expr.lhs_str_var)] : std::string{};
                    const std::string rhs = resolve_str(expr.rhs_str);
                    return (expr.op == parse_types::cmp_op::NEQ) ? (lhs != rhs) : (lhs == rhs);
                }

                const int lhs = eval(expr.lhs);
                const int rhs = eval(expr.rhs);
                switch (expr.op)
                {
                case parse_types::cmp_op::EQ:
                    return (lhs == rhs);
                case parse_types::cmp_op::NEQ:
                    return (lhs != rhs);
                case parse_types::cmp_op::LT:
                    return (lhs < rhs);
                case parse_types::cmp_op::GT:
                    return (lhs > rhs);
                case parse_types::cmp_op::LTE:
                    return (lhs <= rhs);
                case parse_types::cmp_op::GTE:
                    return (lhs >= rhs);
                }
                return false;
            };

            bool cond = eval_cond(c->first);
            if (c->join_op == parse_types::logic_op::AND)
                cond = cond && eval_cond(c->second);
            else if (c->join_op == parse_types::logic_op::OR)
                cond = cond || eval_cond(c->second);

            if (c->target_label == "__THEN__" || c->target_label == "__INLINE__")
            {
                if (!cond && c->skip_to_pc > 0)
                    m_pc = c->skip_to_pc;
            }
            else if (cond)
            {
                if (c->target_label == "__RETURN__")
                {
                    if (!m_call_stack.empty())
                    {
                        m_pc = m_call_stack.back();
                        m_call_stack.pop_back();
                    }
                }
                else
                {
                    if (c->is_gosub)
                        m_call_stack.push_back(m_pc);
                    jump_to_label(c->target_label);
                }
            }
            return;
        }

        std::visit([&](const auto &c)
                   {
                       using T = std::decay_t<decltype(c)>;

                       if constexpr (std::is_same_v<T, parse_types::bg>)
                       {
                           const std::string target = resolve_str(c.img_path);
                           if (!target.empty() && target[0] == '#')
                           {
                               uint32_t rgb = 0;
                               if (target.size() >= 7)
                                   rgb = uint32_t(std::strtoul(target.c_str() + 1, nullptr, 16));
                               const uint8_t r = uint8_t((rgb >> 16) & 0xFF);
                               const uint8_t g = uint8_t((rgb >> 8) & 0xFF);
                               const uint8_t b = uint8_t(rgb & 0xFF);

                               if (r == 0 && g == 0 && b == 0)
                               {
                                   m_bg.load_color("0", 0, 0, 0);
                               }
                           }
                           else if (target == "black")
                           {
                               m_bg.load_color("0", 0, 0, 0);
                           }
                           else
                           {
                               m_bg.clear_slot("0");
                               m_bg.load_bg("3", target);
                           }

                           const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                           const int eff = eval(c.effect_id);
                           m_bg.flush(eff, dur);
                           m_sprites.flush(dur, m_skip_mode);
                           if (!m_skip_mode && dur > 0 && (m_bg.is_transitioning() || m_sprites.is_animating()))
                               m_wait_state = vm_wait_state::wait_flush;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::csp>)
                       {
                           if (!c.slot_or_mask.empty())
                           {
                               m_bg.clear_mask_by_id(c.slot_or_mask);
                               m_bg.clear_slot(c.slot_or_mask);
                               m_sprites.clear_sprite(c.slot_or_mask);
                               return;
                           }

                           const int spr_id = eval(c.sprite_id);
                           if (spr_id == -1)
                           {
                               m_sprites.clear_all();
                               m_video.stop();
                               m_overlay.clear_all();
                               m_eq.clear_all_particles();
                           }
                           else if (spr_id >= 0)
                           {
                               m_overlay.clear_sprite(spr_id);
                           }
                           else if (spr_id <= -10 && spr_id >= -19)
                           {
                               const int set_idx = -spr_id - 10;
                               const std::string prefix = "s" + std::to_string(set_idx) + "_";
                               const int min_num = set_idx * 1000;
                               const int max_num = min_num + 999;

                               std::vector<std::string> to_clear;
                               for (const auto &spr : m_sprites.get_active_sprites())
                               {
                                   if (spr.slot.starts_with(prefix))
                                   {
                                       to_clear.push_back(spr.slot);
                                   }
                                   else if (!spr.slot.empty() && std::all_of(spr.slot.begin(), spr.slot.end(), [](unsigned char c)
                                                                             { return std::isdigit(c); }))
                                   {
                                       const int num_id = std::atoi(spr.slot.c_str());
                                       if (num_id >= min_num && num_id <= max_num)
                                           to_clear.push_back(spr.slot);
                                   }
                               }
                               for (const auto &slot_name : to_clear)
                                   m_sprites.clear_sprite(slot_name);

                               for (int layer = 0; layer <= 32; ++layer)
                               {
                                   m_bg.clear_slot(prefix + std::to_string(layer));
                                   m_bg.clear_slot(std::to_string(min_num + layer));
                               }
                               m_bg.clear_set_mask(set_idx);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::flush> || std::is_same_v<T, parse_types::flush2>)
                        {
                            const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                            const int eff = eval(c.effect_id);
                            m_bg.flush(eff, dur);
                            m_sprites.flush(dur, m_skip_mode);
                            if (!m_skip_mode && (m_bg.is_transitioning() || m_sprites.is_animating()))
                                m_wait_state = vm_wait_state::wait_flush;
                        }
                       else if constexpr (std::is_same_v<T, parse_types::print>)
                       {
                           const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                           const int eff = eval(c.effect_id);
                           m_bg.flush(eff, dur);
                           m_sprites.flush(dur, m_skip_mode);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::waits>)
                       {
                           const int dur = eval(c.duration_ms);
                           if (!m_skip_mode && dur > 0)
                           {
                               m_wait_skippable = true;
                               m_wait_until_ms = SDL_GetTicks64() + uint64_t(dur);
                               m_wait_state = vm_wait_state::wait_timer;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::wait2>)
                       {
                           const int dur = eval(c.duration_ms);
                           if (!m_skip_mode && dur > 0)
                           {
                               m_wait_skippable = false;
                               m_wait_until_ms = SDL_GetTicks64() + uint64_t(dur);
                               m_wait_state = vm_wait_state::wait_timer;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::monocro>)
                       {
                           m_eq.set_monochrome(c.enabled, c.r, c.g, c.b);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::bgm>)
                       {
                           std::string fname = c.file_path;
                           if (auto it = m_str_aliases.find(fname); it != m_str_aliases.end())
                               fname = it->second;
                           std::filesystem::path p = std::filesystem::path(m_cfg.path_to_bgm) /
                                                     std::filesystem::path(fname).filename();
                           m_audio.play_bgm_file(0, p.string(), 100, 1);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::wave> || std::is_same_v<T, parse_types::waveloop>)
                       {
                           constexpr bool is_loop = std::is_same_v<T, parse_types::waveloop>;
                           std::string fname = c.file_path;
                           if (auto it = m_str_aliases.find(fname); it != m_str_aliases.end())
                               fname = it->second;
                           const std::filesystem::path p = std::filesystem::path(m_cfg.path_to_se) /
                                                           std::filesystem::path(fname).filename();
                           m_audio.play_se_file(0, p.string(), 100, is_loop);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::mpegplay>)
                       {
                           std::string vid_path = c.file_path;
                           if (!vid_path.empty() && vid_path[0] == '$')
                           {
                               vid_path = m_str_vars[std::atoi(vid_path.c_str() + 1)];
                           }
                           else if (auto it = m_str_aliases.find(vid_path); it != m_str_aliases.end())
                           {
                               vid_path = it->second;
                           }

                           m_dialogue_box.hide_now();
                           m_name_box.hide_now();
                           const auto mode = c.click_to_skip
                                                 ? umi::skip_mode::enter_or_mouse
                                                 : umi::skip_mode::none;
                           if (m_video.play(vid_path, mode))
                               m_wait_state = vm_wait_state::wait_video;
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
                       else if constexpr (std::is_same_v<T, parse_types::goto_cmd>)
                       {
                           jump_to_label(c.target_label);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::gosub>)
                       {
                           m_call_stack.push_back(m_pc);
                           jump_to_label(c.target_label);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::return_cmd>)
                       {
                           if (!m_call_stack.empty())
                           {
                               m_pc = m_call_stack.back();
                               m_call_stack.pop_back();
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::mov>)
                       {
                           if (c.is_str)
                           {
                               std::string val = c.str_value;
                               if (!val.empty() && val[0] == '$')
                               {
                                   const int src_idx = std::atoi(val.c_str() + 1);
                                   val = m_str_vars[src_idx];
                               }
                               else if (auto ait = m_str_aliases.find(val); ait != m_str_aliases.end())
                               {
                                   val = ait->second;
                               }
                               m_str_vars[c.var_index] = std::move(val);
                           }
                           else
                           {
                               m_int_vars[c.var_index] = eval(c.value);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::add>)
                       {
                           if (c.is_str)
                           {
                               std::string suffix = c.str_value;
                               if (!suffix.empty() && suffix[0] == '$')
                               {
                                   const int src_idx = std::atoi(suffix.c_str() + 1);
                                   suffix = m_str_vars[src_idx];
                               }
                               else if (auto ait = m_str_aliases.find(suffix); ait != m_str_aliases.end())
                               {
                                   suffix = ait->second;
                               }
                               m_str_vars[c.var_index] += suffix;
                           }
                           else
                           {
                               m_int_vars[c.var_index] += eval(c.value);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::if_cmd>)
                       {
                           auto eval_cond = [&](const parse_types::cond_expr &expr) -> bool
                           {
                               const int lhs = eval(expr.lhs);
                               const int rhs = eval(expr.rhs);
                               switch (expr.op)
                               {
                               case parse_types::cmp_op::EQ:
                                   return (lhs == rhs);
                               case parse_types::cmp_op::NEQ:
                                   return (lhs != rhs);
                               case parse_types::cmp_op::LT:
                                   return (lhs < rhs);
                               case parse_types::cmp_op::GT:
                                   return (lhs > rhs);
                               case parse_types::cmp_op::LTE:
                                   return (lhs <= rhs);
                               case parse_types::cmp_op::GTE:
                                   return (lhs >= rhs);
                               }
                               return false;
                           };

                           bool cond = eval_cond(c.first);
                           if (c.join_op == parse_types::logic_op::AND)
                               cond = cond && eval_cond(c.second);
                           else if (c.join_op == parse_types::logic_op::OR)
                               cond = cond || eval_cond(c.second);

                           if (c.target_label == "__THEN__" || c.target_label == "__INLINE__")
                           {
                               if (!cond && c.skip_to_pc > 0)
                                   m_pc = c.skip_to_pc;
                           }
                           else if (cond)
                           {
                               if (c.target_label == "__RETURN__")
                               {
                                   if (!m_call_stack.empty())
                                   {
                                       m_pc = m_call_stack.back();
                                       m_call_stack.pop_back();
                                   }
                               }
                               else
                               {
                                   if (c.is_gosub)
                                       m_call_stack.push_back(m_pc);
                                   jump_to_label(c.target_label);
                               }
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::if_end>)
                       {
                       }
                       else if constexpr (std::is_same_v<T, parse_types::else_cmd>)
                       {
                           if (c.skip_to_pc > 0)
                               m_pc = c.skip_to_pc;
                       }

                       // --- Custom Functions (&func via call func or func) ---
                        else if constexpr (std::is_same_v<T, parse_types::call>)
                       {
                           if (!invoke_script_func(c.func_name, c.args))
                               std::cerr << "[VM WARN] Function not found: &" << c.func_name << "\n";
                       }
                        else if constexpr (std::is_same_v<T, parse_types::custom_call>)
                       {
                           if (!invoke_script_func(c.name, c.args))
                               std::cerr << "[VM WARN] Unhandled command: " << c.name << "\n";
                       }
                        else if constexpr (std::is_same_v<T, parse_types::inc>)
                       {
                           m_int_vars[c.var_index] += 1;
                       }
                        else if constexpr (std::is_same_v<T, parse_types::dec>)
                       {
                           m_int_vars[c.var_index] -= 1;
                       }

                       // --- Sprite Sets & Misc ---

                        else if constexpr (std::is_same_v<T, parse_types::end>)
                       {
                           m_wait_state = vm_wait_state::finished;
                       }
                        else if constexpr (std::is_same_v<T, parse_types::rotate>)
                        {
                           const std::string slot = resolve_slot(c.slot);
                           const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                           m_bg.set_slot_rot(slot, double(eval(c.angle_deg)), dur);
                        }

                        // --- Numbered Sprites (overlay_engine) ---
                        else if constexpr (std::is_same_v<T, parse_types::lsp>)
                        {
                           const std::string path = resolve_str(c.img_path);
                           m_overlay.load_sprite(eval(c.sprite_id), path, eval(c.x), eval(c.y), c.visible);
                        }
                        else if constexpr (std::is_same_v<T, parse_types::vsp>)
                       {
                           m_overlay.set_visible(eval(c.sprite_id), c.visible);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::msp>)
                       {
                           m_overlay.move_sprite(eval(c.sprite_id), eval(c.dx), eval(c.dy), 0, true);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::amsp>)
                       {
                           const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                           m_overlay.move_sprite(eval(c.sprite_id), eval(c.dx), eval(c.dy), dur, true);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::btndef>)
                       {
                           m_buttons.reset();
                       }
                        else if constexpr (std::is_same_v<T, parse_types::transbtn>)
                       {
                           m_buttons.set_pixel_accurate(true);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::spbtn>)
                       {
                           m_buttons.add_sprite_button(eval(c.sprite_id), eval(c.btn_id));
                       }
                        else if constexpr (std::is_same_v<T, parse_types::btn>)
                       {
                           m_buttons.add_rect_button(eval(c.btn_id), eval(c.x), eval(c.y), eval(c.w), eval(c.h));
                       }
                        else if constexpr (std::is_same_v<T, parse_types::exbtn>)
                       {
                           m_buttons.add_sprite_button(eval(c.sprite_id), eval(c.btn_id), c.hover_action);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::exbtn_d>)
                       {
                           m_buttons.set_default_action(c.default_action);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::btnwait>)
                        {
                           if (m_skip_mode)
                           {
                               m_int_vars[c.target_var] = 1;
                           }
                           else
                           {
                               m_buttons.begin_wait(c.target_var, m_overlay);
                               m_wait_state = vm_wait_state::wait_btn;
                           }
                        }
                        else if constexpr (std::is_same_v<T, parse_types::sub>)
                       {
                           m_int_vars[c.var_index] -= eval(c.value);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::mul>)
                       {
                           m_int_vars[c.var_index] *= eval(c.value);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::div>)
                        {
                           const int divisor = eval(c.value);
                           if (divisor != 0)
                               m_int_vars[c.var_index] /= divisor;
                           else
                               std::cerr << "[VM WARN] Division by zero in div %" << c.var_index << "\n";
                        }
                        else if constexpr (std::is_same_v<T, parse_types::cprint>)
                        {
                            for (size_t i = 0; i < c.parts.size(); ++i)
                            {
                                std::cout << resolve_str(c.parts[i]);
                            }
                            std::cout << "\n";
                        }
                       else if constexpr (std::is_same_v<T, parse_types::for_loop>)
                       {
                           const int cur = m_int_vars[c.var_index];
                           const int limit = eval(c.limit_val);
                           if (cur > limit && c.end_pc > 0)
                           {
                               m_pc = c.end_pc;
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::for_end>)
                       {
                           m_int_vars[c.var_index] += 1;
                           m_pc = c.start_pc;
                       }
                       // --- System, String & Math Helpers ---
                       else if constexpr (std::is_same_v<T, parse_types::rnd_cmd>)
                       {
                           const int upper = eval(c.max_val);
                           if (upper <= 0)
                           {
                               m_int_vars[c.var_index] = 0;
                           }
                           else
                           {
                               static std::mt19937 rng{std::random_device{}()};
                               std::uniform_int_distribution<int> dist(0, upper - 1);
                               m_int_vars[c.var_index] = dist(rng);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::rnd2_cmd>)
                       {
                           int lo = eval(c.min_val);
                           int hi = eval(c.max_val);
                           if (lo > hi)
                               std::swap(lo, hi);
                           static std::mt19937 rng{std::random_device{}()};
                           std::uniform_int_distribution<int> dist(lo, hi);
                           m_int_vars[c.var_index] = dist(rng);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::mod_cmd>)
                       {
                           const int d = eval(c.divisor);
                           if (d != 0)
                               m_int_vars[c.var_index] %= d;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::abs_cmd>)
                       {
                           m_int_vars[c.var_index] = std::abs(m_int_vars[c.var_index]);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::len_cmd>)
                       {
                           std::string s = c.src_str;
                           if (!s.empty() && s[0] == '$')
                               s = m_str_vars[std::atoi(s.c_str() + 1)];
                           m_int_vars[c.dst_var] = int(s.size());
                       }
                       else if constexpr (std::is_same_v<T, parse_types::mid_cmd>)
                       {
                           std::string s = c.src_str;
                           if (!s.empty() && s[0] == '$')
                               s = m_str_vars[std::atoi(s.c_str() + 1)];
                           const int start = std::max(0, eval(c.start));
                           const int count = std::max(0, eval(c.count));
                           if (size_t(start) >= s.size())
                               m_str_vars[c.dst_var].clear();
                           else
                               m_str_vars[c.dst_var] = s.substr(size_t(start), size_t(count));
                       }
                       else if constexpr (std::is_same_v<T, parse_types::split_cmd>)
                       {
                           std::string s = c.src_str;
                           if (!s.empty() && s[0] == '$')
                               s = m_str_vars[std::atoi(s.c_str() + 1)];
                           const int target_idx = eval(c.index);

                           std::string out;
                           if (!c.delim.empty() && target_idx >= 0)
                           {
                               size_t start = 0;
                               int cur = 0;
                               while (start <= s.size())
                               {
                                   const size_t found = s.find(c.delim, start);
                                   const size_t end = (found == std::string::npos) ? s.size() : found;
                                   if (cur == target_idx)
                                   {
                                       out = s.substr(start, end - start);
                                       break;
                                   }
                                   if (found == std::string::npos)
                                       break;
                                   start = found + c.delim.size();
                                   ++cur;
                               }
                           }
                           m_str_vars[c.dst_var] = std::move(out);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::atoi_cmd>)
                       {
                           std::string s = c.src_str;
                           if (!s.empty() && s[0] == '$')
                               s = m_str_vars[std::atoi(s.c_str() + 1)];
                           m_int_vars[c.dst_var] = std::atoi(s.c_str());
                       }
                       else if constexpr (std::is_same_v<T, parse_types::itoa_cmd>)
                       {
                           m_str_vars[c.dst_var] = std::to_string(eval(c.src_val));
                       }
                       else if constexpr (std::is_same_v<T, parse_types::gettimer_cmd>)
                       {
                           m_int_vars[c.dst_var] = int(SDL_GetTicks());
                       }
                       else if constexpr (std::is_same_v<T, parse_types::get_screen_size_cmd>)
                       {
                           m_int_vars[c.w_var] = m_win_w;
                           m_int_vars[c.h_var] = m_win_h;
                       }
                       else if constexpr (std::is_same_v<T, parse_types::get_cmd>)
                       {
                           for (size_t i = 0; i < c.targets.size() && i < 10; ++i)
                           {
                               const auto &t = c.targets[i];
                               if (t.is_str)
                                   m_str_vars[t.var_index] = m_str_vars[900 + int(i)];
                               else
                                   m_int_vars[t.var_index] = m_int_vars[900 + int(i)];
                           }
                       }
                        else if constexpr (std::is_same_v<T, parse_types::play_bgm_file_cmd>)
                        {
                            std::string path = resolve_str(c.file_path);
                            if (!path.empty() && path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
                                path = (std::filesystem::path(m_cfg.path_to_bgm) / path).string();
                            m_audio.play_bgm_file(0, path, eval(c.volume), eval(c.loop));
                        }
                        else if constexpr (std::is_same_v<T, parse_types::play_se_file_cmd>)
                        {
                            std::string path = resolve_str(c.file_path);
                            if (!path.empty() && path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
                                path = (std::filesystem::path(m_cfg.path_to_se) / path).string();
                            m_audio.play_se_file(eval(c.channel), path, eval(c.volume), false);
                        }
                        else if constexpr (std::is_same_v<T, parse_types::play_me_file_cmd>)
                        {
                            std::string path = resolve_str(c.file_path);
                            if (!path.empty() && path.find('/') == std::string::npos && path.find('\\') == std::string::npos)
                                path = (std::filesystem::path(m_cfg.path_to_se) / path).string();
                            m_audio.play_se_file(eval(c.channel) + 16, path, eval(c.volume), true);
                        }

                       else if constexpr (std::is_same_v<T, parse_types::select>)
                       {
                           begin_select(c);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::evict_res_cmd>)
                       {
                           const std::string target = resolve_str(c.asset_id);
                           if (target.empty() || target == "all")
                           {
                               m_bg.clear_cache();
                               m_mouths.clear_cache();
                           }
                           else
                           {
                               m_bg.evict_bg(target);
                           }
                       }
                        else if constexpr (std::is_same_v<T, parse_types::load_tex_cmd>)
                        {
                            const std::string slot = resolve_slot(c.slot);
                            const std::string path = resolve_str(c.file_path);
                            if (slot.empty() || path.empty())
                                return;

                            if (m_bg.load_bg(slot, path))
                                return;
                            if (m_sprites.load_sprite_file(slot, path))
                                return;

                            std::cerr << "[VM WARN] load_tex failed to load bg/sprite: " << path << "\n";
                        }

                       else if constexpr (std::is_same_v<T, parse_types::free_slot_cmd>)
                       {
                           const std::string slot = resolve_slot(c.slot);
                           if (!slot.empty())
                           {
                               m_sprites.clear_sprite(slot);
                               m_bg.clear_slot(slot);
                               m_video.stop_slot(slot);
                               m_eq.clear_particles(slot);
                           }
                       }
                       else if constexpr (std::is_same_v<T, parse_types::set_slot_cmd>)
                       {
                           const std::string slot = resolve_slot(c.slot);
                           const std::string prop = resolve_str(c.prop);
                           const int val = eval(c.target_val);
                           const int dur = m_skip_mode ? 0 : eval(c.duration_ms);

                           if (prop == "xpos")
                           {
                               m_sprites.set_sprite_x(slot, val, dur);
                               m_bg.set_slot_x(slot, float(val), dur);
                           }
                           else if (prop == "ypos")
                           {
                               m_sprites.set_sprite_y(slot, val, dur);
                               m_bg.set_slot_y(slot, float(val), dur);
                           }
                           else if (prop == "scalex")
                           {
                               m_sprites.set_sprite_scale_x(slot, val, dur);
                               m_bg.set_slot_scale_x(slot, float(val));
                           }
                           else if (prop == "scaley")
                           {
                               m_sprites.set_sprite_scale_y(slot, val, dur);
                               m_bg.set_slot_scale_y(slot, float(val));
                           }
                           else if (prop == "alpha")
                           {
                               const int clamped = std::clamp(val, 0, 255);
                               m_sprites.set_sprite_alpha(slot, clamped, dur);
                               m_bg.set_slot_alpha(slot, uint8_t(clamped));
                           }
                           else if (prop == "rot")
                           {
                               m_bg.set_slot_rot(slot, double(val), dur);
                           }
                           else if (prop == "visible")
                           {
                               const bool vis = (val != 0);
                               m_sprites.set_sprite_visible(slot, vis);
                               m_bg.set_slot_visible(slot, vis);
                           }
                           else if (prop == "breakup")
                           {
                               m_sprites.set_sprite_breakup(slot, val, dur);
                           }
                           else if (prop == "darken")
                           {
                               const uint8_t v = uint8_t(std::clamp(val, 0, 255));
                               m_sprites.set_sprite_darken(slot, v, v, v);
                               m_bg.set_slot_color_mod(slot, v, v, v);
                           }
                            else if (prop == "z_order")
                            {
                                const std::string ref_slot = (val >= 0) ? std::to_string(val) : "";
                                m_sprites.set_z_order_override(slot, ref_slot);
                                m_bg.set_z_order_override(slot, ref_slot);
                                m_eq.set_particle_z_order(slot, ref_slot);
                            }

                            else if (prop == "color")
                            {
                                std::string val_str = resolve_str(c.str_val);
                                val_str.erase(std::remove_if(val_str.begin(), val_str.end(), [](unsigned char ch) {
                                    return ch == '"' || std::isspace(ch);
                                }), val_str.end());

                                uint32_t rgb = 0xFFFFFFu;

                                if (!val_str.empty())
                                {
                                    if (val_str[0] == '#')
                                        rgb = uint32_t(std::strtoul(val_str.c_str() + 1, nullptr, 16));
                                    else
                                        rgb = uint32_t(std::strtoul(val_str.c_str(), nullptr, 10));
                                }

                                const uint8_t r = uint8_t((rgb >> 16) & 0xFF);
                                const uint8_t g = uint8_t((rgb >> 8) & 0xFF);
                                const uint8_t b = uint8_t(rgb & 0xFF);

                                m_sprites.set_sprite_darken(slot, r, g, b);
                                m_bg.set_slot_color_mod(slot, r, g, b);
                            }

                            else if (prop == "rgb_tint")
                            {
                                const uint8_t r = uint8_t((val >> 16) & 0xFF);
                                const uint8_t g = uint8_t((val >> 8) & 0xFF);
                                const uint8_t b = uint8_t(val & 0xFF);
                                m_sprites.set_sprite_darken(slot, r, g, b);
                                m_bg.set_slot_color_mod(slot, r, g, b);
                                m_stage_cache_valid = false;
                            }
                            else if (prop == "particle_base")
                            {
                                const std::string tex_path = resolve_str(c.str_val);
                                m_eq.set_particle_base(slot, tex_path);
                            }
                            else if (prop == "particle_amount")
                            {
                                m_eq.set_particle_amount(slot, val);
                            }
                            else if (prop == "particle_speed")
                            {
                                m_eq.set_particle_speed(slot, val);
                            }
                            else if (prop == "particle_wind")
                            {
                                m_eq.set_particle_wind(slot, val);
                            }
                            else if (prop == "particle_style")
                            {
                                m_eq.set_particle_style(slot, val);
                            }
                            else if (prop == "particle_pause")
                            {
                                m_eq.set_particle_pause(slot, val != 0);
                            }
                            else if (prop == "particle_cover")
                            {
                                m_eq.cover_particles(slot);
                            }
                            else if (prop == "blend")
                            {
                                const std::string mode = (val == 1 || resolve_str(c.str_val).find("add") != std::string::npos) ? "add" : "alpha";
                                m_sprites.set_sprite_blend_mode(slot, mode);
                                m_bg.set_slot_blend_mode(slot, mode);
                                m_eq.set_particle_blend(slot, mode);
                            }
                       }

                       else if constexpr (std::is_same_v<T, parse_types::stop_cmd>)
                       {
                           m_audio.stop_bgm();
                       }
                        else if constexpr (std::is_same_v<T, parse_types::bgmvol_cmd>)
                        {
                            const int vol = eval(c.volume);
                            const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                            if (vol < 0)
                            {
                                if (dur > 0)
                                    m_audio.fade_bgm(0, dur);
                                else
                                    m_audio.stop_bgm();
                            }
                            else
                            {
                                m_audio.fade_bgm(vol, dur);
                            }
                        }
                       else if constexpr (std::is_same_v<T, parse_types::dwavestop_cmd>)
                       {
                           const int ch = eval(c.channel);
                           if (ch < 0)
                               m_audio.stop_all_se();
                           else
                               m_audio.stop_se(ch);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::chvol_cmd>)
                        {
                            const int ch = eval(c.channel);
                            const int vol = eval(c.volume);
                            const int dur = m_skip_mode ? 0 : eval(c.duration_ms);
                            if (ch >= 16)
                            {
                                if (vol < 0)
                                {
                                    if (dur > 0)
                                        m_audio.fade_me(ch - 16, 0, dur);
                                    else
                                        m_audio.stop_se(ch);
                                }
                                else
                                {
                                    m_audio.fade_me(ch - 16, vol, dur);
                                }
                            }
                            else
                            {
                                if (vol < 0)
                                {
                                    if (dur > 0)
                                        m_audio.fade_me(ch, 0, dur);
                                    else
                                        m_audio.stop_se(ch);
                                }
                                else
                                {
                                    m_audio.fade_me(ch, vol, dur);
                                }
                            }
                        }

                       else if constexpr (std::is_same_v<T, parse_types::quakex_cmd>)
                       {
                           const int dur = eval(c.duration_ms);
                           if (!m_skip_mode && dur > 0)
                               m_eq.trigger_shake(eval(c.amp), 0, dur, m_quake_cycle_ms, true);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::quakey_cmd>)
                       {
                           const int dur = eval(c.duration_ms);
                           if (!m_skip_mode && dur > 0)
                               m_eq.trigger_shake(0, eval(c.amp), dur, m_quake_cycle_ms, true);
                       }
                       else if constexpr (std::is_same_v<T, parse_types::d_name_cmd>)
                       {
                           m_current_speaker = resolve_str(c.char_id);
                       }
                        else if constexpr (std::is_same_v<T, parse_types::setwindow4_cmd>)
                        {
                            const int mode = eval(c.mode);
                            if (mode == 1)
                            {
                                switch_to_nvl_mode(true);
                            }
                            else if (mode == 2)
                            {
                                m_current_speaker.clear();
                                m_name_box.hide();
                            }
                            else
                            {
                                switch_to_nvl_mode(false);
                            }
                        }

                       else if constexpr (std::is_same_v<T, parse_types::vcutplay>)
                        {
                            std::string vid_path = resolve_str(c.file_path);
                            m_dialogue_box.hide_now();
                            m_name_box.hide_now();
                            const auto mode = c.click_to_skip
                                                ? umi::skip_mode::enter_or_mouse
                                                : umi::skip_mode::none;
                            if (m_video.play(vid_path, mode, eval(c.crop_w), eval(c.crop_h)))
                                m_wait_state = vm_wait_state::wait_video;
                        }
                        else if constexpr (std::is_same_v<T, parse_types::animationplay>)
                        {
                            const std::string slot_name = resolve_slot(c.slot);
                            const std::string vid_path = resolve_str(c.file_path);
                            const bool loop = (eval(c.mode) == 0);
                            m_video.play_animation(slot_name, vid_path, loop, true);
                        }
                       else if constexpr (std::is_same_v<T, parse_types::stopvideo_cmd>)
                       {
                           m_video.stop();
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
                        else if constexpr (std::is_same_v<T, parse_types::waitvideo>)
                        {
                            if (!m_skip_mode && m_video.is_playing())
                                m_wait_state = vm_wait_state::wait_video;
                        }
                        else if constexpr (std::is_same_v<T, parse_types::waitvoice>)
                        {
                            if (!m_skip_mode && m_audio.is_voice_playing())
                                m_wait_state = vm_wait_state::wait_voice;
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
                                m_wait_state = vm_wait_state::wait_dialogue;
                        }
                        else if constexpr (std::is_same_v<T, parse_types::shsm_cmd>)
                        {
                            clear_shsm();
                            const int dur = eval(c.duration_ms);
                            if (m_skip_mode || dur <= 0)
                                return;

                            std::string raw = resolve_str(c.file_path);
                            if (raw.empty())
                                return;

                            std::filesystem::path p(raw);
                            if (!std::filesystem::exists(p))
                            {
                                const std::filesystem::path bg_dir(m_cfg.path_to_bg);
                                for (const auto &cand : {
                                        bg_dir / raw,
                                        bg_dir / (raw + ".png"),
                                        bg_dir / (raw + ".jpg")})
                                {
                                    if (std::filesystem::exists(cand))
                                    {
                                        p = cand;
                                        break;
                                    }
                                }
                            }

                            int w = 0, h = 0, comp = 0;
                            unsigned char *pixels = stbi_load(p.string().c_str(), &w, &h, &comp, 4);
                            if (!pixels || w <= 0 || h <= 0)
                            {
                                if (pixels)
                                    stbi_image_free(pixels);
                                std::cerr << "[SHSM WARN] Failed to load image: " << p << "\n";
                                return;
                            }

                            SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
                            if (tex)
                            {
                                m_shsm.start_ms = SDL_GetTicks64();
                                SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
                                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                                SDL_SetTextureScaleMode(tex, SDL_ScaleModeLinear);

                                m_shsm.tex = tex;
                                m_shsm.tex_w = w;
                                m_shsm.tex_h = h;
                                m_shsm.start_ms = SDL_GetTicks64();
                                m_shsm.dur_ms = uint32_t(dur);
                                m_shsm.active = true;
                                m_wait_state = vm_wait_state::wait_shsm;
                                m_stage_cache_valid = false;
                            }
                            stbi_image_free(pixels);
                        }
                        else if constexpr (std::is_same_v<T, parse_types::arr_decl>)
                        {
                            const int sz = std::max(0, eval(c.size));
                            if (c.is_str)
                            {
                                m_int_arrays.erase(c.name);
                                m_str_arrays[c.name] = std::vector<std::string>(size_t(sz), "");
                            }
                            else
                            {
                                m_str_arrays.erase(c.name);
                                m_int_arrays[c.name] = std::vector<int>(size_t(sz), 0);
                            }
                        }
                        else if constexpr (std::is_same_v<T, parse_types::arr_set>)
                        {
                            const int idx = eval(c.index);
                            if (idx < 0)
                                return;

                            if (auto sit = m_str_arrays.find(c.name); sit != m_str_arrays.end())
                            {
                                if (size_t(idx) < sit->second.size())
                                    sit->second[size_t(idx)] = resolve_str(c.str_val);
                            }
                            else if (auto iit = m_int_arrays.find(c.name); iit != m_int_arrays.end())
                            {
                                if (size_t(idx) < iit->second.size())
                                    iit->second[size_t(idx)] = eval(c.int_val);
                            }
                        } },
                   cmd);

        if (!std::holds_alternative<parse_types::dialogue>(cmd) &&
            !std::holds_alternative<parse_types::waits>(cmd) &&
            !std::holds_alternative<parse_types::wait2>(cmd) &&
            !std::holds_alternative<parse_types::play_bgm_file_cmd>(cmd) &&
            !std::holds_alternative<parse_types::play_se_file_cmd>(cmd) &&
            !std::holds_alternative<parse_types::play_me_file_cmd>(cmd))
        {
            m_stage_cache_valid = false;
        }
    }

    // -----------------------------------------------------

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
            m_video.set_screen_size(m_win_w, m_win_h);
            m_overlay.set_screen_size(m_win_w, m_win_h);
            update_ui_layout();
            if (m_wait_state == vm_wait_state::wait_select)
                update_select_layout();

            m_stage_cache_valid = false;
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
        if (m_wait_state == vm_wait_state::wait_btn)
        {
            const int chosen = m_buttons.handle_event(e, m_overlay, m_win_w, m_win_h);
            if (chosen > 0)
            {
                m_int_vars[m_buttons.target_var()] = chosen;
                m_wait_state = vm_wait_state::running;
            }
            return;
        }
        if (m_wait_state == vm_wait_state::wait_select)
        {
            const int count = int(m_select_items.size());
            if (count <= 0)
            {
                m_wait_state = vm_wait_state::running;
                return;
            }

            auto confirm_choice = [&](int idx)
            {
                if (idx < 0 || idx >= count)
                    return;
                const std::string target = m_select_items[size_t(idx)]->target_label;
                clear_select();
                m_frame_dirty = true;
                jump_to_label(target);
            };

            if (e.type == SDL_MOUSEMOTION)
            {
                const SDL_Point pt{e.motion.x, e.motion.y};
                for (int i = 0; i < count; ++i)
                {
                    if (SDL_PointInRect(&pt, &m_select_items[size_t(i)]->rect) && m_select_cursor != i)
                    {
                        m_select_cursor = i;
                        update_select_layout();
                        m_frame_dirty = true;
                        break;
                    }
                }
            }
            else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT)
            {
                const SDL_Point pt{e.button.x, e.button.y};
                for (int i = 0; i < count; ++i)
                {
                    if (SDL_PointInRect(&pt, &m_select_items[size_t(i)]->rect))
                    {
                        confirm_choice(i);
                        return;
                    }
                }
            }
            else if (e.type == SDL_KEYDOWN)
            {
                const SDL_Keycode key = e.key.keysym.sym;
                if (key == SDLK_UP)
                {
                    m_select_cursor = (m_select_cursor + count - 1) % count;
                    update_select_layout();
                    m_frame_dirty = true;
                }
                else if (key == SDLK_DOWN)
                {
                    m_select_cursor = (m_select_cursor + 1) % count;
                    update_select_layout();
                    m_frame_dirty = true;
                }
                else if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE)
                {
                    confirm_choice(m_select_cursor);
                }
            }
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
            (e.type == SDL_KEYDOWN && e.key.repeat == 0 &&
             (e.key.keysym.sym == SDLK_SPACE ||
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
        else if (m_wait_state == vm_wait_state::wait_flush)
        {
            if ((!m_bg.is_transitioning() && !m_sprites.is_animating() && !m_eq.is_shaking() && !m_overlay.is_animating()) || m_skip_mode)
                m_wait_state = vm_wait_state::running;
        }
        else if (m_wait_state == vm_wait_state::wait_dialogue)
        {
            if (m_skip_mode)
            {
                m_text.skip();
                if (now >= m_skip_next_ms)
                {
                    m_skip_next_ms = now + 95; // one cue per frame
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
        else if (m_wait_state == vm_wait_state::wait_shsm)
        {
            const uint64_t elapsed = (now >= m_shsm.start_ms) ? (now - m_shsm.start_ms) : 0;
            if (!m_shsm.active || elapsed >= m_shsm.dur_ms || m_skip_mode)
            {
                clear_shsm();
                m_stage_cache_valid = false;
                m_wait_state = vm_wait_state::running;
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
        m_video.update();
        m_overlay.update();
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

        for (auto &item : m_select_items)
        {
            item->box.update();
            item->label.update();
        }
    }

    void script_vm::render()
    {
        if (!m_ren)
            return;

        SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 255);
        SDL_RenderClear(m_ren);

        // mpegplay
        if (m_wait_state == vm_wait_state::wait_video && m_video.is_playing() && !m_video.is_overlay_mode())
        {
            m_stage_cache_valid = false;
            m_video.render();
            SDL_RenderPresent(m_ren);
            return;
        }

        // for smooth scrolling of long pictures
        if (m_wait_state == vm_wait_state::wait_shsm && m_shsm.active && m_shsm.tex)
        {
            const uint64_t now = SDL_GetTicks64();
            const uint64_t elapsed = (now >= m_shsm.start_ms) ? (now - m_shsm.start_ms) : 0;
            const float t = (m_shsm.dur_ms > 0)
                                ? std::clamp(float(elapsed) / float(m_shsm.dur_ms), 0.0f, 1.0f)
                                : 1.0f;

            const float img_aspect = float(m_shsm.tex_w) / float(std::max(1, m_shsm.tex_h));
            const float win_aspect = float(m_win_w) / float(std::max(1, m_win_h));

            SDL_Rect src{0, 0, m_shsm.tex_w, m_shsm.tex_h};
            if (img_aspect < win_aspect)
            {
                const int visible_h = std::min(m_shsm.tex_h, int(std::lround(float(m_shsm.tex_w) / win_aspect)));
                const int max_y = std::max(0, m_shsm.tex_h - visible_h);
                src.y = int(std::lround(float(max_y) * t));
                src.h = visible_h;
            }
            else
            {
                const int visible_w = std::min(m_shsm.tex_w, int(std::lround(float(m_shsm.tex_h) * win_aspect)));
                const int max_x = std::max(0, m_shsm.tex_w - visible_w);
                src.x = int(std::lround(float(max_x) * t));
                src.w = visible_w;
            }

            SDL_SetTextureAlphaMod(m_shsm.tex, 255);
            SDL_RenderCopy(m_ren, m_shsm.tex, &src, nullptr);
            SDL_RenderPresent(m_ren);
            return;
        }

        // check whether the scene is static
        const bool is_stage_static =
            !m_skip_mode &&
            !m_bg.is_transitioning() &&
            !m_sprites.is_animating() &&
            !m_eq.is_shaking() &&
            !m_overlay.is_animating() &&
            !m_video.is_playing() &&
            !m_bg.is_rotating() &&
            !m_eq.has_active_particles();

        // recreate the cache texture at the first frame or when the window is resized
        if (is_stage_static && (!m_stage_cache_tex || m_stage_cache_w != m_win_w || m_stage_cache_h != m_win_h))
        {
            if (m_stage_cache_tex)
                SDL_DestroyTexture(m_stage_cache_tex);
            const Uint32 win_fmt = SDL_GetWindowPixelFormat(m_window);
            m_stage_cache_tex = SDL_CreateTexture(
                m_ren,
                win_fmt != SDL_PIXELFORMAT_UNKNOWN ? win_fmt : Uint32(SDL_PIXELFORMAT_ARGB8888),
                SDL_TEXTUREACCESS_TARGET,
                m_win_w,
                m_win_h);
            m_stage_cache_w = m_win_w;
            m_stage_cache_h = m_win_h;
            m_stage_cache_valid = false;
        }

        const SDL_Point cam = m_eq.get_camera_offset();
        const SDL_Rect stage_vp{cam.x, cam.y, m_win_w, m_win_h};

        if (is_stage_static && m_stage_cache_tex)
        {
            if (!m_stage_cache_valid)
            {
                SDL_SetRenderTarget(m_ren, m_stage_cache_tex);
                SDL_SetRenderDrawColor(m_ren, 0, 0, 0, 255);
                SDL_RenderClear(m_ren);

                m_bg.render();
                m_eq.render_particles_at(1);
                m_eq.render_particles_at(2);
                m_sprites.render();
                m_overlay.render();

                SDL_SetRenderTarget(m_ren, nullptr);
                m_stage_cache_valid = true;
            }

            SDL_RenderSetViewport(m_ren, &stage_vp);
            SDL_RenderCopy(m_ren, m_stage_cache_tex, nullptr, nullptr);
        }
        else
        {
            m_stage_cache_valid = false;
            SDL_RenderSetViewport(m_ren, &stage_vp);
            m_bg.render();
            m_sprites.render();
            m_overlay.render();

            if (m_video.is_playing() && m_video.is_overlay_mode())
                m_video.render();
        }

        m_mouths.render(m_sprites.get_active_sprites());
        SDL_RenderSetViewport(m_ren, nullptr);
        m_eq.render_front_fx();

        // execution scenarios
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

        if (m_wait_state == vm_wait_state::wait_select)
        {
            for (auto &item : m_select_items)
            {
                item->box.render(m_ren);
                item->label.set_opacity(item->box.alpha());
                item->label.render();
            }
        }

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
        constexpr uint32_t k_active_frame_ms = 16; // 60 fps during active
        constexpr uint32_t k_skip_render_ms = 100; // 10 fps during skip-mode
        constexpr uint32_t k_idle_poll_ms = 250;

        uint64_t last_skip_present_ms = 0;

        while (is_running())
        {
            const uint64_t frame_start = SDL_GetTicks64();

            const bool is_scene_active =
                m_skip_mode ||
                m_bg.is_transitioning() ||
                m_sprites.is_animating() ||
                m_mouths.is_animating() ||
                m_eq.is_shaking() ||
                m_video.is_playing() ||
                !m_text.is_finished() ||
                m_overlay.is_animating() ||
                m_dialogue_box.is_animating() ||
                m_name_box.is_animating() ||
                m_bg.is_rotating() ||
                m_eq.has_active_particles() ||
                (m_wait_state == vm_wait_state::wait_video) ||
                (m_wait_state == vm_wait_state::wait_timer) ||
                (m_wait_state == vm_wait_state::wait_select) ||
                (m_wait_state == vm_wait_state::wait_shsm);

            bool had_event = false;
            if (is_scene_active)
            {
                while (SDL_PollEvent(&event))
                {
                    handle_event(event);
                    had_event = true;
                }
            }
            else
            {
                // sleep there are no events yet
                if (SDL_WaitEventTimeout(&event, int(k_idle_poll_ms)))
                {
                    handle_event(event);
                    had_event = true;
                    while (SDL_PollEvent(&event))
                    {
                        handle_event(event);
                        had_event = true;
                    }
                }
            }

            const Uint32 win_flags = SDL_GetWindowFlags(m_window);
            if (win_flags & SDL_WINDOW_MINIMIZED)
            {
                SDL_Delay(65);
                continue;
            }

            const auto prev_state = m_wait_state;
            const size_t prev_pc = m_pc;

            update();

            const bool state_changed = had_event || (m_wait_state != prev_state) || (m_pc != prev_pc) || m_frame_dirty;

            if (m_skip_mode)
            {
                if (frame_start - last_skip_present_ms >= k_skip_render_ms)
                {
                    render();
                    last_skip_present_ms = frame_start;
                    m_frame_dirty = false;
                }
            }
            else
            {
                if (last_skip_present_ms != 0)
                {
                    last_skip_present_ms = 0;
                    m_frame_dirty = true;
                }
                if (is_scene_active || state_changed || m_frame_dirty)
                {
                    render();
                    m_frame_dirty = false;
                }
            }

            const uint32_t target_ms = m_skip_mode ? 8 : (is_scene_active ? k_active_frame_ms : 50);
            const uint64_t frame_elapsed = SDL_GetTicks64() - frame_start;
            if (frame_elapsed < target_ms)
            {
                SDL_Delay(uint32_t(target_ms - frame_elapsed));
            }
        }
    }

} // namespace umi::core
