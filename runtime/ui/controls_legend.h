// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Controls' footer legend: what the controller's buttons and
// keyboard page shortcuts do on the selected cell. Keyboard cells take A to
// set, Y to clear, X to reset; Controller Primary swaps within the same
// screen context (no Y clear); Controller Secondary adds Y to clear. While a
// Controller cell waits for input, any button except Start (which cancels) can
// be bound. Header only; tests/controller_split_test.cpp checks it.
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
