// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Controls' footer legend: what the controller's buttons do on the
// row the cursor is on. The keyboard's rows: A sets a key, Y clears it, X
// puts the default back. The Controller rows (GitHub #27) take no Y: a row
// always has a button (assigning swaps, so none is ever unbound), so their
// legend leaves "Y: clear" out; their Reset to Default row takes only A.
// While a Controller row waits for a button, every button but Start is one
// it can take (LB, RB and B too: no page turn, no close), and Start cancels.
// Header only; tests/controller_split_test.cpp checks it.
#pragma once

namespace ui::controls
{
    enum class Row { Keyboard, Controller, ControllerSecondary, ControllerReset, ControllerWaiting };

    constexpr const char* Legend(Row row)
    {
        switch (row)
        {
        case Row::Controller: return "A: set button   X: default   Q E / LB RB: page   B: close";
        case Row::ControllerSecondary: return "A: set button   Y: clear   X: default   Q E / LB RB: page   B: close";
        case Row::ControllerReset: return "A: reset   Q E / LB RB: page   B: close";
        case Row::ControllerWaiting: return "Any button: set   Start: cancel";
        case Row::Keyboard: break;
        }
        return "A: set key   Y: clear   X: default   Q E / LB RB: page   B: close";
    }
}
