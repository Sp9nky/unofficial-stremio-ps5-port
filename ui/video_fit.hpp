// Where the picture goes on the 1920 x 1080 screen in each aspect mode. Plain logic, no drawing.

#pragma once

#include <algorithm>

namespace sx
{

enum AspectMode
{
    kAspectFit,     // the whole picture, with bars where its shape differs from the screen's
    kAspectFill,    // no bars, same shape: the edges that stick out are cut off
    kAspectStretch, // no bars, nothing cut off, the shape is distorted
    kAspectZoom,    // a third bigger: for bars that are part of the video itself
    kAspectCount
};

inline const char *aspect_name(int mode)
{
    static const char *const names[kAspectCount] = {"Fit", "Fill", "Stretch", "Zoom"};
    return names[std::clamp(mode, 0, kAspectCount - 1)];
}

struct VideoRect
{
    float x, y, w, h;
};

// w x h: the picture as already fitted to the screen.
inline VideoRect video_rect(float w, float h, int mode, float screen_w, float screen_h)
{
    if (w <= 0.0f || h <= 0.0f)
        return {0.0f, 0.0f, 0.0f, 0.0f};
    float out_w = w, out_h = h;
    if (mode == kAspectStretch)
    {
        out_w = screen_w;
        out_h = screen_h;
    }
    else if (mode == kAspectFill || mode == kAspectZoom)
    {
        const float k = mode == kAspectFill ? std::max(screen_w / w, screen_h / h) : 4.0f / 3.0f;
        out_w = w * k;
        out_h = h * k;
    }
    return {(screen_w - out_w) * 0.5f, (screen_h - out_h) * 0.5f, out_w, out_h};
}

} // namespace sx
