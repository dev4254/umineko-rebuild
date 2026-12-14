#include "graphics/sprite/sprite.h"
#include "stb/stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>

namespace fs = std::filesystem;

namespace umi::graphics
{

    sprite_engine::~sprite_engine()
    {
        shutdown();
    }

    bool sprite_engine::init(
        SDL_Renderer *renderer,
        const std::string &sprites_base_dir,
        int screen_w,
        int screen_h)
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

        return true;
    }

    void sprite_engine::shutdown()
    {
        for (auto &kv : m_cache)
        {
            if (kv.second.tex)
                SDL_DestroyTexture(kv.second.tex);
        }
        m_cache.clear();
        m_lru_keys.clear();
        m_back_slots.clear();
        m_front_slots.clear();
        m_slot_order.clear();
        m_ren = nullptr;
    }

    void sprite_engine::register_slot_in_order(const std::string &slot_name)
    {
        if (std::find(m_slot_order.begin(), m_slot_order.end(), slot_name) == m_slot_order.end())
        {
            const int ord = extract_slot_order(slot_name);
            auto pos = std::find_if(m_slot_order.begin(), m_slot_order.end(),
                                    [&](const std::string &existing)
                                    { return extract_slot_order(existing) > ord; });
            m_slot_order.insert(pos, slot_name);
        }
    }

    void sprite_engine::remove_slot_from_order(const std::string &slot_name)
    {
        m_slot_order.erase(std::remove(m_slot_order.begin(), m_slot_order.end(), slot_name), m_slot_order.end());
    }

    void sprite_engine::set_sprite_visible(const std::string &slot, bool visible)
    {
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
            it->second.visible = visible;
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end())
            it->second.current.visible = visible;
    }

    void sprite_engine::set_sprite_blend_mode(const std::string &slot, const std::string &mode)
    {
        const SDL_BlendMode bm = (mode == "add") ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND;
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
            it->second.blend_mode = bm;
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end())
            it->second.current.blend_mode = bm;
    }

    void sprite_engine::set_scale_center(const std::string &slot, int cx, int cy)
    {
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
        {
            it->second.scale_cx = float(cx);
            it->second.scale_cy = float(cy);
            it->second.has_scale_center = true;
        }
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end())
        {
            it->second.current.scale_cx = float(cx);
            it->second.current.scale_cy = float(cy);
            it->second.current.has_scale_center = true;
        }
    }

    void sprite_engine::set_z_order_override(const std::string &target_slot, const std::string &ref_slot)
    {
        if (target_slot.empty() || ref_slot.empty() || target_slot == ref_slot)
            return;

        register_slot_in_order(target_slot);
        register_slot_in_order(ref_slot);

        // Move target_slot directly before (under) ref_slot in m_slot_order
        remove_slot_from_order(target_slot);
        auto ref_it = std::find(m_slot_order.begin(), m_slot_order.end(), ref_slot);
        m_slot_order.insert(ref_it, target_slot);
    }

    void sprite_engine::set_screen_size(int w, int h)
    {
        if (w > 0 && h > 0)
        {
            m_screen_w = w;
            m_screen_h = h;
        }
    }

    bool sprite_engine::is_animating() const
    {
        for (const auto &kv : m_front_slots)
        {
            if (kv.second.animating)
                return true;
        }
        return false;
    }

    bool sprite_engine::is_texture_in_use(SDL_Texture *tex) const
    {
        if (!tex)
            return false;
        for (const auto &kv : m_back_slots)
        {
            if (kv.second.tex == tex)
                return true;
        }
        for (const auto &kv : m_front_slots)
        {
            if (kv.second.current.tex == tex || kv.second.prev.tex == tex)
                return true;
        }
        return false;
    }

    void sprite_engine::evict_lru_if_needed()
    {
        while (m_cache.size() > k_max_cached_textures && !m_lru_keys.empty())
        {
            const std::string oldest_key = m_lru_keys.back();
            auto it = m_cache.find(oldest_key);
            if (it == m_cache.end())
            {
                m_lru_keys.pop_back();
                continue;
            }
            if (is_texture_in_use(it->second.tex))
            {
                m_lru_keys.splice(m_lru_keys.begin(), m_lru_keys, it->second.lru_it);
                break;
            }
            if (it->second.tex)
                SDL_DestroyTexture(it->second.tex);
            m_lru_keys.pop_back();
            m_cache.erase(it);
        }
    }

    std::string sprite_engine::resolve_sprite_path(const std::string &char_id, const std::string &pose_name) const
    {
        const std::string prefix = char_id + "_";
        const std::string filename = (pose_name.rfind(prefix, 0) == 0)
                                         ? (pose_name + ".png")
                                         : (prefix + pose_name + ".png");

        const std::string candidates[] = {
            m_base_dir + char_id + "/" + m_costume_folder + "/" + filename,
            m_base_dir + char_id + "/1/" + filename,
            m_base_dir + char_id + "/" + filename,
            m_base_dir + filename};

        for (const std::string &path : candidates)
        {
            if (fs::exists(path))
                return path;
        }
        return "";
    }

    void sprite_engine::preload(const std::vector<sprite_preload_item> &items, size_t max_sprites)
    {
        size_t loaded = 0;
        for (const auto &item : items)
        {
            if (loaded >= max_sprites)
                break;
            if (load_or_get_texture(item.char_id, item.pose_name))
                ++loaded;
        }
    }

    const sprite_engine::cached_tex *sprite_engine::load_or_get_texture(
        const std::string &char_id,
        const std::string &pose_name)
    {
        if (!m_ren || char_id.empty() || pose_name.empty())
            return nullptr;

        const std::string cache_key = char_id + ":" + m_costume_folder + ":" + pose_name;
        auto it = m_cache.find(cache_key);
        if (it != m_cache.end())
        {
            m_lru_keys.splice(m_lru_keys.begin(), m_lru_keys, it->second.lru_it);
            return &it->second;
        }

        const std::string full_path = resolve_sprite_path(char_id, pose_name);
        if (full_path.empty())
            return nullptr;

        int w = 0;
        int h = 0;
        int comp = 0;
        unsigned char *data = stbi_load(full_path.c_str(), &w, &h, &comp, 4);
        if (!data)
            return nullptr;

        SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
        if (!tex)
        {
            stbi_image_free(data);
            return nullptr;
        }

        SDL_UpdateTexture(tex, nullptr, data, w * 4);
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
        stbi_image_free(data);

        m_lru_keys.push_front(cache_key);
        auto inserted = m_cache.emplace(cache_key, cached_tex{tex, w, h, m_lru_keys.begin()});
        evict_lru_if_needed();
        return &inserted.first->second;
    }

    void sprite_engine::load_sprite(const std::string &slot, const std::string &char_id, const std::string &pose_name)
    {
        if (slot.empty())
            return;

        register_slot_in_order(slot);

        sprite_state &st = m_back_slots[slot];
        if (st.char_id != char_id)
        {
            st.x = 0.0f;
            st.y = 0.0f;
            st.scale_x = 1.0f;
            st.scale_y = 1.0f;
            st.alpha = 1.0f;
            st.breakup = 0.0f;
            st.mod_r = 255;
            st.mod_g = 255;
            st.mod_b = 255;
            st.effect = sprite_effect::none;
            st.has_scale_center = false;
            st.blend_mode = SDL_BLENDMODE_BLEND;
        }

        st.visible = true;
        st.char_id = char_id;
        st.pose_name = pose_name;

        const cached_tex *cached = load_or_get_texture(char_id, pose_name);
        if (cached)
        {
            st.tex = cached->tex;
            st.tex_w = cached->w;
            st.tex_h = cached->h;
        }
        else
        {
            st.tex = nullptr;
            st.tex_w = 0;
            st.tex_h = 0;
        }
    }

    void sprite_engine::set_sprite_x(const std::string &slot, int target_x, int duration_ms)
    {
        if (slot.empty())
            return;
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
            it->second.x = float(target_x);

        if (auto it = m_front_slots.find(slot); it != m_front_slots.end() && it->second.current.visible)
        {
            animated_slot &anim = it->second;
            const int actual_dur = (duration_ms > 0) ? std::max(260, duration_ms) : 0;
            if (actual_dur == 0)
            {
                anim.current.x = float(target_x);
                anim.target_x = float(target_x);
            }
            else
            {
                anim.start_x = anim.current.x;
                anim.target_x = float(target_x);
                anim.start_y = anim.current.y;
                anim.target_y = anim.current.y;
                anim.start_alpha = anim.current.alpha;
                anim.target_alpha = anim.current.alpha;
                anim.start_breakup = anim.current.breakup;
                anim.target_breakup = anim.current.breakup;
                anim.animating = true;
                anim.anim_start = SDL_GetTicks64();
                anim.anim_dur_ms = uint32_t(actual_dur);
            }
        }
    }
    void sprite_engine::set_sprite_y(const std::string &slot, int target_y, int duration_ms)
    {
        if (slot.empty())
            return;
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
            it->second.y = float(target_y);
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end() && it->second.current.visible)
        {
            animated_slot &anim = it->second;
            const int actual_dur = (duration_ms > 0) ? std::max(260, duration_ms) : 0;
            if (actual_dur == 0)
            {
                anim.current.y = float(target_y);
                anim.target_y = float(target_y);
            }
            else
            {
                anim.start_x = anim.current.x;
                anim.target_x = anim.current.x;
                anim.start_y = anim.current.y;
                anim.target_y = float(target_y);
                anim.start_alpha = anim.current.alpha;
                anim.target_alpha = anim.current.alpha;
                anim.start_breakup = anim.current.breakup;
                anim.target_breakup = anim.current.breakup;
                anim.animating = true;
                anim.anim_start = SDL_GetTicks64();
                anim.anim_dur_ms = uint32_t(actual_dur);
            }
        }
    }
    void sprite_engine::set_sprite_scale_x(const std::string &slot, int scale_x_pct, int)
    {
        const float sx = std::max(0.01f, float(scale_x_pct) / 100.0f);
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
            it->second.scale_x = sx;
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end())
            it->second.current.scale_x = sx;
    }
    void sprite_engine::set_sprite_scale_y(const std::string &slot, int scale_y_pct, int)
    {
        const float sy = std::max(0.01f, float(scale_y_pct) / 100.0f);
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
            it->second.scale_y = sy;
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end())
            it->second.current.scale_y = sy;
    }
    void sprite_engine::set_sprite_alpha(const std::string &slot, int alpha_0_to_255, int duration_ms)
    {
        if (slot.empty())
            return;
        const float target_a = std::clamp(float(alpha_0_to_255) / 255.0f, 0.0f, 1.0f);
        auto back_it = m_back_slots.find(slot);
        if (back_it != m_back_slots.end())
            back_it->second.alpha = target_a;
        auto front_it = m_front_slots.find(slot);
        if (front_it != m_front_slots.end())
        {
            animated_slot &anim = front_it->second;
            if (duration_ms <= 0)
            {
                anim.current.alpha = target_a;
                anim.target_alpha = target_a;
                if (target_a > 0.005f)
                    anim.current.visible = true;
            }
            else
            {
                anim.current.visible = true;
                anim.start_alpha = anim.current.alpha;
                anim.target_alpha = target_a;
                anim.start_x = anim.current.x;
                anim.target_x = anim.current.x;
                anim.start_y = anim.current.y;
                anim.target_y = anim.current.y;
                anim.animating = true;
                anim.anim_start = SDL_GetTicks64();
                anim.anim_dur_ms = uint32_t(std::clamp(duration_ms, 450, 800));
            }
        }
    }
    void sprite_engine::set_sprite_breakup(const std::string &slot, int breakup_0_to_1000, int duration_ms)
    {
        if (slot.empty())
            return;
        const float target_b = std::clamp(float(breakup_0_to_1000) / 1000.0f, 0.0f, 1.0f);
        auto back_it = m_back_slots.find(slot);
        if (back_it != m_back_slots.end())
        {
            back_it->second.breakup = target_b;
            back_it->second.effect = (target_b > 0.005f) ? sprite_effect::witch_breakup : sprite_effect::none;
        }
        auto front_it = m_front_slots.find(slot);
        if (front_it != m_front_slots.end())
        {
            animated_slot &anim = front_it->second;
            if (duration_ms <= 0)
            {
                anim.current.breakup = target_b;
                anim.current.effect = (target_b > 0.005f) ? sprite_effect::witch_breakup : sprite_effect::none;
                anim.target_breakup = target_b;
            }
            else
            {
                anim.current.visible = true;
                anim.current.effect = sprite_effect::witch_breakup;
                anim.start_breakup = anim.current.breakup;
                anim.target_breakup = target_b;
                anim.start_alpha = anim.current.alpha;
                anim.target_alpha = (target_b < 0.01f) ? 1.0f : 0.0f;
                anim.start_x = anim.current.x;
                anim.target_x = anim.current.x;
                anim.start_y = anim.current.y;
                anim.target_y = anim.current.y;
                anim.animating = true;
                anim.anim_start = SDL_GetTicks64();
                anim.anim_dur_ms = uint32_t(std::clamp(duration_ms, 550, 850));
            }
        }
    }
    void sprite_engine::set_sprite_darken(const std::string &slot, uint8_t r, uint8_t g, uint8_t b)
    {
        if (auto it = m_back_slots.find(slot); it != m_back_slots.end())
        {
            it->second.mod_r = r;
            it->second.mod_g = g;
            it->second.mod_b = b;
        }
        if (auto it = m_front_slots.find(slot); it != m_front_slots.end())
        {
            it->second.current.mod_r = r;
            it->second.current.mod_g = g;
            it->second.current.mod_b = b;
        }
    }
    void sprite_engine::clear_sprite(const std::string &slot)
    {
        if (slot.empty())
            return;
        if (slot == "*" || slot == "-1")
        {
            m_back_slots.clear();
            m_slot_order.clear();
            return;
        }
        if (m_back_slots.erase(slot) > 0)
        {
            remove_slot_from_order(slot);
            return;
        }
        const std::string prefix = slot + "_";
        for (auto it = m_back_slots.begin(); it != m_back_slots.end();)
        {
            if (it->first.rfind(prefix, 0) == 0)
            {
                remove_slot_from_order(it->first);
                it = m_back_slots.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
    void sprite_engine::clear_all()
    {
        m_back_slots.clear();
        m_slot_order.clear();
    }
    bool sprite_engine::is_magical_char(const std::string &cid)
    {
        return cid == "bea" || cid == "be3" || cid == "ber" || cid == "lam" ||
               cid == "wal" || cid == "ron" || cid == "gap" || cid == "zep" ||
               cid == "fur" || cid == "fea" || cid == "eva_b" ||
               (cid.size() == 3 && cid.rfind("rg", 0) == 0);
    }
    int sprite_engine::extract_slot_order(const std::string &slot_name)
    {
        const size_t underscore = slot_name.rfind('_');
        if (underscore != std::string::npos && underscore + 1 < slot_name.size())
            return std::atoi(slot_name.c_str() + underscore + 1);
        return 0;
    }
    void sprite_engine::flush(int duration_ms, bool instant_skip)
    {
        const uint32_t in_dur = instant_skip ? 0 : std::max<uint32_t>(450u, uint32_t(duration_ms));
        const uint32_t out_dur = instant_skip ? 0 : 420u;
        const uint64_t now = SDL_GetTicks64();
        for (auto &kv : m_front_slots)
        {
            const std::string &slot_name = kv.first;
            animated_slot &anim = kv.second;
            if (m_back_slots.find(slot_name) == m_back_slots.end() && anim.current.visible)
            {
                if (out_dur == 0)
                {
                    anim.current.visible = false;
                    anim.current.alpha = 0.0f;
                    anim.fading_prev = false;
                    anim.animating = false;
                }
                else
                {
                    const bool is_meta_or_witch = (extract_slot_order(slot_name) >= 23) || is_magical_char(anim.current.char_id);
                    anim.fading_prev = false;
                    anim.start_alpha = anim.current.alpha;
                    anim.target_alpha = 0.0f;
                    anim.start_x = anim.current.x;
                    anim.target_x = anim.current.x;
                    anim.start_y = anim.current.y;
                    anim.target_y = anim.current.y + 14.0f;
                    anim.start_breakup = anim.current.breakup;
                    anim.target_breakup = is_meta_or_witch ? 0.90f : 0.0f;
                    anim.current.effect = is_meta_or_witch ? sprite_effect::witch_breakup : sprite_effect::none;
                    anim.animating = true;
                    anim.anim_start = now;
                    anim.anim_dur_ms = is_meta_or_witch ? 600u : out_dur;
                }
            }
        }
        for (const auto &kv : m_back_slots)
        {
            const std::string &slot_name = kv.first;
            const sprite_state &target_st = kv.second;
            animated_slot &anim = m_front_slots[slot_name];
            if (in_dur == 0)
            {
                anim.current = target_st;
                anim.current.visible = true;
                anim.current.alpha = 1.0f;
                anim.current.breakup = 0.0f;
                anim.current.effect = sprite_effect::none;
                anim.fading_prev = false;
                anim.animating = false;
                continue;
            }
            const bool is_new_character = (!anim.current.visible || anim.current.char_id != target_st.char_id);
            const bool is_meta_or_witch = (extract_slot_order(slot_name) >= 23) || is_magical_char(target_st.char_id);
            if (is_new_character)
            {
                const float init_brk = is_meta_or_witch ? 1.0f : 0.0f;
                anim.current = target_st;
                anim.current.visible = true;
                anim.current.alpha = 0.0f;
                anim.current.breakup = init_brk;
                anim.current.effect = is_meta_or_witch ? sprite_effect::witch_breakup : sprite_effect::none;
                anim.fading_prev = false;
                anim.start_alpha = 0.0f;
                anim.target_alpha = 1.0f;
                anim.start_x = target_st.x;
                anim.target_x = target_st.x;
                anim.start_y = target_st.y + 24.0f;
                anim.target_y = target_st.y;
                anim.start_breakup = init_brk;
                anim.target_breakup = 0.0f;
                anim.animating = true;
                anim.anim_start = now;
                anim.anim_dur_ms = is_meta_or_witch ? 850u : in_dur;
            }
            else if (anim.current.tex != nullptr && anim.current.tex != target_st.tex)
            {
                anim.prev = sprite_state{};
                anim.fading_prev = false;
                anim.start_x = anim.current.x;
                anim.target_x = target_st.x;
                anim.start_y = anim.current.y;
                anim.target_y = target_st.y;
                anim.current = target_st;
                anim.current.visible = true;
                anim.current.alpha = 1.0f;
                anim.current.breakup = 0.0f;
                anim.current.effect = sprite_effect::none;
                anim.start_alpha = 1.0f;
                anim.target_alpha = 1.0f;
                anim.start_breakup = 0.0f;
                anim.target_breakup = 0.0f;
                anim.animating = (anim.start_x != anim.target_x || anim.start_y != anim.target_y);
                anim.anim_start = now;
                anim.anim_dur_ms = anim.animating ? in_dur : 0u;
            }
            else
            {
                anim.fading_prev = false;
                anim.start_alpha = anim.current.alpha;
                anim.target_alpha = 1.0f;
                anim.start_x = anim.current.x;
                anim.target_x = target_st.x;
                anim.start_y = anim.current.y;
                anim.target_y = target_st.y;
                anim.start_breakup = anim.current.breakup;
                anim.target_breakup = 0.0f;
                anim.animating = (anim.start_x != anim.target_x ||
                                  anim.start_y != anim.target_y ||
                                  anim.start_alpha < 0.99f ||
                                  anim.start_breakup > 0.01f);
                anim.anim_start = now;
                anim.anim_dur_ms = in_dur;
            }
        }
    }
    void sprite_engine::update()
    {
        const uint64_t now = SDL_GetTicks64();
        for (auto it = m_front_slots.begin(); it != m_front_slots.end();)
        {
            animated_slot &anim = it->second;
            if (anim.animating)
            {
                const uint64_t elapsed = (now >= anim.anim_start) ? (now - anim.anim_start) : 0;
                if (elapsed >= anim.anim_dur_ms)
                {
                    anim.current.alpha = anim.target_alpha;
                    anim.current.x = anim.target_x;
                    anim.current.y = anim.target_y;
                    anim.current.breakup = anim.target_breakup;
                    if (anim.target_breakup <= 0.005f)
                        anim.current.effect = sprite_effect::none;
                    anim.fading_prev = false;
                    anim.animating = false;
                    if (anim.target_alpha <= 0.001f)
                        anim.current.visible = false;
                }
                else
                {
                    const float raw_t = float(elapsed) / float(anim.anim_dur_ms);
                    const float inv = 1.0f - raw_t;
                    const float t = 1.0f - (inv * inv * inv);
                    anim.current.alpha = anim.start_alpha + (anim.target_alpha - anim.start_alpha) * t;
                    anim.current.x = anim.start_x + (anim.target_x - anim.start_x) * t;
                    anim.current.y = anim.start_y + (anim.target_y - anim.start_y) * t;
                    anim.current.breakup = anim.start_breakup + (anim.target_breakup - anim.start_breakup) * t;
                    anim.prev.x = anim.current.x;
                    anim.prev.y = anim.current.y;
                }
            }
            if (!anim.current.visible && !anim.animating)
                it = m_front_slots.erase(it);
            else
                ++it;
        }
    }
    SDL_Rect sprite_engine::compute_sprite_rect(const sprite_state &st) const
    {
        const float base_scale = (float(m_screen_h) / 1080.0f) * 0.85f;
        const float unscaled_w = float(st.tex_w) * base_scale;
        const float unscaled_h = float(st.tex_h) * base_scale;
        const float offset_x_px = st.x * (float(m_screen_w) / 1920.0f);
        const float offset_y_px = st.y * (float(m_screen_h) / 1080.0f);
        const float x0 = (float(m_screen_w) * 0.5f) - (unscaled_w * 0.5f) + offset_x_px;
        const float y0 = float(m_screen_h) - unscaled_h + offset_y_px;
        const int dst_w = int(std::lround(unscaled_w * st.scale_x));
        const int dst_h = int(std::lround(unscaled_h * st.scale_y));
        if (st.has_scale_center)
        {
            const float piv_x = (float(m_screen_w) * 0.5f) + st.scale_cx * (float(m_screen_w) / 1920.0f);
            const float piv_y = (float(m_screen_h) * 0.5f) + st.scale_cy * (float(m_screen_h) / 1080.0f);
            const int dst_x = int(std::lround(piv_x + (x0 - piv_x) * st.scale_x));
            const int dst_y = int(std::lround(piv_y + (y0 - piv_y) * st.scale_y));
            return SDL_Rect{dst_x, dst_y, dst_w, dst_h};
        }
        const int dst_x = (m_screen_w / 2) - (dst_w / 2) + int(std::lround(offset_x_px));
        const int dst_y = m_screen_h - dst_h + int(std::lround(offset_y_px));
        return SDL_Rect{dst_x, dst_y, dst_w, dst_h};
    }
    void sprite_engine::draw_witch_breakup(const sprite_state &st, const SDL_Rect &dst, Uint8 alpha) const
    {
        const float b = st.breakup;
        const float scale_y = float(dst.h) / float(st.tex_h);
        SDL_SetTextureAlphaMod(st.tex, alpha);
        const Uint8 gb = Uint8(std::lround(255.0f - b * 120.0f));
        SDL_SetTextureColorMod(st.tex, 255, 255, gb);
        constexpr int k_slice_h = 20;
        const float max_spread = 210.0f * (float(m_screen_w) / 1920.0f) * (b * b);
        for (int sy = 0; sy < st.tex_h; sy += k_slice_h)
        {
            const int sh = std::min(k_slice_h, st.tex_h - sy);
            const int dy = dst.y + int(std::lround(float(sy) * scale_y));
            const int dh = std::max(1, int(std::lround(float(sh) * scale_y)));
            const float wave = std::sin(float(sy) * 0.09f + b * 6.28f);
            const float dir = ((sy / k_slice_h) % 2 == 0) ? 1.0f : -1.0f;
            const int dx = dst.x + int(std::lround(dir * max_spread * (0.45f + 0.55f * std::abs(wave))));
            const SDL_Rect src_r{0, sy, st.tex_w, sh};
            const SDL_Rect dst_r{dx, dy, dst.w, dh};
            SDL_RenderCopy(m_ren, st.tex, &src_r, &dst_r);
        }
        SDL_SetTextureColorMod(st.tex, 255, 255, 255);
    }
    void sprite_engine::draw_sprite_state(const sprite_state &st, float override_alpha) const
    {
        if (!st.visible || !st.tex || st.tex_w <= 0 || st.tex_h <= 0 || override_alpha <= 0.005f)
            return;
        const SDL_Rect dst = compute_sprite_rect(st);
        const Uint8 a = Uint8(std::lround(std::clamp(override_alpha, 0.0f, 1.0f) * 255.0f));
        if (st.effect == sprite_effect::witch_breakup || st.breakup > 0.005f)
        {
            draw_witch_breakup(st, dst, a);
            return;
        }
        SDL_SetTextureBlendMode(st.tex, st.blend_mode);
        SDL_SetTextureColorMod(st.tex, st.mod_r, st.mod_g, st.mod_b);
        SDL_SetTextureAlphaMod(st.tex, a);
        SDL_RenderCopy(m_ren, st.tex, nullptr, &dst);
        SDL_SetTextureColorMod(st.tex, 255, 255, 255);
        SDL_SetTextureBlendMode(st.tex, SDL_BLENDMODE_BLEND);
    }
    void sprite_engine::render()
    {
        if (!m_ren || m_front_slots.empty())
            return;
        for (const std::string &slot_name : m_slot_order)
        {
            auto it = m_front_slots.find(slot_name);
            if (it == m_front_slots.end())
                continue;
            const animated_slot &anim = it->second;
            if (!anim.current.visible || anim.current.alpha <= 0.05f)
                continue;
            if (anim.fading_prev)
                draw_sprite_state(anim.prev, 1.0f);
            draw_sprite_state(anim.current, anim.current.alpha);
        }
    }
    std::vector<active_sprite_info> sprite_engine::get_active_sprites() const
    {
        std::vector<active_sprite_info> list;
        for (const std::string &slot_name : m_slot_order)
        {
            auto it = m_front_slots.find(slot_name);
            if (it == m_front_slots.end())
                continue;
            const sprite_state &st = it->second.current;
            if (!st.visible || !st.tex || st.tex_w <= 0 || st.tex_h <= 0 || st.alpha <= 0.005f)
                continue;
            list.push_back(active_sprite_info{
                slot_name,
                st.char_id,
                st.pose_name,
                compute_sprite_rect(st),
                st.alpha,
                st.mod_r,
                st.mod_g,
                st.mod_b,
                st.scale_x,
                st.scale_y});
        }
        return list;
    }
} // namespace umi::graphics
