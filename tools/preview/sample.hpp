// Invented sample content for the UI previews. None of it is real.

#pragma once

#include "content.hpp"
#include "gfx/renderer.hpp"

#include <string>

namespace sx::preview
{

// Decodes a PNG and uploads it. Returns 0 on failure.
std::uint32_t load_texture(hui::gfx::Renderer &renderer, const std::string &path, int *w = nullptr,
                           int *h = nullptr);

// Each uploads the generated artwork (make_sample_art.py) as needed.
bool load_board(hui::gfx::Renderer &renderer, const std::string &art_dir, BoardContent *out);
bool load_discover(hui::gfx::Renderer &renderer, const std::string &art_dir, DiscoverContent *out);
bool load_library(hui::gfx::Renderer &renderer, const std::string &art_dir, LibraryContent *out);
bool load_detail(hui::gfx::Renderer &renderer, const std::string &art_dir, DetailContent *series, DetailContent *movie);
bool load_search(hui::gfx::Renderer &renderer, const std::string &art_dir, SearchContent *found, SearchContent *none);
// A backdrop used as a stand-in for a video frame.
// "Salt and Static" the way the app shows a title: its logo and the colours picked from its artwork.
struct Look
{
    std::uint32_t logo = 0, blur = 0;
    hui::gfx::Rect logo_uv{};
    Palette palette;
};
Look load_look(hui::gfx::Renderer &renderer, const std::string &art_dir);
std::uint32_t load_frame(hui::gfx::Renderer &renderer, const std::string &art_dir, int index);
PlayerState sample_player();
std::uint32_t load_poster(hui::gfx::Renderer &renderer, const std::string &art_dir, int index);
LaunchState sample_launch(std::uint32_t backdrop, std::uint32_t poster);
void load_addons(AddonsContent *out);
void load_settings(SettingsContent *out);

} // namespace sx::preview
