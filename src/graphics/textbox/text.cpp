#include "graphics/textbox/text.h"

#include <algorithm>
#include <cmath>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb/stb_truetype.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

namespace umi::graphics
{

    namespace
    {
        constexpr int k_atlas_w = 1024;
        constexpr int k_atlas_h = 1024;
        constexpr int k_atlas_pad = 1;

        bool is_same_color(const SDL_Color &a, const SDL_Color &b)
        {
            return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
        }
    } // namespace

    text_engine::text_engine() = default;

    text_engine::~text_engine()
    {
        shutdown();
    }

    uint16_t text_engine::clamp_font_size(uint32_t size)
    {
        return uint16_t(std::clamp<uint32_t>(size, k_min_font_size, k_max_font_size));
    }

    SDL_Color text_engine::resolve_palette(text_color_id id)
    {
        switch (id)
        {
        case text_color_id::red:
            return SDL_Color{255, 65, 65, 255};
        case text_color_id::blue:
            return SDL_Color{85, 170, 255, 255};
        case text_color_id::yellow:
            return SDL_Color{255, 215, 70, 255};
        case text_color_id::gray:
            return SDL_Color{185, 190, 205, 255};
        case text_color_id::white:
        default:
            return SDL_Color{245, 245, 245, 255};
        }
    }

    uint32_t text_engine::decode_utf8_next(const std::string &s, size_t &i)
    {
        const uint8_t b0 = uint8_t(s[i++]);
        if (b0 < 0x80)
            return b0;

        int extra = 0;
        uint32_t cp = 0;
        uint32_t min_cp = 0;

        if ((b0 & 0xE0) == 0xC0)
        {
            extra = 1;
            cp = b0 & 0x1F;
            min_cp = 0x80;
        }
        else if ((b0 & 0xF0) == 0xE0)
        {
            extra = 2;
            cp = b0 & 0x0F;
            min_cp = 0x800;
        }
        else if ((b0 & 0xF8) == 0xF0)
        {
            extra = 3;
            cp = b0 & 0x07;
            min_cp = 0x10000;
        }
        else
        {
            return 0xFFFD;
        }

        for (int k = 0; k < extra; ++k)
        {
            if (i >= s.size() || (uint8_t(s[i]) & 0xC0) != 0x80)
                return 0xFFFD;
            cp = (cp << 6) | (uint8_t(s[i++]) & 0x3F);
        }

        if (cp < min_cp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return 0xFFFD;

        return cp;
    }

    // --- Lifecycle ------------------------------------------------------------

    bool text_engine::init(SDL_Renderer *renderer, const std::string &ttf_path, uint16_t font_size)
    {
        shutdown();
        if (!renderer || ttf_path.empty())
            return false;

        size_t file_size = 0;
        void *raw = SDL_LoadFile(ttf_path.c_str(), &file_size);
        if (!raw || file_size == 0)
        {
            SDL_Log("text_engine: cannot read font '%s': %s", ttf_path.c_str(), SDL_GetError());
            if (raw)
                SDL_free(raw);
            return false;
        }

        const unsigned char *bytes = static_cast<const unsigned char *>(raw);
        m_font_blob.assign(bytes, bytes + file_size);
        SDL_free(raw);

        m_font = std::make_unique<stbtt_fontinfo>();
        const int offset = stbtt_GetFontOffsetForIndex(m_font_blob.data(), 0);
        if (offset < 0 || !stbtt_InitFont(m_font.get(), m_font_blob.data(), offset))
        {
            SDL_Log("text_engine: '%s' is not a valid font", ttf_path.c_str());
            shutdown();
            return false;
        }

        m_ren = renderer;
        m_default_size = clamp_font_size(font_size ? font_size : k_default_font_size);
        return true;
    }

    void text_engine::shutdown()
    {
        for (atlas_page &p : m_pages)
        {
            if (p.tex)
                SDL_DestroyTexture(p.tex);
        }
        m_pages.clear();
        m_glyphs.clear();
        m_sizes.clear();

        m_cells.clear();
        m_blocks.clear();
        m_block_open = false;
        m_visible = 0;
        m_clock_on = false;
        m_layout_dirty = false;
        m_pending_pause_ms = 0;

        m_font.reset();
        m_font_blob.clear();
        m_font_blob.shrink_to_fit();
        m_ren = nullptr;
    }

    // --- Settings -------------------------------------------------------------

    void text_engine::set_font_size(uint16_t size)
    {
        m_default_size = clamp_font_size(size ? size : k_default_font_size);
    }

    void text_engine::set_line_spacing(float multiplier)
    {
        m_line_spacing = std::max(0.5f, multiplier);
        m_layout_dirty = true;
    }

    void text_engine::set_opacity(float opacity)
    {
        m_opacity = std::clamp(opacity, 0.0f, 1.0f);
    }

    void text_engine::set_shadow(bool enabled, int offset_x, int offset_y, uint8_t alpha)
    {
        m_shadow_enabled = enabled;
        m_shadow_off_x = offset_x;
        m_shadow_off_y = offset_y;
        m_shadow_alpha = alpha;
    }

    // --- Font Metrics & GPU Glyph Atlas ---------------------------------------

    const text_engine::size_metrics &text_engine::get_size_metrics(uint16_t size)
    {
        auto it = m_sizes.find(size);
        if (it != m_sizes.end())
            return it->second;

        size_metrics sm;
        sm.scale = stbtt_ScaleForMappingEmToPixels(m_font.get(), float(size));

        int asc = 0;
        int desc = 0;
        int gap = 0;
        stbtt_GetFontVMetrics(m_font.get(), &asc, &desc, &gap);
        sm.ascent = float(asc) * sm.scale;
        sm.descent = float(-desc) * sm.scale;
        sm.gap = float(gap) * sm.scale;
        return m_sizes.emplace(size, sm).first->second;
    }

    bool text_engine::create_atlas_page()
    {
        SDL_Texture *tex = SDL_CreateTexture(m_ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, k_atlas_w, k_atlas_h);
        if (!tex)
        {
            SDL_Log("text_engine: cannot create atlas page: %s", SDL_GetError());
            return false;
        }
        SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);

        const std::vector<unsigned char> zero(size_t(k_atlas_w) * k_atlas_h * 4, 0);
        SDL_UpdateTexture(tex, nullptr, zero.data(), k_atlas_w * 4);

        atlas_page p;
        p.tex = tex;
        m_pages.push_back(p);
        return true;
    }

    bool text_engine::alloc_atlas_rect(int w, int h, int &page, SDL_Rect &out)
    {
        const int pw = w + k_atlas_pad;
        const int ph = h + k_atlas_pad;
        if (pw > k_atlas_w || ph > k_atlas_h)
            return false;

        if (m_pages.empty() && !create_atlas_page())
            return false;

        for (;;)
        {
            atlas_page &p = m_pages.back();
            if (p.pen_x + pw > k_atlas_w)
            {
                p.pen_x = 0;
                p.pen_y += p.row_h;
                p.row_h = 0;
            }
            if (p.pen_y + ph > k_atlas_h)
            {
                if (!create_atlas_page())
                    return false;
                continue;
            }
            out.x = p.pen_x;
            out.y = p.pen_y;
            out.w = w;
            out.h = h;
            page = int(m_pages.size()) - 1;
            p.pen_x += pw;
            p.row_h = std::max(p.row_h, ph);
            return true;
        }
    }

    const text_engine::glyph_info &text_engine::get_glyph(uint16_t size, uint32_t cp)
    {
        const uint64_t key = (uint64_t(size) << 32) | cp;
        auto it = m_glyphs.find(key);
        if (it != m_glyphs.end())
            return it->second;

        const float scale = get_size_metrics(size).scale;
        const stbtt_fontinfo *fi = m_font.get();

        glyph_info g;
        g.index = stbtt_FindGlyphIndex(fi, int(cp));

        int adv = 0;
        int lsb = 0;
        stbtt_GetGlyphHMetrics(fi, g.index, &adv, &lsb);
        g.advance = float(adv) * scale;

        int x0 = 0;
        int y0 = 0;
        int x1 = 0;
        int y1 = 0;
        stbtt_GetGlyphBitmapBox(fi, g.index, scale, scale, &x0, &y0, &x1, &y1);
        const int w = x1 - x0;
        const int h = y1 - y0;

        if (w > 0 && h > 0)
        {
            int page = 0;
            SDL_Rect rect{0, 0, 0, 0};
            if (alloc_atlas_rect(w, h, page, rect))
            {
                std::vector<unsigned char> alpha(size_t(w) * h);
                stbtt_MakeGlyphBitmap(fi, alpha.data(), w, h, w, scale, scale, g.index);

                std::vector<unsigned char> rgba(alpha.size() * 4);
                for (size_t k = 0; k < alpha.size(); ++k)
                {
                    rgba[k * 4 + 0] = 255;
                    rgba[k * 4 + 1] = 255;
                    rgba[k * 4 + 2] = 255;
                    rgba[k * 4 + 3] = alpha[k];
                }
                SDL_UpdateTexture(m_pages[page].tex, &rect, rgba.data(), w * 4);

                g.page = page;
                g.src = rect;
                g.xoff = x0;
                g.yoff = y0;
            }
        }
        return m_glyphs.emplace(key, g).first->second;
    }

    // --- Output & Pauses ------------------------------------------------------

    void text_engine::open_block()
    {
        if (m_block_open)
            return;
        m_blocks.push_back(text_block{m_anchor_x, m_anchor_y, m_wrap_w, m_cells.size()});
        m_block_open = true;
    }

    void text_engine::add_pause(int pause_ms)
    {
        if (pause_ms > 0)
        {
            const uint32_t total = uint32_t(m_pending_pause_ms) + uint32_t(pause_ms);
            m_pending_pause_ms = uint16_t(std::min<uint32_t>(total, 60000u));
        }
    }

    void text_engine::print(const std::string &text, text_color_id color, uint16_t speed_ms, uint16_t font_size)
    {
        print(text, resolve_palette(color), speed_ms, font_size);
    }
    void text_engine::print(const std::string &text, SDL_Color color, uint16_t speed_ms, uint16_t font_size)
    {
        if (!m_font)
            return;
        const uint16_t size = clamp_font_size(font_size ? font_size : m_default_size);
        open_block();
        for (size_t i = 0; i < text.size();)
        {
            uint32_t cp = decode_utf8_next(text, i);
            if (cp == '\t')
                cp = ' ';
            if (cp != '\n' && (cp < 32 || (cp >= 0x7F && cp <= 0x9F)))
                continue;
            char_cell c{};
            c.cp = cp;
            c.color = color;
            c.size = size;
            c.delay = (cp == '\n') ? 0 : uint16_t(speed_ms + m_pending_pause_ms);
            m_pending_pause_ms = 0;
            m_cells.push_back(c);
        }
        m_layout_dirty = true;
        tick(SDL_GetTicks64());
    }
    void text_engine::clear()
    {
        m_cells.clear();
        m_blocks.clear();
        m_block_open = false;
        m_visible = 0;
        m_clock_on = false;
        m_layout_dirty = true;
        m_pending_pause_ms = 0;
    }
    // --- Cursor & Text Box ----------------------------------------------------
    void text_engine::set_cursor(int x, int y)
    {
        m_anchor_x = x;
        m_anchor_y = y;
        if (m_block_open && m_blocks.back().first == m_cells.size())
        {
            m_blocks.back().x = x;
            m_blocks.back().y = y;
        }
        else
        {
            m_block_open = false;
        }
        m_layout_dirty = true;
    }
    void text_engine::set_wrap_width(int max_w)
    {
        m_wrap_w = max_w;
        if (m_block_open)
            m_blocks.back().max_w = max_w;
        m_layout_dirty = true;
    }
    void text_engine::set_box(int x, int y, int max_w)
    {
        set_cursor(x, y);
        set_wrap_width(max_w);
    }
    SDL_Point text_engine::get_cursor()
    {
        ensure_layout();
        SDL_Point p{m_anchor_x, m_anchor_y};
        if (m_block_open)
        {
            p.x = m_end_x;
            p.y = m_end_y;
        }
        return p;
    }
    // --- Layout Engine --------------------------------------------------------
    void text_engine::compute_line_metrics(const size_metrics &sm, float &above, float &below) const
    {
        const float natural = sm.ascent + sm.descent;
        const float lead = (natural + sm.gap) * m_line_spacing - natural;
        above = std::max(0.0f, sm.ascent + lead * 0.5f);
        below = std::max(0.0f, sm.descent + lead * 0.5f);
    }
    void text_engine::ensure_layout()
    {
        if (!m_layout_dirty || !m_font)
            return;
        m_layout_dirty = false;
        m_end_x = m_anchor_x;
        m_end_y = m_anchor_y;
        for (size_t b = 0; b < m_blocks.size(); ++b)
        {
            const size_t first = m_blocks[b].first;
            const size_t last = (b + 1 < m_blocks.size()) ? m_blocks[b + 1].first : m_cells.size();
            layout_block(m_blocks[b], first, last);
        }
    }
    void text_engine::layout_block(const text_block &b, size_t first, size_t last)
    {
        const float max_w = (b.max_w > 0) ? float(b.max_w) : 1.0e9f;
        const stbtt_fontinfo *fi = m_font.get();
        // Pass 1: horizontal positioning and word wrapping
        float pen = 0.0f;
        int line = 0;
        size_t line_start = first;
        size_t word_start = first;
        bool in_word = false;
        int prev_gi = 0;
        uint16_t prev_size = 0;
        for (size_t i = first; i < last; ++i)
        {
            char_cell &c = m_cells[i];
            if (c.cp == '\n')
            {
                c.rx = pen;
                c.line = line;
                ++line;
                pen = 0.0f;
                line_start = word_start = i + 1;
                in_word = false;
                prev_gi = 0;
                continue;
            }
            const glyph_info &g = get_glyph(c.size, c.cp);
            if (prev_gi > 0 && g.index > 0 && prev_size == c.size)
            {
                pen += float(stbtt_GetGlyphKernAdvance(fi, prev_gi, g.index)) * get_size_metrics(c.size).scale;
            }
            if (c.cp == ' ')
            {
                c.rx = pen;
                c.line = line;
                if (i > line_start)
                    pen += g.advance;
                in_word = false;
                word_start = i + 1;
                prev_gi = 0;
                continue;
            }
            if (!in_word)
            {
                in_word = true;
                word_start = i;
            }
            if (i > line_start && pen + g.advance > max_w)
            {
                if (word_start > line_start)
                {
                    ++line;
                    float new_pen = 0.0f;
                    int w_prev_gi = 0;
                    uint16_t w_prev_size = 0;
                    for (size_t k = word_start; k < i; ++k)
                    {
                        const glyph_info &wg = get_glyph(m_cells[k].size, m_cells[k].cp);
                        if (w_prev_gi > 0 && wg.index > 0 && w_prev_size == m_cells[k].size)
                        {
                            new_pen += float(stbtt_GetGlyphKernAdvance(fi, w_prev_gi, wg.index)) * get_size_metrics(m_cells[k].size).scale;
                        }
                        m_cells[k].rx = new_pen;
                        m_cells[k].line = line;
                        new_pen += wg.advance;
                        w_prev_gi = wg.index;
                        w_prev_size = m_cells[k].size;
                    }
                    pen = new_pen;
                    prev_gi = w_prev_gi;
                    prev_size = w_prev_size;
                    line_start = word_start;
                    if (prev_gi > 0 && g.index > 0 && prev_size == c.size)
                    {
                        pen += float(stbtt_GetGlyphKernAdvance(fi, prev_gi, g.index)) * get_size_metrics(c.size).scale;
                    }
                }
                if (i > line_start && pen + g.advance > max_w)
                {
                    ++line;
                    pen = 0.0f;
                    line_start = word_start = i;
                    prev_gi = 0;
                }
            }
            c.rx = pen;
            c.line = line;
            pen += g.advance;
            prev_gi = g.index;
            prev_size = c.size;
        }
        // Pass 2: vertical line heights, baselines, and screen coordinates
        int top = b.y;
        int last_top = b.y;
        for (size_t i = first; i < last;)
        {
            const int ln = m_cells[i].line;
            float above = 0.0f;
            float below = 0.0f;
            size_t j = i;
            for (; j < last && m_cells[j].line == ln; ++j)
            {
                float a = 0.0f;
                float d = 0.0f;
                compute_line_metrics(get_size_metrics(m_cells[j].size), a, d);
                above = std::max(above, a);
                below = std::max(below, d);
            }
            const int baseline = top + int(std::lround(above));
            for (size_t k = i; k < j; ++k)
            {
                m_cells[k].x = b.x + int(std::lround(m_cells[k].rx));
                m_cells[k].y = baseline;
            }
            last_top = top;
            top += std::max(1, int(std::lround(above + below)));
            i = j;
        }
        m_end_x = b.x + int(std::lround(pen));
        m_end_y = (last > first && m_cells[last - 1].cp == '\n') ? top : last_top;
    }
    // --- Frame Loop & Typewriter Control --------------------------------------
    void text_engine::tick(uint64_t now)
    {
        if (m_visible >= m_cells.size())
        {
            m_clock_on = false;
            return;
        }
        if (!m_clock_on)
        {
            m_last_tick = now;
            m_clock_on = true;
        }
        while (m_visible < m_cells.size())
        {
            const uint16_t d = m_cells[m_visible].delay;
            if (d != 0)
            {
                if (now - m_last_tick < d)
                    break;
                m_last_tick += d;
            }
            ++m_visible;
        }
        if (m_visible >= m_cells.size())
            m_clock_on = false;
    }
    void text_engine::update()
    {
        tick(SDL_GetTicks64());
    }
    void text_engine::render()
    {
        if (!m_font || m_visible == 0 || m_opacity <= 0.0f)
            return;
        ensure_layout();
        const size_t n = std::min(m_visible, m_cells.size());
        // Pass 1: Drop shadow (for crisp legibility over bright backgrounds)
        if (m_shadow_enabled)
        {
            const Uint8 sh_alpha = Uint8(std::lround(float(m_shadow_alpha) * m_opacity));
            if (sh_alpha > 0)
            {
                for (size_t i = 0; i < n; ++i)
                {
                    const char_cell &c = m_cells[i];
                    if (c.cp == '\n' || c.cp == ' ')
                        continue;
                    const glyph_info &g = get_glyph(c.size, c.cp);
                    if (g.page < 0)
                        continue;
                    SDL_Texture *tex = m_pages[g.page].tex;
                    SDL_SetTextureColorMod(tex, 10, 10, 18);
                    SDL_SetTextureAlphaMod(tex, sh_alpha);
                    const SDL_Rect dst{
                        c.x + g.xoff + m_shadow_off_x,
                        c.y + g.yoff + m_shadow_off_y,
                        g.src.w,
                        g.src.h};
                    SDL_RenderCopy(m_ren, tex, &g.src, &dst);
                }
            }
        }
        // Pass 2: Main colored glyphs
        SDL_Texture *bound = nullptr;
        SDL_Color bound_color{0, 0, 0, 0};
        for (size_t i = 0; i < n; ++i)
        {
            const char_cell &c = m_cells[i];
            if (c.cp == '\n' || c.cp == ' ')
                continue;
            const glyph_info &g = get_glyph(c.size, c.cp);
            if (g.page < 0)
                continue;
            const Uint8 final_alpha = Uint8(std::lround(float(c.color.a) * m_opacity));
            if (final_alpha == 0)
                continue;
            SDL_Texture *tex = m_pages[g.page].tex;
            if (tex != bound || !is_same_color(c.color, bound_color))
            {
                SDL_SetTextureColorMod(tex, c.color.r, c.color.g, c.color.b);
                bound = tex;
                bound_color = c.color;
            }
            SDL_SetTextureAlphaMod(tex, final_alpha);
            const SDL_Rect dst{c.x + g.xoff, c.y + g.yoff, g.src.w, g.src.h};
            SDL_RenderCopy(m_ren, tex, &g.src, &dst);
        }
    }
    void text_engine::skip()
    {
        m_visible = m_cells.size();
        m_clock_on = false;
    }
    bool text_engine::is_finished() const
    {
        return m_visible >= m_cells.size();
    }
    bool text_engine::next()
    {
        if (!is_finished())
        {
            skip();
            return false;
        }
        return true;
    }
} // namespace umi::graphics
