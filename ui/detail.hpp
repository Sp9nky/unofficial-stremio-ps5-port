// A title's page: its artwork behind, its details on the left, and on the
// right the episodes (series) or the streams to pick from.

#pragma once

#include "cards.hpp"
#include "content.hpp"
#include "core/input.hpp"
#include "gfx/backdrop_spec.hpp"

namespace sx
{

class Detail
{
  public:
    enum class Mode
    {
        episodes,
        streams,
    };

    explicit Detail(const Env &env) : env_(env)
    {
    }

    void set_content(const DetailContent *content);
    // The content changed in place (details, episodes or streams arrived).
    void refresh();
    int episode_index() const
    {
        return episode_;
    }
    int stream_index() const
    {
        return stream_;
    }
    // A picker over the streams has the cursor (0 the addon, 1 the resolution; -1 the list has it), and is open.
    int picker() const
    {
        return picker_;
    }
    bool menu_open() const
    {
        return menu_open_;
    }
    int menu_row() const
    {
        return menu_open_ ? menu_row_ : -1;
    }
    // What was chosen in a picker since the last call: false when nothing was.
    bool take_choice(int *picker, int *option);
    void enter();
    void update(const hui::InputFrame &input, float dt);
    void draw(hui::gfx::DrawList &list, hui::gfx::BackdropSpec &backdrop) const;

    Mode mode() const
    {
        return mode_;
    }
    void set_mode(Mode mode);

  private:
    hui::gfx::Rect episode_rect(int index, bool final_position) const;
    hui::gfx::Rect stream_rect(int index, bool final_position) const;
    hui::gfx::Rect focus_rect(bool final_position) const;
    const StreamFilter &filter(int picker) const;
    void move_menu(int row);
    void open_menu(int picker);
    void close_menu();
    void update_streams(const hui::InputFrame &input);
    // The colours on screen: they ease to the title's own when its artwork is here.
    Palette palette_;
    hui::gfx::Color tint(float alpha) const;
    void draw_info(hui::gfx::DrawList &list) const;
    void draw_episodes(hui::gfx::DrawList &list) const;
    void draw_streams(hui::gfx::DrawList &list) const;
    void draw_source(hui::gfx::DrawList &list, const Stream &s, float right, float cy) const;
    void draw_pickers(hui::gfx::DrawList &list) const;
    void draw_menu(hui::gfx::DrawList &list) const;
    void draw_hints_row(hui::gfx::DrawList &list) const;

    const Env &env_;
    const DetailContent *content_ = nullptr;
    Mode mode_ = Mode::streams;
    int streams_serial_ = 0;
    bool streams_wanted_ = false; // the user asked for an episode's streams
    int hint_serial_ = 0;
    int episode_ = 0;
    int stream_ = 0;
    int picker_ = -1;
    bool menu_open_ = false;
    int menu_row_ = 0;
    std::string menu_name_; // what the menu's cursor is on: rows move when another addon answers
    int chosen_ = -1;
    int chosen_picker_ = 0;
    bool from_list_ = false; // the menu was opened with its button: closing it goes back to the streams
    hui::ui::Scroller menu_scroll_;
    hui::ui::Scroller episode_scroll_;
    hui::ui::Scroller stream_scroll_;
    hui::ui::SpringRect ring_;
    hui::tween::Timer swap_; // the panel's content changing
    float age_ = 0.0f;
    float clock_ = 0.0f;
};

} // namespace sx
