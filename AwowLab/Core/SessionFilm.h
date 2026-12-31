#pragma once

// Capture builds only: films the app being used. A script moves the mouse, clicks
// and types the way a person does, in the real app from its home page on, and every
// frame goes to ffmpeg. Time runs at a fixed 60 frames a second, so a busy PC makes
// it slower to film but never choppy. See docs/UI-CAPTURE.md.

#if AWOWLAB_UI_CAPTURE

#include <memory>

class UIManager;

namespace session_film {

// AWOWLAB_SESSION is "script|video|WIDTHxHEIGHT|logs folder"
bool wanted();
// The size asked for, for the window
void size(int& width, int& height);

class Session;

// Takes over the mouse, keyboard and clock until the script is through, then closes
// the window. Null when the script can't be read. Keep it until the app is done.
std::shared_ptr<Session> begin(UIManager& ui);

// The middle of an open plan's floor, which its spots are counted from
void setFloor(double middleX, double middleY);

}  // namespace session_film

#endif
