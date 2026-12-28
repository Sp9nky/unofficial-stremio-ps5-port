// Thai marks against thai_expected.txt, where HarfBuzz puts them (tools/make_thai_table.py). thai_test <fonts> <expected>
#include "dynamic_font.hpp"
#include "thai_anchors.hpp"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

int main(int, char **argv)
{
    constexpr float kPx = 56.0f, kPad = 8.0f, kScale = 1.08f;
    int failed = 0, seen = 0;
    float worst = 0.0f;
    sx::TtfChain chains[2];
    hui::gfx::Font fonts[2];
    for (int i = 0; i < 2; ++i)
    {
        const std::string weight = i ? "Bold" : "Regular";
        if (!chains[i].load(argv[1], {{"NotoSans-" + weight + ".ttf"}, {"NotoSansThai-" + weight + ".ttf", kScale}}))
            return 2;
        // A small atlas: it fills up and starts over many times, and the marks have to come back each time.
        fonts[i].init_dynamic(&chains[i], kPx, kPad, 50.0f, 14.0f, 0.0f, 512);
        fonts[i].set_thai_anchors(i ? &thai_anchors::kBold : &thai_anchors::kRegular, kScale);
    }
    std::ifstream file(argv[2]);
    for (std::string line; std::getline(file, line);)
    {
        std::istringstream in(line);
        std::string weight, cluster;
        in >> weight >> cluster;
        std::vector<float> want;
        for (float v; in >> v;)
            want.push_back(v * kPx * kScale / 1000.0f);
        std::vector<hui::gfx::GlyphQuad> quads;
        const hui::gfx::Font &font = fonts[weight == "B"];
        const float width = font.layout(cluster, 0.0f, 0.0f, kPx, hui::gfx::Align::left, quads);
        float off = quads.size() * 4 == want.size() ? 0.0f : 999.0f;
        for (std::size_t i = 0; i < quads.size() && off < 999.0f; ++i)
        {
            const float got[4] = {quads[i].x0 + kPad, quads[i].y0 + kPad, quads[i].x1 - kPad, quads[i].y1 - kPad};
            for (int k = 0; k < 4; ++k)
                off = std::max(off, std::fabs(got[k] - want[i * 4 + static_cast<std::size_t>(k)]));
        }
        if (std::fabs(width - font.measure(cluster, kPx)) > 0.01f)
            off = 999.0f;
        // Glyphs are cut to whole pixels, at both sides: up to two of these pixels (a 28th of the letter's height) are rounding.
        if (off > 2.1f && ++failed <= 12)
            std::printf("FAILED: %s %s is off by %.1f px\n", weight.c_str(), cluster.c_str(), off);
        worst = off < 999.0f ? std::max(worst, off) : worst;
        ++seen;
    }
    std::printf("thai: %d clusters, the worst %.2f px off, %s\n", seen, worst, failed || seen < 100 ? "FAILED" : "all checks passed");
    return failed || seen < 100;
}
