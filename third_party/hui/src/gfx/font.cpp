// ps5-homebrew-ui - Baked SDF font: loading, measuring and glyph layout.
// Copyright (C) 2026 BlackBearReloaded
// SPDX-License-Identifier: GPL-3.0-or-later

#include "gfx/font.hpp"

// MODIFIED for Stremio for PS5: Thai mark positioning tables (baked GPOS
// anchors + HarfBuzz measurements).
#include "../../../ui/thai_anchors.hpp"

#include <algorithm>
#include <cstring>

namespace hui::gfx
{

namespace ff = font_format;
namespace ta = ::thai_anchors;

std::uint32_t next_codepoint(std::string_view text, std::size_t *index)
{
    const auto byte = [&](std::size_t at) { return static_cast<unsigned char>(text[at]); };
    const std::size_t i = *index;
    const unsigned char lead = byte(i);
    int length = 1;
    std::uint32_t value = lead;
    if (lead >= 0xf0 && lead < 0xf8)
    {
        length = 4;
        value = lead & 0x07u;
    }
    else if (lead >= 0xe0)
    {
        length = 3;
        value = lead & 0x0fu;
    }
    else if (lead >= 0xc0)
    {
        length = 2;
        value = lead & 0x1fu;
    }
    else if (lead >= 0x80)
    {
        *index = i + 1;
        return 0xfffd;
    }
    if (i + static_cast<std::size_t>(length) > text.size())
    {
        *index = text.size();
        return 0xfffd;
    }
    for (int k = 1; k < length; ++k)
    {
        const unsigned char continuation = byte(i + static_cast<std::size_t>(k));
        if ((continuation & 0xc0u) != 0x80u)
        {
            *index = i + 1;
            return 0xfffd;
        }
        value = (value << 6) | (continuation & 0x3fu);
    }
    *index = i + static_cast<std::size_t>(length);
    return value;
}

bool Font::load(std::string_view data)
{
    error_.clear();
    if (data.size() < sizeof(ff::Header))
    {
        error_ = "font too small";
        return false;
    }
    std::memcpy(&header_, data.data(), sizeof(header_));
    if (header_.magic != ff::kMagic || header_.version != ff::kVersion ||
        header_.pixel_size <= 0.0f)
    {
        error_ = "not a huifont v1";
        return false;
    }
    const std::size_t glyph_bytes =
        static_cast<std::size_t>(header_.glyph_count) * sizeof(ff::Glyph);
    const std::size_t kern_bytes = static_cast<std::size_t>(header_.kern_count) * sizeof(ff::Kern);
    const std::size_t atlas_bytes = static_cast<std::size_t>(header_.atlas_width) *
                                    static_cast<std::size_t>(header_.atlas_height);
    if (data.size() != sizeof(ff::Header) + glyph_bytes + kern_bytes + atlas_bytes)
    {
        error_ = "font size mismatch";
        return false;
    }
    const char *cursor = data.data() + sizeof(ff::Header);
    // A font may have no glyphs or (monospaced faces) no kerning pairs.
    glyphs_.resize(header_.glyph_count);
    if (glyph_bytes != 0)
        std::memcpy(glyphs_.data(), cursor, glyph_bytes);
    cursor += glyph_bytes;
    kerns_.resize(header_.kern_count);
    if (kern_bytes != 0)
        std::memcpy(kerns_.data(), cursor, kern_bytes);
    cursor += kern_bytes;
    atlas_.assign(reinterpret_cast<const std::uint8_t *>(cursor),
                  reinterpret_cast<const std::uint8_t *>(cursor) + atlas_bytes);
    for (const ff::Glyph &glyph : glyphs_)
    {
        if (glyph.x + glyph.w > header_.atlas_width || glyph.y + glyph.h > header_.atlas_height)
        {
            error_ = "glyph outside atlas";
            return false;
        }
    }
    return true;
}

const ff::Glyph *Font::find(std::uint32_t codepoint) const
{
    const auto search = [&]() -> const ff::Glyph * {
        const auto it =
            std::lower_bound(glyphs_.begin(), glyphs_.end(), codepoint,
                             [](const ff::Glyph &g, std::uint32_t c) { return g.codepoint < c; });
        return it != glyphs_.end() && it->codepoint == codepoint ? &*it : nullptr;
    };
    if (const ff::Glyph *found = search())
        return found;
    // MODIFIED for Stremio for PS5: draw the glyph now.
    return source_ != nullptr && add_glyph(codepoint) ? search() : nullptr;
}

void Font::init_dynamic(GlyphSource *source, float pixel_size, float sdf_range, float ascent, float descent,
                        float line_gap, int atlas_size)
{
    source_ = source;
    header_ = {};
    header_.magic = ff::kMagic;
    header_.version = ff::kVersion;
    header_.atlas_width = static_cast<std::uint16_t>(atlas_size);
    header_.atlas_height = static_cast<std::uint16_t>(atlas_size);
    header_.pixel_size = pixel_size;
    header_.sdf_range = sdf_range;
    header_.ascent = ascent;
    header_.descent = descent;
    header_.line_gap = line_gap;
    glyphs_.clear();
    kerns_.clear();
    atlas_.assign(static_cast<std::size_t>(atlas_size) * static_cast<std::size_t>(atlas_size), 0);
    missing_.clear();
    pen_x_ = pen_y_ = 1;
    shelf_ = 0;
    dirty_first_ = dirty_last_ = -1;
}

bool Font::add_glyph(std::uint32_t codepoint) const
{
    if (missing_.count(codepoint) != 0)
        return false;
    GlyphBitmap bitmap;
    if (!source_->glyph(codepoint, bitmap))
    {
        missing_.insert(codepoint);
        return false;
    }
    ff::Glyph record{};
    record.codepoint = codepoint;
    record.offset_x = bitmap.offset_x;
    record.offset_y = bitmap.offset_y;
    record.advance = bitmap.advance;
    if (bitmap.w > 0 && bitmap.h > 0)
    {
        const int width = header_.atlas_width;
        const int height = header_.atlas_height;
        // Shelf packing, one pixel of space around each glyph.
        if (pen_x_ + bitmap.w + 1 > width)
        {
            pen_x_ = 1;
            pen_y_ += shelf_ + 1;
            shelf_ = 0;
        }
        if (pen_y_ + bitmap.h + 1 > height)
        {
            // MODIFIED for Stremio for PS5: the atlas is full (a long Japanese film uses thousands of kanji):
            // start it over; what is on screen is drawn again, glyph by glyph, on the next frames.
            glyphs_.clear();
            pen_x_ = pen_y_ = 1;
            shelf_ = 0;
            dirty_first_ = dirty_last_ = -1;
            if (bitmap.h + 2 > height || bitmap.w + 2 > width)
            {
                missing_.insert(codepoint);
                return false;
            }
        }
        for (int row = 0; row < bitmap.h; ++row)
            std::memcpy(&atlas_[static_cast<std::size_t>((pen_y_ + row) * width + pen_x_)],
                        bitmap.pixels.data() + static_cast<std::size_t>(row * bitmap.w),
                        static_cast<std::size_t>(bitmap.w));
        record.x = static_cast<std::uint16_t>(pen_x_);
        record.y = static_cast<std::uint16_t>(pen_y_);
        record.w = static_cast<std::uint16_t>(bitmap.w);
        record.h = static_cast<std::uint16_t>(bitmap.h);
        dirty_first_ = dirty_first_ < 0 ? pen_y_ : std::min(dirty_first_, pen_y_);
        dirty_last_ = std::max(dirty_last_, pen_y_ + bitmap.h - 1);
        pen_x_ += bitmap.w + 1;
        shelf_ = std::max(shelf_, bitmap.h);
    }
    const auto at = std::lower_bound(glyphs_.begin(), glyphs_.end(), codepoint,
                                     [](const ff::Glyph &g, std::uint32_t c) { return g.codepoint < c; });
    glyphs_.insert(at, record);
    return true;
}

namespace
{

// MODIFIED for Stremio for PS5: Thai anchor table lookups (linear; tiny).
const ta::ThaiMarkPos *thai_find_mark(const ta::ThaiAnchorSet *s, std::uint32_t cp)
{
    for (int i = 0; i < s->n_marks; ++i)
        if (s->marks[i].cp == cp)
            return &s->marks[i];
    return nullptr;
}
const ta::ThaiBasePos *thai_find_base(const ta::ThaiAnchorSet *s, std::uint32_t cp)
{
    for (int i = 0; i < s->n_bases; ++i)
        if (s->bases[i].cp == cp)
            return &s->bases[i];
    return nullptr;
}
const ta::ThaiStacked *thai_find_stacked(const ta::ThaiAnchorSet *s, std::uint32_t vowel, std::uint32_t tone,
                                         bool narrow_vowel)
{
    for (int i = 0; i < s->n_stacked; ++i)
    {
        const ta::ThaiStacked &st = s->stacked[i];
        if (st.vowel_cp == vowel && st.tone_cp == tone && (st.narrow_vowel != 0) == narrow_vowel)
            return &st;
    }
    return nullptr;
}
const ta::ThaiNarrowMark *thai_find_narrow(const ta::ThaiAnchorSet *s, std::uint32_t base, std::uint32_t cp)
{
    if (std::find(std::begin(ta::kNarrowBases), std::end(ta::kNarrowBases), base) == std::end(ta::kNarrowBases))
        return nullptr;
    for (int i = 0; i < s->n_narrow; ++i)
        if (s->narrow[i].cp == cp)
            return &s->narrow[i];
    return nullptr;
}

// A few letters change their own shape for the mark that follows.
const ta::ThaiForm *thai_find_form(const ta::ThaiAnchorSet *s, std::uint32_t base, std::uint32_t mark)
{
    for (int i = 0; i < s->n_forms; ++i)
        if (s->forms[i].base_cp == base && s->forms[i].mark_cp == mark)
            return &s->forms[i];
    return nullptr;
}

// Sara am (U+0E33) is a circle on the letter and a vowel after it. A tone typed between them goes on the circle, so the
// two parts are written out: tone, am -> circle, tone, aa. It is as wide as before.
std::string thai_split_am(std::string_view text)
{
    constexpr std::string_view kAm = "\xE0\xB8\xB3", kCircle = "\xE0\xB9\x8D", kAa = "\xE0\xB8\xB2";
    std::string out;
    std::size_t at = 0;
    for (std::size_t am; (am = text.find(kAm, at)) != std::string_view::npos; at = am + 3)
    {
        const bool tone = am >= at + 3 && text.substr(am - 3, 2) == "\xE0\xB9" && text[am - 1] >= '\x88' && text[am - 1] <= '\x8B';
        const std::size_t mark = tone ? am - 3 : am;
        out.append(text.substr(at, mark - at)).append(kCircle).append(text.substr(mark, am - mark)).append(kAa);
    }
    return out.append(text.substr(at));
}

} // namespace

bool Font::take_dirty(int *first_row, int *last_row) const
{
    if (dirty_first_ < 0)
        return false;
    *first_row = dirty_first_;
    *last_row = dirty_last_;
    dirty_first_ = dirty_last_ = -1;
    return true;
}

float Font::kern(std::uint32_t first, std::uint32_t second) const
{
    const auto it = std::lower_bound(
        kerns_.begin(), kerns_.end(), std::make_pair(first, second),
        [](const ff::Kern &k, const std::pair<std::uint32_t, std::uint32_t> &key)
        { return k.first != key.first ? k.first < key.first : k.second < key.second; });
    return it != kerns_.end() && it->first == first && it->second == second ? it->amount : 0.0f;
}

std::string Font::fit(std::string_view text, float size, float max_width, float tracking) const
{
    if (measure(text, size, tracking) <= max_width)
        return std::string(text);
    constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
    const std::string_view mark = has_glyph(0x2026) ? kEllipsis : std::string_view("...");
    std::string best;
    for (std::size_t index = 0; index < text.size();)
    {
        const std::size_t start = index;
        next_codepoint(text, &index);
        std::string candidate(text.substr(0, start));
        while (!candidate.empty() && candidate.back() == ' ')
            candidate.pop_back();
        candidate.append(mark);
        if (measure(candidate, size, tracking) > max_width)
            break;
        best = std::move(candidate);
    }
    return best;
}

float Font::measure(std::string_view text, float size, float tracking) const
{
    if (transform_ != nullptr)
    {
        const std::string shaped = transform_(text);
        return measure_raw(shaped, size, tracking);
    }
    return measure_raw(text, size, tracking);
}

float Font::measure_raw(std::string_view text, float size, float tracking) const
{
    const float scale = size / header_.pixel_size;
    float width = 0.0f;
    std::uint32_t previous = 0;
    int glyphs = 0;
    for (std::size_t index = 0; index < text.size();)
    {
        std::uint32_t codepoint = next_codepoint(text, &index);
        const ff::Glyph *glyph = find(codepoint);
        if (glyph == nullptr)
        {
            codepoint = '?';
            glyph = find(codepoint);
            if (glyph == nullptr)
                continue;
        }
        if (previous != 0)
            width += kern(previous, codepoint) * scale;
        width += glyph->advance * scale;
        previous = codepoint;
        ++glyphs;
    }
    return glyphs > 1 ? width + tracking * static_cast<float>(glyphs - 1) : width;
}

float Font::layout(std::string_view text, float x, float y, float size, Align align,
                   std::vector<GlyphQuad> &quads, float tracking) const
{
    // MODIFIED for Stremio for PS5: reorder right-to-left text first.
    std::string shaped;
    if (transform_ != nullptr)
    {
        shaped = transform_(text);
        text = shaped;
    }
    if (thai_anchors_ != nullptr && text.find("\xE0\xB8\xB3") != std::string_view::npos)
        text = shaped = thai_split_am(text);
    const float scale = size / header_.pixel_size;
    const float width = measure_raw(text, size, tracking);
    float pen = x;
    if (align == Align::center)
        pen -= width * 0.5f;
    else if (align == Align::right)
        pen -= width;
    const float inverse_w = 1.0f / static_cast<float>(header_.atlas_width);
    const float inverse_h = 1.0f / static_cast<float>(header_.atlas_height);
    std::uint32_t previous = 0;
    // MODIFIED for Stremio for PS5: Thai marks sit on and under the letter before them, two high at times. The places are
    // the font's own (ui/thai_anchors.hpp), and so are the small and narrow forms a mark takes there.
    const float unit = size * thai_scale_ / 1000.0f;
    struct
    {
        std::uint32_t base = 0, mark = 0; // the letter, and the mark last put on it
        float base_pen = 0.0f, x = 0.0f, y = 0.0f;
        bool narrow = false;
    } thai;
    for (std::size_t index = 0; index < text.size();)
    {
        std::uint32_t codepoint = next_codepoint(text, &index);
        const ff::Glyph *glyph = find(codepoint);
        if (glyph == nullptr)
        {
            codepoint = '?';
            glyph = find(codepoint);
            if (glyph == nullptr)
                continue;
        }
        if (previous != 0)
            pen += kern(previous, codepoint) * scale;
        const float advance = glyph->advance * scale;
        float at_x = pen, at_y = y;
        if (thai_anchors_ != nullptr && thai.base != 0)
        {
            const ta::ThaiStacked *on_mark = thai_find_stacked(thai_anchors_, thai.mark, codepoint, thai.narrow);
            const ta::ThaiNarrowMark *narrow = thai_find_narrow(thai_anchors_, thai.base, codepoint);
            const ta::ThaiMarkPos *mark = thai_find_mark(thai_anchors_, codepoint);
            const ta::ThaiBasePos *base = thai_find_base(thai_anchors_, thai.base);
            const ta::ThaiForm *joined = thai_find_form(thai_anchors_, thai.base, codepoint);
            int form = 0;
            if (on_mark != nullptr)
            {
                at_x = thai.x + static_cast<float>(on_mark->dx) * unit;
                at_y = thai.y + static_cast<float>(on_mark->dy) * unit;
                form = on_mark->small_glyph;
            }
            else if (joined != nullptr)
            {
                at_x = thai.base_pen + static_cast<float>(joined->x) * unit;
                at_y = y + static_cast<float>(joined->y) * unit;
                form = joined->mark_glyph;
            }
            else if (base != nullptr && narrow != nullptr)
            {
                at_x = thai.base_pen + static_cast<float>(base->x[narrow->cls] - narrow->ax) * unit;
                at_y = y - static_cast<float>(base->y[narrow->cls] - narrow->ay) * unit;
                form = narrow->glyph;
            }
            else if (base != nullptr && mark != nullptr)
            {
                at_x = thai.base_pen + static_cast<float>(base->x[mark->cls] - mark->ax) * unit;
                at_y = y - static_cast<float>(base->y[mark->cls] - mark->ay) * unit;
            }
            if (mark != nullptr)
            {
                thai.mark = codepoint;
                thai.x = at_x;
                thai.y = at_y;
                thai.narrow = on_mark == nullptr && narrow != nullptr;
            }
            if (form != 0)
                if (const ff::Glyph *other = find(kThaiGlyph + static_cast<std::uint32_t>(form)))
                    glyph = other;
        }
        if (thai_anchors_ != nullptr && thai_find_mark(thai_anchors_, codepoint) == nullptr)
        {
            thai = {};
            if (thai_find_base(thai_anchors_, codepoint) != nullptr)
            {
                thai.base = codepoint;
                thai.base_pen = pen;
                std::size_t ahead = index;
                const ta::ThaiForm *joined = nullptr;
                for (int marks = 0; marks < 2 && joined == nullptr && ahead < text.size(); ++marks) // one under it, one over it
                    joined = thai_find_form(thai_anchors_, codepoint, next_codepoint(text, &ahead));
                if (joined != nullptr)
                    if (const ff::Glyph *other = find(kThaiGlyph + static_cast<std::uint32_t>(joined->base_glyph)))
                        glyph = other;
            }
        }
        if (glyph->w > 0 && glyph->h > 0)
        {
            GlyphQuad quad;
            quad.x0 = at_x + glyph->offset_x * scale;
            quad.y0 = at_y + glyph->offset_y * scale;
            quad.x1 = quad.x0 + static_cast<float>(glyph->w) * scale;
            quad.y1 = quad.y0 + static_cast<float>(glyph->h) * scale;
            quad.u0 = static_cast<float>(glyph->x) * inverse_w;
            quad.v0 = static_cast<float>(glyph->y) * inverse_h;
            quad.u1 = static_cast<float>(glyph->x + glyph->w) * inverse_w;
            quad.v1 = static_cast<float>(glyph->y + glyph->h) * inverse_h;
            quads.push_back(quad);
        }
        pen += advance + tracking;
        previous = codepoint;
    }
    return width;
}

std::vector<std::string> Font::wrap(std::string_view text, float size, float max_width) const
{
    std::vector<std::string> lines;
    std::string line;
    std::size_t index = 0;
    while (index <= text.size())
    {
        const std::size_t newline = text.find('\n', index);
        const std::string_view paragraph = text.substr(
            index, newline == std::string_view::npos ? std::string_view::npos : newline - index);
        std::size_t word_start = 0;
        line.clear();
        while (word_start <= paragraph.size())
        {
            std::size_t word_end = paragraph.find(' ', word_start);
            if (word_end == std::string_view::npos)
                word_end = paragraph.size();
            const std::string_view word = paragraph.substr(word_start, word_end - word_start);
            const std::string candidate =
                line.empty() ? std::string(word) : line + " " + std::string(word);
            if (!line.empty() && measure(candidate, size) > max_width)
            {
                lines.push_back(line);
                line.assign(word);
            }
            else
            {
                line = candidate;
            }
            word_start = word_end + 1;
        }
        lines.push_back(line);
        if (newline == std::string_view::npos)
            break;
        index = newline + 1;
    }
    return lines;
}

} // namespace hui::gfx
