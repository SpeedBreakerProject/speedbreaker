// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Active Xbox 360 Control Type (1-10) observed from the game's input maps
// (holder + 628 in sub_8239DB08 / sub_8239D8F0) for Settings > Controls
// Xbox 360 badges.
#pragma once

namespace game::controller
{
    int DetectedControlType();
    bool ProfileControlTypeSeen();
    bool InMenu();
}
