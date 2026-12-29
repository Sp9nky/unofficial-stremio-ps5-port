// What is drawn over the video: the controls, the paused and buffering
// states, subtitles and the menus. The picture itself is the player's.

#pragma once

#include "chrome.hpp"
#include "content.hpp"

namespace sx
{

class PlayerUi
{
  public:
    explicit PlayerUi(const Env &env) : env_(env)
    {
    }

    PlayerState state; // the app keeps this up to date

    void snap();       // jump every animation to where the state wants it
    void update(float dt);
    void draw(hui::gfx::DrawList &list) const;

  private:
    void draw_controls(hui::gfx::DrawList &list, float amount) const;
    void draw_button(hui::gfx::DrawList &list, int button) const;
    void draw_scrub(hui::gfx::DrawList &list) const;
    void draw_menu(hui::gfx::DrawList &list, float amount) const;
    void draw_buffering(hui::gfx::DrawList &list, float amount) const;
    void draw_subtitle(hui::gfx::DrawList &list) const;
    void draw_name(hui::gfx::DrawList &list) const;
    // The title's dark, for what lies over the film, and a step lighter for the buttons on it.
    hui::gfx::Color shade(float alpha) const;
    hui::gfx::Color raised(float alpha) const;
    float skip_width() const;
    void draw_offer_cross(hui::gfx::DrawList &list, float x, float cy, float size) const;
    void draw_skip_intro(hui::gfx::DrawList &list, float amount) const;
    void draw_next_episode(hui::gfx::DrawList &list, float amount) const;

    const Env &env_;
    hui::tween::Spring controls_;
    hui::tween::Spring menu_;
    hui::tween::Spring menu_scroll_; // the first track shown, in rows
    hui::tween::Spring focus_; // the button under the cursor swells into place
    int focus_button_ = -1;
    int menu_tab_ = -1;              // the tab menu_scroll_ belongs to
    hui::tween::Spring paused_;
    hui::tween::Spring buffering_;
    int buffered_percent_ = 0;
    Palette palette_; // follows state.palette
    hui::tween::Spring skip_, next_; // the two offers, sliding in at the bottom right
    float clock_ = 0.0f;
};

// Text with a dark outline, for subtitles over any picture.
void draw_outlined_text(hui::gfx::DrawList &list, const hui::ui::FontRef &font, const std::string &value, float x,
                        float baseline, float size, hui::gfx::Color colour, hui::gfx::Align align);

} // namespace sx
