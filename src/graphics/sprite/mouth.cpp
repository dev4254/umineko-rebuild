#include "graphics/sprite/mouth.h"
#include "stb/stb_image.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace umi::graphics
{

    namespace
    {
        std::string trim_clean(const std::string &s)
        {
            size_t a = 0;
            while (a < s.size() && (std::isspace((unsigned char)s[a]) || s[a] == '"'))
                ++a;
            size_t b = s.size();
            while (b > a && (std::isspace((unsigned char)s[b - 1]) || s[b - 1] == '"'))
                --b;
            return s.substr(a, b - a);
        }
    } // namespace

    mouth_engine::~mouth_engine()
    {
        shutdown();
    }

    void mouth_engine::set_talking_state(const std::string &speaker_char_id, bool is_voice_playing)
    {
        if (!speaker_char_id.empty())
            m_current_speaker = speaker_char_id;

        const bool was_talking = m_is_talking;
        m_is_talking = is_voice_playing && !m_current_speaker.empty();

        if (!m_is_talking)
        {
            m_current_frame = 0;
            m_next_frame_ms = 0;
        }
        else if (!was_talking)
        {
            if (m_voice_start_ms == 0)
                m_voice_start_ms = SDL_GetTicks64();
            m_current_frame = m_amplitudes.empty() ? 0 : std::min<int>(2, int(m_amplitudes[0]));
        }
    }

    void mouth_engine::clear_cache()
    {
        for (auto &kv : m_cache)
        {
            for (int k = 0; k < 3; ++k)
            {
                if (kv.second.frame_tex[k])
                    SDL_DestroyTexture(kv.second.frame_tex[k]);
            }
        }
        m_cache.clear();
        m_gc.clear();
    }

    bool mouth_engine::init(
        SDL_Renderer *renderer,
        const std::string &sprites_base_dir,
        int screen_w,
        int screen_h,
        const std::string &default_cfg_path)
    {
        shutdown();
        if (!renderer)
            return false;

        m_ren = renderer;
        m_screen_w = screen_w;
        m_screen_h = screen_h;

        m_base_dir = sprites_base_dir;
        std::replace(m_base_dir.begin(), m_base_dir.end(), '\\', '/');
        if (!m_base_dir.empty() && m_base_dir.back() != '/')
            m_base_dir.push_back('/');

        fs::path reg_file;
        if (!default_cfg_path.empty() && fs::exists(default_cfg_path))
        {
            reg_file = default_cfg_path;
        }
        else
        {
            // Resolve game/ directory relative to sprites_base_dir ("<root>/game/assets/sprites/")
            fs::path sprites_path = fs::path(m_base_dir);
            if (sprites_path.filename().empty())
                sprites_path = sprites_path.parent_path();
            const fs::path game_dir = sprites_path.parent_path().parent_path();

            for (const fs::path &candidate : {
                     game_dir / "scripts" / "story" / "default.txt",
                     game_dir / "scripts" / "default.txt",
                     game_dir / "default.txt",
                     game_dir / "default.cfg"})
            {
                if (fs::exists(candidate))
                {
                    reg_file = candidate;
                    break;
                }
            }
        }

        if (!reg_file.empty())
        {
            load_anchors_from_file(reg_file.string());
        }
        else
        {
            SDL_Log("mouth_engine: warning - default.txt not found relative to '%s'", m_base_dir.c_str());
        }

        return true;
    }

    std::string mouth_engine::normalize_char_id(const std::string &cid)
    {
        if (cid == "01" || cid == "ki2" || cid == "kin2") return "kin";
        if (cid == "02" || cid == "kr2") return "kra";
        if (cid == "03" || cid == "na3") return "nat";
        if (cid == "04" || cid == "je2") return "jes";
        if (cid == "05" || cid == "ev3") return "eva";
        if (cid == "06" || cid == "hi2") return "hid";
        if (cid == "07" || cid == "ge2") return "geo";
        if (cid == "08" || cid == "ru2") return "rud";
        if (cid == "09" || cid == "ki3") return "kir";
        if (cid == "10" || cid == "bu2" || cid == "bu3" || cid == "but2" || cid == "but3") return "but";
        if (cid == "11" || cid == "en2" || cid == "en3") return "enj";
        if (cid == "12" || cid == "ro2") return "ros";
        if (cid == "13" || cid == "ma2") return "mar";
        if (cid == "14" || cid == "ge3") return "gen";
        if (cid == "15" || cid == "sh2") return "sha";
        if (cid == "16" || cid == "ka2") return "kan";
        if (cid == "17") return "goh";
        if (cid == "18" || cid == "kum2") return "kum";
        if (cid == "19" || cid == "na2") return "nan";
        if (cid == "27" || cid == "be2" || cid == "be3" || cid == "be4" || cid == "be5" || cid == "bea_k") return "bea";
        if (cid == "28" || cid == "be_k") return "ber";
        if (cid == "29") return "lam";
        if (cid == "30" || cid == "vir") return "wal";
        if (cid == "31") return "ron";
        if (cid == "32") return "gap";
        if (cid == "33") return "sak";
        if (cid == "34" || cid == "eva_b") return "ev2";
        if (cid == "46") return "eri";
        if (cid == "47") return "dla";
        if (cid == "48") return "ger";
        if (cid == "49") return "cor";
        if (cid == "50") return "fea";
        if (cid == "53" || cid == "lio") return "rio";
        if (cid == "54") return "wil";
        if (cid == "55" || cid == "ku2") return "cla";
        return cid;
    }

    void mouth_engine::bind_slot_char(const std::string &slot, const std::string &char_id)
    {
        if (slot.empty())
            return;
        if (char_id.empty() || char_id == "non")
            m_slot_char_overrides.erase(slot);
        else
            m_slot_char_overrides[slot] = char_id;
    }

    bool mouth_engine::load_anchors_from_file(const std::string &filepath)
    {
        std::ifstream in(filepath);
        if (!in.is_open())
            return false;

        struct reg_entry
        {
            bool has_x = false;
            bool has_y = false;
            float x = 0.0f;
            float y = 0.0f;
        };

        std::unordered_map<std::string, reg_entry> entries;
        std::string line;
        std::string current_sec;

        while (std::getline(in, line))
        {
            size_t a = 0;
            while (a < line.size() && std::isspace((unsigned char)line[a]))
                ++a;
            size_t b = line.size();
            while (b > a && std::isspace((unsigned char)line[b - 1]))
                --b;
            line = line.substr(a, b - a);

            if (line.empty() || line[0] == ';')
                continue;

            if (line.front() == '[' && line.back() == ']')
            {
                current_sec = trim_clean(line.substr(1, line.size() - 2));
                continue;
            }

            const size_t eq = line.find('=');
            if (eq == std::string::npos || current_sec.empty())
                continue;

            const std::string raw_k = trim_clean(line.substr(0, eq));
            const std::string raw_v = trim_clean(line.substr(eq + 1));
            const float val = std::strtof(raw_v.c_str(), nullptr);

         auto make_key = [&](const std::string &base) -> std::string
         {
             if (current_sec == "sprites" || current_sec == "mouth" || current_sec == "default")
                 return base;
             const std::string sec_pref = current_sec + "_";
             if (base.rfind(sec_pref, 0) == 0)
                 return base;
             return sec_pref + base;
         };

         if (raw_k.size() > 2 && raw_k.substr(raw_k.size() - 2) == "_x")
         {
             const std::string key = make_key(raw_k.substr(0, raw_k.size() - 2));
             entries[key].x = val;
             entries[key].has_x = true;
         }
         else if (raw_k.size() > 2 && raw_k.substr(raw_k.size() - 2) == "_y")
         {
             const std::string key = make_key(raw_k.substr(0, raw_k.size() - 2));
             entries[key].y = val;
             entries[key].has_y = true;
         }

        }

        for (const auto &kv : entries)
        {
            const reg_entry &re = kv.second;
            if (re.has_x && re.has_y)
            {
                const int dx = int(std::lround(re.x));
                const int dy = int(std::lround(re.y));
                m_offsets["anchor_" + kv.first] = SDL_Point{dx, dy};
            }
        }

        SDL_Log("mouth_engine: loaded %llu mouth anchor entries from '%s'",
                static_cast<unsigned long long>(m_offsets.size()),
                filepath.c_str());

        return true;
    }

    void mouth_engine::shutdown()
    {
        for (auto &kv : m_cache)
        {
            for (int k = 0; k < 3; ++k)
            {
                if (kv.second.frame_tex[k])
                    SDL_DestroyTexture(kv.second.frame_tex[k]);
            }
        }
        m_cache.clear();
        m_offsets.clear();
        m_current_speaker.clear();
        m_is_talking = false;
        m_current_frame = 0;
        m_pattern_step = 0;
        m_next_frame_ms = 0;
        m_amplitudes.clear();
        m_voice_start_ms = 0;
        m_ren = nullptr;
    }

    void mouth_engine::set_screen_size(int w, int h)
    {
        if (w > 0 && h > 0)
        {
            m_screen_w = w;
            m_screen_h = h;
        }
    }

    void mouth_engine::set_mouth_offset(const std::string &char_or_pose_key, int offset_x, int offset_y)
    {
        m_offsets["manual_" + char_or_pose_key] = SDL_Point{offset_x, offset_y};
    }

    const mouth_engine::mouth_sheet *mouth_engine::load_or_get_sheet(
        const std::string &char_id,
        const std::string &pose_name,
        bool grayscale)
    {
        if (!m_ren || char_id.empty() || pose_name.empty())
            return nullptr;

        const std::string prefix = char_id + "_";
        const std::string pose_key = (pose_name.rfind(prefix, 0) == 0) ? pose_name : (prefix + pose_name);
        std::string resolved_pose = pose_key;
        std::string mouth_path = m_base_dir + char_id + "/2/" + resolved_pose + ".png";

        const size_t u1 = pose_key.find('_');
        const size_t u2 = (u1 != std::string::npos) ? pose_key.find('_', u1 + 1) : std::string::npos;
        const std::string body_type = (u2 != std::string::npos) ? pose_key.substr(u1 + 1, u2 - u1 - 1) : "";

        std::vector<std::string> fallbacks;
        if (!body_type.empty())
        {
            fallbacks.push_back(prefix + body_type + "_defo1");
            if (body_type.size() >= 1)
                fallbacks.push_back(prefix + std::string(1, body_type[0]) + "11_defo1");
        }
        fallbacks.push_back(prefix + "a11_defo1");

        if (!fs::exists(mouth_path))
        {
            bool found = false;
            for (const auto &fb : fallbacks)
            {
                const std::string cand = m_base_dir + char_id + "/2/" + fb + ".png";
                if (fs::exists(cand))
                {
                    resolved_pose = fb;
                    mouth_path = cand;
                    found = true;
                    break;
                }
            }
            if (!found)
                return nullptr;
        }

        const std::string cache_key = grayscale ? (mouth_path + "#gray") : mouth_path;
        auto it = m_cache.find(cache_key);
        if (it != m_cache.end())
        {
            const size_t bytes = size_t(it->second.frame_w[0] + it->second.frame_w[1] + it->second.frame_w[2]) *
                                 size_t(it->second.frame_h) * 4;
            m_gc.touch(cache_key, bytes, SDL_GetTicks64());
            return &it->second;
        }

        if (!fs::exists(mouth_path))
            return nullptr;

        int mw = 0;
        int mh = 0;
        int mcomp = 0;
        unsigned char *mdata = stbi_load(mouth_path.c_str(), &mw, &mh, &mcomp, 4);
        if (!mdata || mw < 4 || mh <= 0)
        {
            if (mdata)
                stbi_image_free(mdata);
            return nullptr;
        }

        // Umineko lip-sync strips contain 4 horizontal frames (":a/4,0,3;")
        const int cell_w = mw / 4;

        mouth_sheet sheet{};
        sheet.frame_h = mh;

        auto manual_it = m_offsets.find("manual_" + resolved_pose);
        auto anchor_it = m_offsets.find("anchor_" + resolved_pose);
        if (anchor_it == m_offsets.end())
        {
            for (const auto &fb : fallbacks)
            {
                if (auto fit = m_offsets.find("anchor_" + fb); fit != m_offsets.end())
                {
                    anchor_it = fit;
                    break;
                }
            }
        }

        if (manual_it != m_offsets.end())
        {
            sheet.matched_x = manual_it->second.x;
            sheet.matched_y = manual_it->second.y;
        }
        else if (anchor_it != m_offsets.end())
        {
            sheet.matched_x = anchor_it->second.x;
            sheet.matched_y = anchor_it->second.y;
        }
        else
        {
            // No exact mouth coordinates for this pose: skip overlay to prevent floating mouth
            stbi_image_free(mdata);
            return nullptr;
        }

        constexpr int k_src_indices[3] = {0, 2, 3};
        std::vector<unsigned char> sub(size_t(cell_w) * size_t(mh) * 4, 0);
        std::vector<unsigned char> copy_buf(sub.size(), 0);

        for (int k = 0; k < 3; ++k)
        {
            const int src_x0 = k_src_indices[k] * cell_w;
            std::fill(sub.begin(), sub.end(), 0);

            for (int y = 0; y < mh; ++y)
            {
                for (int x = 0; x < cell_w; ++x)
                {
                    const size_t sidx = size_t(y * mw + (src_x0 + x)) * 4;
                    const size_t didx = size_t(y * cell_w + x) * 4;

                    unsigned char r = mdata[sidx + 0];
                    unsigned char g = mdata[sidx + 1];
                    unsigned char b = mdata[sidx + 2];
                    unsigned char a = mdata[sidx + 3];

                    // Unpremultiply alpha to avoid dark fringe artifacts
                    if (a > 0 && a < 255)
                    {
                        r = (unsigned char)std::min(255, (int(r) * 255) / int(a));
                        g = (unsigned char)std::min(255, (int(g) * 255) / int(a));
                        b = (unsigned char)std::min(255, (int(b) * 255) / int(a));
                    }

                    if (grayscale)
                    {
                        const unsigned char luma = (unsigned char)((int(r) * 77 + int(g) * 150 + int(b) * 29) >> 8);
                        r = g = b = luma;
                    }

                    sub[didx + 0] = r;
                    sub[didx + 1] = g;
                    sub[didx + 2] = b;
                    sub[didx + 3] = a;
                }
            }

            // Alpha bleeding: dilate RGB into transparent neighbors so bilinear scaling stays clean
            for (int pass = 0; pass < 3; ++pass)
            {
                copy_buf = sub;
                for (int y = 0; y < mh; ++y)
                {
                    for (int x = 0; x < cell_w; ++x)
                    {
                        const size_t idx = size_t(y * cell_w + x) * 4;
                        if (copy_buf[idx + 3] > 0)
                            continue;
                        int sum_r = 0;
                        int sum_g = 0;
                        int sum_b = 0;
                        int count = 0;
                        for (int dy = -1; dy <= 1; ++dy)
                        {
                            const int ny = y + dy;
                            if (ny < 0 || ny >= mh)
                                continue;
                            for (int dx = -1; dx <= 1; ++dx)
                            {
                                const int nx = x + dx;
                                if (nx < 0 || nx >= cell_w)
                                    continue;
                                const size_t nidx = size_t(ny * cell_w + nx) * 4;
                                if (copy_buf[nidx + 3] > 64)
                                {
                                    sum_r += copy_buf[nidx + 0];
                                    sum_g += copy_buf[nidx + 1];
                                    sum_b += copy_buf[nidx + 2];
                                    ++count;
                                }
                            }
                        }
                        if (count > 0)
                        {
                            sub[idx + 0] = (unsigned char)(sum_r / count);
                            sub[idx + 1] = (unsigned char)(sum_g / count);
                            sub[idx + 2] = (unsigned char)(sum_b / count);
                        }
                    }
                }
            }

            SDL_Texture *ftex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, cell_w, mh);
            if (ftex)
            {
                SDL_UpdateTexture(ftex, nullptr, sub.data(), cell_w * 4);
                SDL_SetTextureBlendMode(ftex, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(ftex, SDL_ScaleModeLinear);
            }
            sheet.frame_tex[k] = ftex;
            sheet.frame_w[k] = cell_w;
        }

        stbi_image_free(mdata);
        auto inserted = m_cache.emplace(cache_key, sheet);

        const size_t bytes = size_t(cell_w) * 3 * size_t(mh) * 4;
        m_gc.touch(cache_key, bytes, SDL_GetTicks64());

        return &inserted.first->second;
    }


    void mouth_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        if (!m_is_talking)
        {
            m_current_frame = 0;
            if (now - m_last_gc_ms >= 1000)
            {
                m_last_gc_ms = now;
                m_gc.collect(
                    now,
                    [](const std::string &) { return false; },
                    [this](const std::string &path)
                    {
                        auto cit = m_cache.find(path);
                        if (cit != m_cache.end())
                        {
                            for (int k = 0; k < 3; ++k)
                            {
                                if (cit->second.frame_tex[k])
                                    SDL_DestroyTexture(cit->second.frame_tex[k]);
                            }
                            m_cache.erase(cit);
                        }
                    });
            }
            return;
        }

        if (!m_amplitudes.empty())
        {
            constexpr uint64_t k_audio_latency_ms = 20;
            const uint64_t raw_elapsed = (now >= m_voice_start_ms) ? (now - m_voice_start_ms) : 0;
            if (raw_elapsed < k_audio_latency_ms)
            {
                m_current_frame = 0;
            }
            else
            {
                const size_t step = size_t((raw_elapsed - k_audio_latency_ms) / 40);
                if (step < m_amplitudes.size())
                    m_current_frame = std::min<int>(2, int(m_amplitudes[step]));
                else
                    m_current_frame = 0;
            }
        }

        /*else
        {
            m_current_frame = 0;
        }*/
    }

    void mouth_engine::render(const std::vector<active_sprite_info> &active_sprites)
    {
        if (!m_ren || active_sprites.empty() || !m_is_talking)
            return;

        const std::string norm_speaker = normalize_char_id(m_current_speaker);
        const float base_scale = (float(m_screen_h) / 1080.0f) * 0.85f;

        for (const auto &spr : active_sprites)
        {
            if (spr.alpha <= 0.005f)
                continue;

            std::string effective_char = spr.char_id;
            if (auto ov_it = m_slot_char_overrides.find(spr.slot); ov_it != m_slot_char_overrides.end())
                effective_char = ov_it->second;

            if (normalize_char_id(effective_char) != norm_speaker)
                continue;

            const mouth_sheet *sheet = load_or_get_sheet(effective_char, spr.pose_name, spr.grayscale);
            if (!sheet || sheet->frame_h <= 0)
                continue;

            const int f_idx = std::clamp(m_current_frame, 0, 2);
            SDL_Texture *ftex = sheet->frame_tex[f_idx];
            const int fw = sheet->frame_w[f_idx];
            if (!ftex || fw <= 0)
                continue;

            const float sx = base_scale * spr.scale_x;
            const float sy = base_scale * spr.scale_y;

            SDL_FRect fdst{};
            fdst.x = float(spr.dst_rect.x) + float(sheet->matched_x) * sx;
            fdst.y = float(spr.dst_rect.y) + float(sheet->matched_y) * sy;
            fdst.w = float(fw) * sx;
            fdst.h = float(sheet->frame_h) * sy;

            const Uint8 a = Uint8(std::lround(std::clamp(spr.alpha, 0.0f, 1.0f) * 255.0f));
            SDL_SetTextureColorMod(ftex, spr.mod_r, spr.mod_g, spr.mod_b);
            SDL_SetTextureAlphaMod(ftex, a);
            SDL_RenderCopyF(m_ren, ftex, nullptr, &fdst);
        }
    }

} // namespace umi::graphics
