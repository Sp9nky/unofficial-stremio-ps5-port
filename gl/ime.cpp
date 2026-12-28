#include "ime.hpp"

#include "util.h"

#include <cstdint>
#include <cstring>

#ifdef PLATFORM_PS5_NATIVE

extern "C"
{
    int sceUserServiceInitialize(const void *params);
    int sceUserServiceGetForegroundUser(int *user);
    int sceImeDialogInit(const void *param, const void *extended);
    int sceImeDialogGetStatus(void);
    int sceImeDialogGetResult(void *result);
    int sceImeDialogTerm(void);
    int sceImeOpen(const void *param, const void *extended);
    int sceImeUpdate(void (*handler)(void *, const void *));
    int sceImeClose(void);
    extern int ps5_live_keyboard; // native/ps5_modules.c
}

namespace sx
{

namespace
{

// OrbisImeDialogSetting. SDL's driver for the console fills in only the user, the
// length and the buffer, and leaves everything else zero; so does this, apart from where
// the dialog is put.
struct ImeParam
{
    std::uint32_t user_id;
    std::uint32_t type;
    std::uint64_t supported_languages;
    std::int32_t enter_label;
    std::int32_t input_method;
    void *filter;
    std::uint32_t option;
    std::uint32_t max_text_length;
    std::uint16_t *buffer;
    float pos_x, pos_y;
    std::int32_t horizontal_alignment, vertical_alignment;
    const std::uint16_t *placeholder;
    const std::uint16_t *title;
    std::uint8_t reserved[16];
};
static_assert(sizeof(ImeParam) == 96, "the dialog's setting is 96 bytes");

// The live keyboard's: the same up to the alignments. (Public: OpenOrbis, shadPS4's ime_common.h.)
struct ImeLiveParam
{
    std::uint32_t user_id;
    std::uint32_t type;
    std::uint64_t supported_languages;
    std::int32_t enter_label;
    std::int32_t input_method;
    void *filter;
    std::uint32_t option;
    std::uint32_t max_text_length;
    std::uint16_t *buffer;
    float pos_x, pos_y;
    std::int32_t horizontal_alignment, vertical_alignment;
    void *work;
    void *arg;
    void (*handler)(void *, const void *);
    std::uint8_t reserved[8];
};
static_assert(sizeof(ImeLiveParam) == 96, "the live keyboard's setting is 96 bytes");

struct ImeEvent
{
    std::uint32_t id;
    alignas(8) const std::uint16_t *text; // UpdateText: the whole text, unfinished words too
};
constexpr std::uint32_t kUpdateText = 1, kPressClose = 4, kPressEnter = 5, kAbort = 6;
constexpr std::uint32_t kLiveChars = 200;
constexpr std::int32_t kEnterSearch = 2;
alignas(16) std::uint8_t g_work[20 * 1024]; // the size the library asks for

struct ImeResult
{
    std::int32_t end_status; // 0: the user accepted the text; 1 and 2: closed
    std::int32_t reserved[12];
};

constexpr int kMaxChars = 2048;
constexpr int kRunning = 1, kFinished = 2;
std::uint16_t g_text[kMaxChars + 8];
ImeParam g_param;

// The dialog writes UTF-16. Some firmware versions have been seen to widen the
// units to 32 bits; both are read.
std::string utf8_of(const std::uint16_t *u, bool may_be_wide)
{
    const bool wide = may_be_wide && u[0] != 0 && u[1] == 0 && u[2] != 0;
    std::string out;
    const auto put = [&](std::uint32_t cp) {
        if (cp < 0x80)
            out += static_cast<char>(cp);
        else if (cp < 0x800)
        {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        else if (cp < 0x10000)
        {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
        else
        {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    };
    const int step = wide ? 2 : 1;
    for (int i = 0; i < kMaxChars; i += step)
    {
        std::uint32_t c = u[i];
        if (c == 0)
            break;
        if (c >= 0xD800 && c < 0xDC00 && u[i + step] >= 0xDC00 && u[i + step] < 0xE000)
        {
            c = 0x10000 + ((c - 0xD800) << 10) + (u[i + step] - 0xDC00);
            i += step;
        }
        put(c);
    }
    return out;
}

} // namespace

bool Ime::open()
{
    if (active_)
        return true;
    const int init = sceUserServiceInitialize(nullptr);
    (void)init; // already initialised is fine
    int user = 0;
    if (sceUserServiceGetForegroundUser(&user) != 0)
    {
        dlog("ime: no foreground user");
        return false;
    }
    std::memset(g_text, 0, sizeof(g_text));
    std::memset(&g_param, 0, sizeof(g_param));
    g_param.user_id = static_cast<std::uint32_t>(user);
    g_param.max_text_length = kMaxChars;
    g_param.buffer = g_text;
    // The dialog sits at the top right, not in the corner it opens in by default: its top right corner
    // is put at this point of the 1920 x 1080 screen (alignments: 0 left/top, 1 centre, 2 right/bottom).
    g_param.horizontal_alignment = 2;
    g_param.vertical_alignment = 0;
    g_param.pos_x = 1890.0f;
    g_param.pos_y = 30.0f;
    const int r = sceImeDialogInit(&g_param, nullptr);
    if (r != 0)
    {
        dlog("ime: sceImeDialogInit 0x%08x", static_cast<unsigned>(r));
        return false;
    }
    active_ = true;
    live_ = false;
    seen_running_ = false;
    opened_ = now_seconds();
    return true;
}

bool Ime::open_live()
{
    if (active_)
        return true;
    int user = 0;
    sceUserServiceInitialize(nullptr);
    if (!ps5_live_keyboard || sceUserServiceGetForegroundUser(&user) != 0)
        return open();
    std::memset(g_text, 0, sizeof(g_text));
    static ImeLiveParam param;
    std::memset(&param, 0, sizeof(param));
    param.user_id = static_cast<std::uint32_t>(user);
    param.enter_label = kEnterSearch;
    param.max_text_length = kLiveChars;
    param.buffer = g_text;
    param.pos_x = 1890.0f; // as the dialog: at the top right, beside the search bar
    param.pos_y = 30.0f;
    param.horizontal_alignment = 2;
    param.work = g_work;
    param.arg = this;
    param.handler = &Ime::on_event;
    const int r = sceImeOpen(&param, nullptr);
    dlog("ime: live keyboard 0x%08x", static_cast<unsigned>(r));
    if (r != 0)
        return open();
    active_ = live_ = true;
    live_state_ = State::open;
    typed_.clear();
    return true;
}

// Called from inside sceImeUpdate, on the app's own thread.
void Ime::on_event(void *self, const void *event)
{
    Ime &me = *static_cast<Ime *>(self);
    const ImeEvent &e = *static_cast<const ImeEvent *>(event);
    if (e.id == kUpdateText && e.text)
        me.typed_ = utf8_of(e.text, false);
    else if (e.id == kPressEnter)
        me.live_state_ = State::done;
    else if ((e.id == kPressClose || e.id == kAbort) && me.live_state_ == State::open)
        me.live_state_ = State::cancelled;
}

Ime::State Ime::poll_live(std::string *text)
{
    const int r = sceImeUpdate(&Ime::on_event);
    if (r != 0 && live_state_ == State::open)
    {
        dlog("ime: live keyboard ended 0x%08x", static_cast<unsigned>(r));
        live_state_ = State::cancelled;
    }
    if (live_state_ == State::open)
        return State::open;
    sceImeClose();
    active_ = live_ = false;
    if (live_state_ == State::done && text)
        *text = typed_;
    return live_state_;
}

Ime::State Ime::poll(std::string *text)
{
    if (!active_)
        return State::idle;
    if (live_)
        return poll_live(text);
    const int status = sceImeDialogGetStatus();
    if (status == kRunning)
    {
        seen_running_ = true;
        return State::open;
    }
    if (status != kFinished)
    {
        // Never started: give up after a few seconds rather than wait for ever.
        if (!seen_running_ && now_seconds() - opened_ > 3.0)
        {
            sceImeDialogTerm();
            active_ = false;
            return State::cancelled;
        }
        return seen_running_ ? State::cancelled : State::open;
    }
    ImeResult result;
    std::memset(&result, 0, sizeof(result));
    State out = State::cancelled;
    if (sceImeDialogGetResult(&result) == 0 && result.end_status == 0)
    {
        if (text)
            *text = utf8_of(g_text, true);
        out = State::done;
    }
    sceImeDialogTerm();
    active_ = false;
    return out;
}

} // namespace sx

#else // not on the console: there is no keyboard dialog

namespace sx
{
bool Ime::open()
{
    return false;
}
bool Ime::open_live()
{
    return false;
}
Ime::State Ime::poll(std::string *)
{
    return State::idle;
}
} // namespace sx

#endif
