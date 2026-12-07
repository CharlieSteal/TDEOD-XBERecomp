#pragma once

// F10 settings. Draw is the ImGui callback. While the panel is closed it only watches
// for F10, so it does not build a window or take the game's keys.

namespace menu {

bool Open();
void Draw(double fps);

}  // namespace menu
