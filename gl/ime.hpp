// The console's own keyboard, which takes the controller while it is up. Two kinds: the dialog (libSceImeDialog) has a
// text box of its own and hands over the text when it closes; the live one (libSceIme) has none and says at every letter
// what has been typed, for a screen that shows it itself.

#pragma once

#include <string>

namespace sx
{

class Ime
{
  public:
    enum class State
    {
        idle,      // no dialog
        open,      // the dialog is up
        done,      // the user finished: text is set
        cancelled, // the user closed it
    };

    // Opens the dialog; false if the console would not (or this is not a console).
    bool open();
    // The live keyboard: typed() follows what is written. Falls back to the dialog.
    bool open_live();
    // What has been typed so far; null unless the live keyboard is up.
    const std::string *typed() const
    {
        return active_ && live_ ? &typed_ : nullptr;
    }
    // Once per frame while a dialog is up.
    State poll(std::string *text);
    bool active() const
    {
        return active_;
    }

  private:
    static void on_event(void *self, const void *event);
    State poll_live(std::string *text);
    bool active_ = false;
    bool live_ = false;
    State live_state_ = State::idle;
    std::string typed_;
    double opened_ = 0.0;
    bool seen_running_ = false;
};

} // namespace sx
