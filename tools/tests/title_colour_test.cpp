// With arguments (wall.rgba w h logo.rgba w h) it prints the colours for one title; without, it checks made-up pictures.
#include "title_colour.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

using Px = std::vector<unsigned char>;
static int failed = 0;
static void check(bool ok, const char *what)
{
    if (!ok)
        ++failed, std::printf("FAILED: %s\n", what);
}
static Px plain(int w, int h, unsigned rgb, unsigned lower = 0, float from = 1.0f)
{
    Px p;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
            const unsigned c = static_cast<float>(y) < static_cast<float>(h) * from ? rgb : lower;
            p.insert(p.end(), {static_cast<unsigned char>(c >> 16), static_cast<unsigned char>(c >> 8), static_cast<unsigned char>(c), 255});
        }
    return p;
}
static unsigned hex(const hui::gfx::Color &c)
{
    const auto b = [](float v) { return static_cast<unsigned>(v * 255.0f + 0.5f); };
    return b(c.r) << 16 | b(c.g) << 8 | b(c.b);
}
static Px load(const char *path)
{
    std::ifstream f(path, std::ios::binary);
    return Px(std::istreambuf_iterator<char>(f), {});
}

int main(int argc, char **argv)
{
    if (argc == 7)
    {
        const sx::Palette p = sx::pick_palette(load(argv[1]), std::atoi(argv[2]), std::atoi(argv[3]), load(argv[4]), std::atoi(argv[5]), std::atoi(argv[6]));
        std::printf("#%06x #%06x #%06x #%06x #%06x\n", hex(p.fill), hex(p.row), hex(p.light), hex(p.ring), hex(p.deep));
        return 0;
    }
    const Px none, pink = plain(20, 10, 0xff10a0), orange = plain(20, 10, 0xff9a20), black = plain(20, 10, 0x101010);
    const auto pick = [](const Px &wall, const Px &logo) { return sx::pick_palette(wall, 64, 36, logo, logo.empty() ? 0 : 20, logo.empty() ? 0 : 10); };
    sx::Palette p = pick(plain(64, 36, 0x20a0f0, 0xf080c0, 0.55f), pink);
    check(p.fill.r > p.fill.b && p.fill.r > p.fill.g, "a pink logo wins over a blue sky when the picture has pink too");
    p = pick(plain(64, 36, 0x5fa39c), orange);
    check(p.fill.g > p.fill.r, "a teal picture stays teal under an orange logo");
    p = pick(plain(64, 36, 0x808284), plain(20, 10, 0x30d020));
    check(p.fill.g > p.fill.r && p.fill.g > p.fill.b, "a grey picture takes the colour of its logo");
    p = pick(plain(64, 36, 0xe8d820), none);
    check(p.ink.r < 0.2f && p.fill.r > 0.7f && p.fill.r > p.fill.g, "yellow stays light, leans to gold and has dark text");
    const unsigned grey = hex(sx::Palette{}.fill);
    check(hex(pick(plain(64, 36, 0x707070), black).fill) == grey, "no colour: grey");
    check(hex(pick(plain(64, 36, 0x000000), none).fill) == grey, "a black picture: grey");
    check(hex(sx::pick_palette(none, 0, 0, none, 0, 0).fill) == grey, "no picture at all: grey");
    std::puts(failed ? "title colour: FAILED" : "title colour: all checks passed");
    return failed ? 1 : 0;
}
