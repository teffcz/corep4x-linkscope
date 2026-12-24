#pragma once
// Drawing and touch handling only: no hardware access, so host_test/ can render every screen on a PC.
#include <M5GFX.h>
#include "ui_model.h"

namespace ui {

constexpr int kSize = 480;

// The tab bar shows the first five. The rest open from Test.
enum class Tab {
    Link, Cable, Peer, Test, Log, Count,
    Check = Count, PortVlan, Router, RouterServed, RouterUpstream, RouterQr, Load,
    PickTarget, PickDevice, EnterIp, PickPacket, PickSize, PickRate, PickTime, // settings of Load
    Custom,
    CustomTo, CustomDevice, CustomMac, CustomVlan, CustomType, CustomSize, CustomRate, CustomCount, CustomFill,
};

enum class Action {
    None,
    // For the caller to carry out
    ResetCounters,
    SpeedAuto, Speed100, Speed10, // same order as ui_speed_t
    PairsAuto, PairsMdi, PairsMdix, // same order as ip101_pairs_t
    Loopback, SetVlan,
    PingQuick, PingContinuous, // same order as ping_mode_t
    PingStart, LoadStart, CustomStart, Stop, RouterStart, RouterStop, RouterNewPassword,
    // Handled inside tap()
    ShowVlan, ShowCheck, ShowLoad, ShowCustom, ShowRouter, ShowRouterQr, Back, More, TypeIp, Delete, Accept,
};

// What the user has chosen on the screen.
struct State {
    Tab tab = Tab::Link;
    load_config_t load = load_defaults();
    custom_config_t custom = custom_defaults();
    bool confirm = false; // Start was tapped once for a run that needs a second tap
    int page = 0;         // of the device list
    uint16_t vlan = 0;    // for SetVlan
    router_config_t router = {}; // for the router setup
    char entry[16] = "";  // being typed on a keypad
};

void draw(LovyanGFX &g, const ui_model_t &m, const State &s);
// Updates the state. Returns what the caller has to do, if anything.
Action tap(State &s, const ui_model_t &m, int x, int y);

} // namespace ui
