#pragma once
// Drawing and hit testing only: no hardware access, so host_test/ can render every screen on a PC.
#include <M5GFX.h>
#include "ui_model.h"

namespace ui {

constexpr int kSize = 480;

// Send opens from Test and isn't in the tab bar.
enum class Tab { Link, Cable, Peer, Test, Log, Count, Send = Count };

enum class Action {
    None,
    ShowLink, ShowCable, ShowPeer, ShowTest, ShowLog, // same order as Tab
    ResetCounters,
    SpeedAuto, Speed100, Speed10, // same order as ui_speed_t
    PairsAuto, PairsMdi, PairsMdix, // same order as ip101_pairs_t
    Loopback,
    OpenSend,
    PingQuick, PingContinuous, // same order as ping_mode_t
    PingStart, PingStop,
};

void draw(LovyanGFX &g, const ui_model_t &m, Tab tab);
// Buttons that can't be used right now return Action::None.
Action hit(const ui_model_t &m, Tab tab, int x, int y);

} // namespace ui
