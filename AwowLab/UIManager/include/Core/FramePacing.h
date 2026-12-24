#pragma once

// How often the main window draws. The app usually sits behind the game while
// someone raids, so a window nobody is using must leave the GPU alone.
namespace frame_pacing {

constexpr double kActiveFps = 30.0;
// Behind another window. A playing replay may still be watched on a second
// screen, and PlaybackController drops time from frames over 0.1 s, so it
// needs more than 10. Anything else only has to notice a finished job.
constexpr double kBackgroundPlayingFps = 15.0;
constexpr double kBackgroundFps = 4.0;

// inUse: the window has focus, or the mouse is over a visible part of it
constexpr double frameSeconds(bool inUse, bool playing) {
    if (inUse) return 1.0 / kActiveFps;
    return 1.0 / (playing ? kBackgroundPlayingFps : kBackgroundFps);
}

}  // namespace frame_pacing
