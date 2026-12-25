#pragma once
// Drawing and touch handling only: no hardware access, so host_test/ can render every screen on a PC.
#include <M5GFX.h>
#include <cstddef>
#include "ui_model.h"

namespace ui {

constexpr int kSize = 480;
// The status bar and the header sit above the content: the content starts at kTop.
constexpr int kStatusH = 32, kHeaderH = 48, kTop = kStatusH + kHeaderH, kContentH = 400;

// Home opens the others. Back and Home are in the header; each tab's parent is what Back goes to.
enum class Tab {
    Home, Link, NetSettings, Cable, Peer, Log, Check, Advanced, Router, RouterRun,
    PortVlan, RouterServed, RouterUpstream, RouterQr, Load,
    PickTarget, PickDevice, EnterIp, PickPacket, PickSize, PickRate, PickTime, // settings of Load
    Custom,
    CustomTo, CustomDevice, CustomMac, CustomVlan, CustomType, CustomSize, CustomRate, CustomCount, CustomFill,
    RouterNets, RouterKeys, RouterSaved, // Wi-Fi upstream: the network list, its keyboard and the saved list
    Traffic, TrafficVlans, TrafficRates, // Hosts (the Traffic screen opens on it), VLANs and the rates
};

enum class Action {
    None,
    // For the caller to carry out
    ResetCounters,
    SpeedAuto, Speed100, Speed10, // same order as ui_speed_t
    PairsAuto, PairsMdi, PairsMdix, // same order as ip101_pairs_t
    Loopback, SetVlan,
    PingQuick, PingContinuous, // same order as ping_mode_t
    PingStart, PingToggle, LoadStart, CustomStart, Stop, RouterStart, RouterStop, RouterNewPassword,
    RouterWifiChange, RouterWifiRescan, RouterWifiJoin, RouterWifiForget, RouterWifiUp, // name in State, password for Join
    SaveBrightness, // State::brightness, to NVS
    // Handled inside tap()
    ShowVlan, ShowCheck, ShowLoad, ShowCustom, ShowAdvanced, ShowRouterQr, Back, More, TypeIp, Delete, Accept,
    ShowHosts, ShowVlans, ShowRates, // the Traffic screen's three pages
};

// What the user has chosen on the screen.
struct State {
    Tab tab = Tab::Home;
    bool booted = false; // false until the first settle
    load_config_t load = load_defaults();
    custom_config_t custom = custom_defaults();
    bool confirm = false; // Start was tapped once for a run that needs a second tap
    int page = 0;         // of the device list
    uint16_t vlan = 0;    // for SetVlan
    router_config_t router = {}; // for the router setup
    char entry[16] = "";  // being typed on a keypad
    // Wi-Fi upstream. The password is typed here and cleared once joined; it is never read from the model.
    char wifi_ssid[ROUTER_NET_SSID] = "";
    char wifi_password[ROUTER_NET_PASSWORD] = "";
    bool wifi_use_saved = false; // Join: use the saved password of wifi_ssid
    uint8_t keys_page = 0;       // 0 lower case, 1 upper case, 2 symbols
    // A Join was asked for: until the router moves on from wifi_expect_state, the screen shows the join.
    bool wifi_expect = false;
    uint32_t wifi_expect_ms = 0;
    router_wifi_state_t wifi_expect_state = ROUTER_WIFI_SEARCHING;
    // When the Log was last shown or left. Events and outages newer than this are "new" on the Home tile.
    uint32_t log_seen_ms = 0;
    // The control centre: a panel over the screen, drawn on top of it.
    bool centre = false;
    bool centre_confirm = false; // Router was tapped once: the next tap stops it
    Tab vlan_back = Tab::Advanced; // where Back and OK on the VLAN keypad go
    // The router as settle last saw it: a change forgets centre_confirm.
    bool centre_seen_on = false;
    router_state_t centre_seen_state = ROUTER_NO_LINK;
    // Brightness (16 to 255) and the screen off. The screen off is cleared by the next press, which is ignored.
    uint8_t brightness = 160;
    bool screen_off = false;
    // The touch in progress: where it started, where it was last seen, and what it does. Kept between polls.
    bool touch_held = false;
    enum TouchKind : uint8_t { TOUCH_PRESS, TOUCH_HEADER, TOUCH_CENTRE, TOUCH_SLIDER, TOUCH_IGNORED } touch_kind = TOUCH_PRESS;
    int touch_x0 = 0, touch_y0 = 0; // where it started
    int touch_x = 0, touch_y = 0;   // where it was last seen
    uint8_t touch_brightness = 0;   // the brightness when a slider touch began: a swipe up restores it
};

// One Home tile's live line: its text, level (colour) and whether the tile can be tapped.
struct TileInfo {
    char line[32];
    verdict_level_t level;
    bool enabled;
};
// index is in Home order (0 Cable check ... 5 Log).
TileInfo tile_info(const State &s, const ui_model_t &m, int index);

// The canvas is drawn in full: the status bar and header on top, the content below kTop.
void draw(LGFX_Sprite &g, const ui_model_t &m, const State &s);
// Called on every poll. down is whether the finger is on the screen; x and y are screen coordinates and are
// used only while it is down (the release has no position, so the last one seen is kept).
// Returns what the caller has to do, if anything.
Action touch(State &s, const ui_model_t &m, bool down, int x, int y);
// The brightness to use for a stored value: 0 or anything under 16 (or missing) gives the default, 160.
uint8_t usable_brightness(uint8_t stored);
// The Wi-Fi tile's line in the control centre: the served network with the router on as an access point,
// else the joined one, else "-". Plain text: names are shown as '?' where the font has no glyph.
void wifi_tile_text(const ui_model_t &m, char *out, size_t size);
// Called after each model update, before drawing: moves screens the router has taken over, ends a join wait
// and clears the typed password once joined.
void settle(State &s, const ui_model_t &m);
// The screen the header's Back goes to.
Tab parent(const State &s, const ui_model_t &m);

} // namespace ui
