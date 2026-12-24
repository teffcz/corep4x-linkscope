#include "ui_view.hpp"
#include "lgfx/utility/lgfx_qrcode.h"
#include "vlan_tag.h"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <iterator>

namespace ui {
namespace {

constexpr uint32_t kBg = 0x10151Bu;
constexpr uint32_t kPanel = 0x1C242Du;
constexpr uint32_t kLine = 0x35414Du;
constexpr uint32_t kText = 0xF2F5F7u;
constexpr uint32_t kMuted = 0xA3B1BDu;
constexpr uint32_t kAccent = 0x4DB2FFu;
constexpr uint32_t kBar = 0x2F6E9Eu;
constexpr uint32_t kGood = 0x3DD68Cu;
constexpr uint32_t kWarn = 0xFFC247u;
constexpr uint32_t kBad = 0xFF6B6Bu;

constexpr int kPad = 16;

struct Button {
    int x, y, w, h;
    const char *label;
    Action action;
};

constexpr int kThird = (kSize - 2 * kPad - 2 * 8) / 3;
constexpr int col(int i) { return kPad + i * (kThird + 8); }

// Advanced: the wire pairs, then loopback.
constexpr Button kPairsButtons[] = {
    { col(0), 42, kThird, 64, "Auto", Action::PairsAuto },
    { col(1), 42, kThird, 64, "MDI", Action::PairsMdi },
    { col(2), 42, kThird, 64, "MDIX", Action::PairsMdix },
};
constexpr Button kLoopButton = { col(0), 150, kThird, 64, "Loopback", Action::Loopback };
// Speed and VLAN: the speed offered is picked in place, the VLAN row opens the keypad.
constexpr Button kSpeedButtons[] = {
    { col(0), 44, kThird, 60, "Auto", Action::SpeedAuto },
    { col(1), 44, kThird, 60, "100M", Action::Speed100 },
    { col(2), 44, kThird, 60, "10M", Action::Speed10 },
};
constexpr int kNetVlanY = 150;
constexpr Button kNetVlanRow = { kPad, kNetVlanY, kSize - 2 * kPad, 60, "VLAN", Action::ShowVlan };
constexpr Button kModeButtons[] = {
    { col(0), 6, kThird, 42, "Check", Action::ShowCheck },
    { col(1), 6, kThird, 42, "Load", Action::ShowLoad },
    { col(2), 6, kThird, 42, "Custom", Action::ShowCustom },
};
constexpr int kBottomY = 340;
// Network: the primary button at the bottom leads to the speed and VLAN settings.
constexpr Button kLinkButton = { kPad, kBottomY, kSize - 2 * kPad, 60, "Speed and VLAN", Action::None };
// Two halves of the bottom row, for the pickers' and keypads' choices (Back is the header's).
constexpr int kHalfW = (kSize - 2 * kPad - 8) / 2;
// Check: Quick and Continuous are a two-way choice above the full-width Start.
constexpr int kChoiceY = 296, kChoiceH = 36;
constexpr Button kCheckButtons[] = {
    { kPad, kChoiceY, kHalfW, kChoiceH, "Quick", Action::PingQuick },
    { kPad + kHalfW + 8, kChoiceY, kHalfW, kChoiceH, "Continuous", Action::PingContinuous },
    { kPad, kBottomY, kSize - 2 * kPad, 60, "Start", Action::PingStart },
};
constexpr Button kWideStart = { kPad, kBottomY, kSize - 2 * kPad, 60, "Start", Action::None };
constexpr Button kPickButtons[] = {
    { kPad, kBottomY, kHalfW, 60, "More", Action::More },
    { kPad + kHalfW + 8, kBottomY, kHalfW, 60, "Type IP", Action::TypeIp },
};
constexpr Button kEntryButtons[] = {
    { kPad, kBottomY, kHalfW, 60, "Delete", Action::Delete },
    { kPad + kHalfW + 8, kBottomY, kHalfW, 60, "OK", Action::Accept },
};
constexpr Button kRouterStart = { kPad, kBottomY, kSize - 2 * kPad, 60, "Start router", Action::RouterStart };
constexpr Button kRouterStopButtons[] = {
    { kPad, kBottomY, kSize - 2 * kPad, 60, "Stop router", Action::RouterStop },
};
// The join code on the running screen; tapping it fills the screen with it.
constexpr Button kRouterQrArea = { kPad, 122, 210, 210, "", Action::ShowRouterQr };
// The two setup choices: each side is the cable (with a VLAN) or Wi-Fi.
constexpr Button kServeChoice[] = {
    { 160, 44, 150, 44, "Cable VLAN", Action::None },
    { 318, 44, 146, 44, "Wi-Fi", Action::None },
};
constexpr Button kUpstreamChoice[] = {
    { 160, 96, 150, 44, "Cable VLAN", Action::None },
    { 318, 96, 146, 44, "Wi-Fi", Action::None },
};
constexpr int kRouterServedY = 148, kRouterUpstreamY = 196, kRouterPasswordY = 244, kRouterRowH = 40;
constexpr Button kRouterNewButton = { kSize - kPad - 96, kRouterPasswordY, 96, kRouterRowH, "New", Action::RouterNewPassword };
constexpr int kRouterStatusY = 64, kRouterStatusStep = 34;
constexpr int kLoadRowY = 56, kLoadRowStep = 36;
constexpr Tab kLoadRows[] = { Tab::PickTarget, Tab::PickPacket, Tab::PickSize, Tab::PickRate, Tab::PickTime };
constexpr int kCustomRowY = 54, kCustomRowStep = 33;
constexpr Tab kCustomRows[] = {
    Tab::CustomTo, Tab::CustomVlan, Tab::CustomType, Tab::CustomSize, Tab::CustomRate, Tab::CustomCount, Tab::CustomFill,
};
constexpr int kOptionY = 44, kOptionStep = 48;
constexpr int kDevicesPerPage = 6;
constexpr uint16_t kSizes[] = { FRAME_SMALL, 512, FRAME_LARGE };
constexpr uint8_t kRates[] = { 1, 10, 50, 100 };
constexpr uint16_t kTimes[] = { 10, 30, 300, 600, 1800, LOAD_UNTIL_STOPPED }; // seconds
constexpr int kKeyY = 80, kKeyStep = 64;

// Wi-Fi upstream. Keys are 45 px apart, five rows from y 80 (a row is 40 px), the control row at 280.
// Joined and joining: Change network is a row above the full-width Stop router.
constexpr int kChangeY = 296, kChangeH = 32;
constexpr Button kChangeRow = { kPad, kChangeY, kSize - 2 * kPad, kChangeH, "Change network", Action::RouterWifiChange };
constexpr int kNetY = 40, kNetStep = 48, kNetH = 42, kNetsPerPage = 5;
constexpr Button kNetsButtons[] = {
    { col(0), 286, kThird, 44, "Saved", Action::None },
    { col(1), 286, kThird, 44, "Rescan", Action::RouterWifiRescan },
    { col(2), 286, kThird, 44, "More", Action::More },
};
constexpr Button kKeysJoin = { kPad, kBottomY, kSize - 2 * kPad, 60, "Join", Action::RouterWifiJoin };
constexpr int kWifiKeyStep = (kSize - 2 * kPad + 8) / 10;
constexpr int kWifiKeyY = 80, kWifiKeyRowStep = 40, kWifiKeyH = 36, kWifiControlY = 280;
constexpr int kJoinWaitMs = 3000; // the router has this long to act on a Join
// Drawing and tapping are big functions: their helpers stay out of line so each frame stays under the 1 KB limit.
#define UI_NOINLINE __attribute__((noinline))

constexpr Button kCableButtons[] = {
    { kSize - kPad - 120, 338, 120, 60, "Reset", Action::ResetCounters },
    { 206, 338, 130, 60, "Advanced", Action::ShowAdvanced },
};

void text(LovyanGFX &g, const lgfx::IFont &font, uint32_t color, int x, int y, const char *s,
          textdatum_t datum = textdatum_t::top_left)
{
    g.setFont(&font);
    g.setTextColor(color);
    g.setTextDatum(datum);
    g.drawString(s, x, y);
}

// Shortens with "..." instead of running off the panel.
void text_fit(LovyanGFX &g, const lgfx::IFont &font, uint32_t color, int x, int y, int width, const char *s,
              textdatum_t datum = textdatum_t::top_left)
{
    g.setFont(&font);
    char buf[80];
    snprintf(buf, sizeof(buf), "%s", s);
    size_t n = strlen(buf);
    if (n > sizeof(buf) - 4) {
        n = sizeof(buf) - 4;
    }
    while (g.textWidth(buf) > width && n > 0) {
        n--;
        memcpy(buf + n, "...", 4);
    }
    text(g, font, color, x, y, buf, datum);
}

struct Str {
    char s[80];
    __attribute__((format(printf, 2, 3))) explicit Str(const char *fmt, ...)
    {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(s, sizeof(s), fmt, ap);
        va_end(ap);
    }
    operator const char *() const { return s; }
};

void row(LovyanGFX &g, int y, const char *label, const char *value, uint32_t color = kText)
{
    text(g, fonts::DejaVu18, kMuted, kPad, y, label);
    text_fit(g, fonts::DejaVu18, color, kSize - kPad, y, 330, value, textdatum_t::top_right);
}

void button(LovyanGFX &g, const Button &b, bool selected, bool enabled = true)
{
    g.fillRoundRect(b.x, b.y, b.w, b.h, 10, selected ? kAccent : kPanel);
    if (!selected) {
        g.drawRoundRect(b.x, b.y, b.w, b.h, 10, kLine);
    }
    const uint32_t color = selected ? kBg : enabled ? kText : kMuted;
    text(g, fonts::DejaVu18, color, b.x + b.w / 2, b.y + b.h / 2, b.label, textdatum_t::middle_center);
}

uint32_t level_color(verdict_level_t level)
{
    switch (level) {
    case VERDICT_GOOD: return kGood;
    case VERDICT_WARN: return kWarn;
    case VERDICT_BAD: return kBad;
    default: return kAccent;
    }
}

const char *mode_name(bool speed_100, bool full)
{
    return speed_100 ? (full ? "100M full duplex" : "100M half duplex")
                     : (full ? "10M full duplex" : "10M half duplex");
}

const char *offer_name(uint16_t bits)
{
    const bool fast = bits & ADV_ANY_100, slow = bits & ADV_ANY_10;
    return fast && slow ? "10M and 100M" : fast ? "100M only" : slow ? "10M only" : "-";
}

void duration(char (&out)[24], uint32_t ms)
{
    const unsigned s = ms / 1000;
    if (s < 60) {
        snprintf(out, sizeof(out), "%us", s);
    } else if (s < 3600) {
        snprintf(out, sizeof(out), "%um %02us", s / 60, s % 60);
    } else {
        snprintf(out, sizeof(out), "%uh %02um", s / 3600, s / 60 % 60);
    }
}

void verdict_panel(LovyanGFX &g, int y, int h, const verdict_t &v)
{
    const uint32_t c = level_color(v.level);
    g.fillRoundRect(kPad, y, kSize - 2 * kPad, h, 12, kPanel);
    g.fillRoundRect(kPad, y, 10, h, 5, c);
    // A short panel (the Network screen's) has its three lines packed closer, to leave room for the rows.
    const bool compact = h < 110;
    const int step = (h - 64) / 2;
    text_fit(g, fonts::DejaVu24, c, 40, y + (compact ? 8 : 16), 410, v.title);
    text_fit(g, fonts::DejaVu18, kText, 40, y + (compact ? 40 : 24 + step), 410, v.cause);
    text_fit(g, fonts::DejaVu18, kText, 40, y + (compact ? 66 : 24 + 2 * step), 410, v.action);
}

void draw_link(LovyanGFX &g, const ui_model_t &m)
{
    const verdict_t v = link_monitor_verdict(&m.link, m.now_ms);
    const phy_sample_t &s = m.link.last;
    const bool up = m.link.phy_ok && s.link;

    verdict_panel(g, 12, 96, v);

    int y = 122;
    constexpr int step = 30;
    row(g, y, "Mode", up ? mode_name(s.speed_100, s.full_duplex) : "-");
    row(g, y += step, "Partner offers",
        up && !s.partner_autoneg ? "Not negotiating" : up ? offer_name(s.partner) : "-",
        up && !s.partner_autoneg ? kWarn : kText);
    row(g, y += step, "Pairs", up ? Str("%s%s", s.mdix ? "Crossed (MDIX)" : "Straight (MDI)",
                                       s.polarity_reversed ? ", +/- swapped" : "") : Str("-"));
    const link_window_t w = link_monitor_window(&m.link, LINK_WINDOW_MS);
    row(g, y += step, "Errors, last 10s",
        w.measured_ms ? Str("%u symbol, %u CRC", (unsigned)w.sym, (unsigned)w.crc) : Str("-"),
        w.sym || w.crc ? kWarn : kText);
    char age[24];
    duration(age, m.now_ms - m.link.state_since_ms);
    row(g, y += step, up ? "Link up for" : "Link down for", m.link.phy_ok ? age : "-");
    row(g, y += step, "Drops", Str("%u", (unsigned)m.link.drops), m.link.drops ? kWarn : kText);
    row(g, y += step, m.vlan ? Str("IP in VLAN %u", m.vlan) : Str("IP address"), m.ip[0] ? m.ip : "-");
    // Grey while the router runs: the router uses the link, so its speed and VLAN are fixed.
    button(g, kLinkButton, false, !m.router.on);
}

// Log scale: one symbol error has to be visible next to a burst of thousands.
int bar_height(unsigned errors, int full)
{
    if (!errors) {
        return 0;
    }
    int bits = 0;
    for (unsigned v = errors; v; v >>= 1) {
        bits++;
    }
    return full * (bits + 1) / 17;
}

void draw_cable(LovyanGFX &g, const ui_model_t &m)
{
    text(g, fonts::DejaVu18, kText, kPad, 14, "Wiggle each plug and watch for spikes");

    constexpr int gx = kPad, gy = 46, gw = kSize - 2 * kPad, gh = 180;
    g.fillRect(gx, gy, gw, gh, kPanel);
    for (int i = 1; i < 4; i++) {
        g.drawFastHLine(gx, gy + gh * i / 4, gw, kLine);
    }
    constexpr int bar = 2;
    constexpr int bars = gw / bar;
    for (int i = 0; i < bars; i++) {
        const link_tick_t *t = link_monitor_tick(&m.link, i);
        if (!t) {
            break;
        }
        const int x = gx + gw - (i + 1) * bar;
        if (!t->measured) {
            g.fillRect(x, gy + gh - 6, bar, 6, kMuted);
            continue;
        }
        const int h = bar_height(t->sym, gh);
        g.fillRect(x, gy + gh - h, bar, h, t->sym >= SYM_BAD_PER_S * LINK_SAMPLE_MS / 1000 * 10 ? kBad : kWarn);
        if (t->crc) {
            g.fillRect(x, gy, bar, 14, kBad);
        }
    }
    text(g, fonts::DejaVu18, kMuted, gx, gy + gh + 8, Str("%ds ago", bars * LINK_SAMPLE_MS / 1000));
    text(g, fonts::DejaVu18, kMuted, gx + gw, gy + gh + 8, "now", textdatum_t::top_right);

    const link_window_t w = link_monitor_window(&m.link, 1000);
    const bool live = m.link.phy_ok && m.link.last.link;
    const bool meaningful = live && m.link.last.speed_100;
    text(g, fonts::DejaVu18, kMuted, kPad, 268, "Symbol errors/s");
    text(g, fonts::DejaVu40, meaningful && w.sym ? kBad : kText, kPad, 292,
         meaningful ? Str("%u", (unsigned)w.sym) : Str("-"));
    text(g, fonts::DejaVu18, kMuted, 250, 268, "Drops");
    text(g, fonts::DejaVu40, m.link.drops ? kBad : kText, 250, 292, Str("%u", (unsigned)m.link.drops));

    const char *status = !live ? "No link" : !meaningful ? "Needs a 100M link" : nullptr;
    text_fit(g, fonts::DejaVu18, status ? kWarn : kText, kPad, 348, 184,
             status ? Str("%s", status) : Str("Symbols  %llu", (unsigned long long)m.link.sym_total));
    text_fit(g, fonts::DejaVu18, m.link.crc_total ? kBad : kText, kPad, 376, 184,
             Str("CRC  %llu", (unsigned long long)m.link.crc_total));
    button(g, kCableButtons[0], false);
    button(g, kCableButtons[1], false, !m.router.on);
}

const char *peer_name(const neighbor_t &n) { return n.name[0] ? n.name : "Unnamed device"; }

void draw_peer(LovyanGFX &g, const ui_model_t &m)
{
    const neighbor_t &lldp = m.neighbors.lldp, &cdp = m.neighbors.cdp;
    const bool both = lldp.valid && cdp.valid;
    const neighbor_t &n = lldp.valid ? lldp : cdp;
    const int step = both ? 30 : 36;
    const char *title = lldp.valid ? "Connected to (LLDP)" : cdp.valid ? "Nearby (CDP), may not be direct" : "Connected to";
    text(g, fonts::DejaVu18, kMuted, kPad, both ? 10 : 14, title);
    if (!n.valid) {
        text(g, fonts::DejaVu24, kText, kPad, 42, m.link.last.link ? "Listening..." : "No link");
        text(g, fonts::DejaVu18, kMuted, kPad, 84, "Managed switches announce themselves");
        text(g, fonts::DejaVu18, kMuted, kPad, 112, "every 30 to 60 seconds (LLDP or CDP).");
        text(g, fonts::DejaVu18, kMuted, kPad, 140, "Unmanaged switches never do.");
    } else {
        int y = both ? 68 : 112;
        text_fit(g, fonts::DejaVu24, kText, kPad, both ? 34 : 42, kSize - 2 * kPad, peer_name(n));
        if (!both) {
            text_fit(g, fonts::DejaVu18, kMuted, kPad, 78, kSize - 2 * kPad, n.description);
        }
        row(g, y, "Port", n.port[0] ? n.port : "-", kAccent);
        row(g, y += step, "VLAN", n.vlan ? Str("%u", n.vlan) : Str("Not announced"));
        row(g, y += step, "Management IP", n.mgmt_ip[0] ? n.mgmt_ip : "-");
    }
    if (both) {
        g.drawFastHLine(kPad, 158, kSize - 2 * kPad, kLine);
        text(g, fonts::DejaVu18, kMuted, kPad, 168, "Behind it (CDP)");
        text_fit(g, fonts::DejaVu24, kText, kPad, 192, kSize - 2 * kPad, peer_name(cdp));
        row(g, 226, "Port", cdp.port[0] ? cdp.port : "-");
        row(g, 256, "Management IP", cdp.mgmt_ip[0] ? cdp.mgmt_ip : "-");
    }

    int y = both ? 298 : 236;
    g.drawFastHLine(kPad, both ? 286 : 220, kSize - 2 * kPad, kLine);
    row(g, y, "Our IP", m.ip[0] ? m.ip : m.link.last.link ? "Waiting for DHCP" : "-");
    row(g, y += step, "Gateway", m.gateway[0] ? m.gateway : "-");
    row(g, y += step, "Receiving", Str("%u frames/s, %u kbit/s", (unsigned)m.frames_per_s, (unsigned)m.kbit_per_s));
    if (!both) { // no room for these next to two devices
        row(g, y += step, "Unicast frames", Str("%u", (unsigned)m.unicast));
        row(g, y += step, "Multi / broadcast", Str("%u / %u", (unsigned)m.multicast, (unsigned)m.broadcast));
    }
}

Str router_vlan(uint16_t vlan, const char *ip)
{
    const Str value = vlan ? Str("VLAN %u", (unsigned)vlan) : Str("untagged");
    return ip[0] ? Str("%s  %s", value.s, ip) : Str("%s", value.s);
}

// The join code as black modules on a white square of the given side. We paint the modules ourselves:
// LovyanGFX's qrcode() left most of the code blank on the sprite.
void draw_join_code(LovyanGFX &g, const ui_model_t &m, int left, int top, int side, int quiet)
{
    constexpr uint8_t kMaxVersion = 10; // the payload needs 3 or 4
    constexpr int kMaxSide = 4 * kMaxVersion + 17; // same size lgfx_qrcode_getBufferSize() gives, as a constant
    char payload[ROUTER_QR_SIZE];
    router_wifi_qr(m.router.ssid, m.router.password, payload);
    static uint8_t modules[(kMaxSide * kMaxSide + 7) / 8];
    QRCode qr;
    int version = 1;
    while (version <= kMaxVersion && lgfx_qrcode_initText(&qr, modules, version, 1, payload) != 0) {
        version++;
    }
    g.fillRect(left, top, side, side, TFT_WHITE);
    if (version > kMaxVersion) {
        return; // cannot happen for a name and password of the set sizes
    }
    const int cell = side / (qr.size + 2 * quiet);
    const int x0 = left + (side - cell * qr.size) / 2, y0 = top + (side - cell * qr.size) / 2;
    // lgfx_qrcode_getModule() is C and returns the masked byte as a bool, which C++ reads by its low bit
    // only, so most modules came out white. Read the bit here instead.
    for (int y = 0; y < qr.size; y++) {
        for (int x = 0; x < qr.size; x++) {
            const int offset = y * qr.size + x;
            if (qr.modules[offset >> 3] & (0x80 >> (offset & 7))) {
                g.fillRect(x0 + x * cell, y0 + y * cell, cell, cell, TFT_BLACK);
            }
        }
    }
}

bool router_qr_open(const ui_model_t &m)
{
    return m.router.on && m.router.config.wifi && m.router.state == ROUTER_SERVING;
}

// The Wi-Fi part of the running screen: what to join with, and beside the code how it is going.
void draw_router_wifi(LovyanGFX &g, const ui_model_t &m)
{
    const ui_router_t &r = m.router;
    text(g, fonts::DejaVu18, kMuted, kPad, 56, "Network");
    text_fit(g, fonts::DejaVu24, kText, kSize - kPad, 52, 330, r.ssid, textdatum_t::top_right);
    text(g, fonts::DejaVu18, kMuted, kPad, 92, "Password");
    // Large and spaced out, each character in a cell of its own, so it can be read off and typed.
    constexpr int kCharW = 42;
    const int length = (int)strlen(r.password);
    for (int i = 0; i < length; i++) {
        const char one[] = { r.password[i], 0 };
        text(g, fonts::DejaVu40, kText, kSize - kPad - kCharW * (length - i) + kCharW / 2, 78, one, textdatum_t::top_center);
    }
    if (router_qr_open(m)) {
        draw_join_code(g, m, kRouterQrArea.x, kRouterQrArea.y, kRouterQrArea.w, 3);
    }

    constexpr int kColumn = 240, kColumnW = kSize - kPad - kColumn;
    int y = 126;
    const auto stat = [&](const char *label, const char *value) {
        text(g, fonts::DejaVu18, kMuted, kColumn, y, label);
        text_fit(g, fonts::DejaVu24, kText, kColumn, y + 22, kColumnW, value, textdatum_t::top_left);
        y += 52;
    };
    stat("Clients", Str("%u", r.clients));
    stat("From upstream",
         Str("%u.%u Mbit/s", (unsigned)(r.from_upstream_kbps / 1000), (unsigned)(r.from_upstream_kbps / 100 % 10)));
    stat("To upstream",
         Str("%u.%u Mbit/s", (unsigned)(r.to_upstream_kbps / 1000), (unsigned)(r.to_upstream_kbps / 100 % 10)));
    const Str where = r.config.upstream ? Str("Upstream VLAN %u", (unsigned)r.config.upstream) : Str("Upstream");
    stat(where, r.upstream_ip[0] ? r.upstream_ip : "-");
}

// The state as a headline, and its colour.
Str router_headline(const ui_router_t &r, uint32_t &color)
{
    color = kWarn;
    switch (r.state) {
    case ROUTER_NO_UPSTREAM: return Str("Waiting for an upstream address");
    case ROUTER_NO_SUBNET: return Str("Upstream uses 192.168.50 and .60");
    case ROUTER_CHECKING: color = kAccent; return Str("Checking the served side");
    case ROUTER_STARTING: color = kAccent; return Str("Starting Wi-Fi");
    case ROUTER_OTHER_SERVER: color = kBad; return Str("Not serving: %s has DHCP", r.other_server);
    case ROUTER_SERVING:
        // The network stays up without the cable, so this is only a warning.
        color = r.upstream_ip[0] ? kGood : kWarn;
        return Str("%s", r.upstream_ip[0] ? "Running" : "Wi-Fi up, no upstream");
    case ROUTER_NO_WIFI:
        color = kBad;
        return Str("%s", r.config.wifi || r.config.up_wifi ? "Wi-Fi module not answering" : "Could not start serving");
    default: return Str("No link");
    }
}

void draw_headline(LovyanGFX &g, const char *headline, uint32_t color)
{
    // The longest headline is too wide at 24 point, so it drops to 18.
    g.setFont(&fonts::DejaVu24);
    const bool wide = g.textWidth(headline) > kSize - 2 * kPad;
    text_fit(g, wide ? fonts::DejaVu18 : fonts::DejaVu24, color, kPad, 16, kSize - 2 * kPad, headline);
}

// Shown on the Router screen while the router runs, with the cable or the access point on the served side.
void draw_router_status(LovyanGFX &g, const ui_model_t &m)
{
    const ui_router_t &r = m.router;
    uint32_t color = kWarn;
    const Str headline = router_headline(r, color);
    draw_headline(g, headline, color);

    if (r.config.wifi) {
        draw_router_wifi(g, m);
        button(g, kRouterStopButtons[0], false);
        return;
    }
    const Str upstream = router_vlan(r.config.upstream, r.upstream_ip);
    int y = kRouterStatusY;
    row(g, y, "Served", router_vlan(r.config.served, r.served_ip));
    row(g, y += kRouterStatusStep, "Upstream", upstream);
    row(g, y += kRouterStatusStep, "Clients", Str("%u", r.clients));
    row(g, y += kRouterStatusStep, "From upstream",
        Str("%u.%u Mbit/s", (unsigned)(r.from_upstream_kbps / 1000), (unsigned)(r.from_upstream_kbps / 100 % 10)));
    row(g, y += kRouterStatusStep, "To upstream",
        Str("%u.%u Mbit/s", (unsigned)(r.to_upstream_kbps / 1000), (unsigned)(r.to_upstream_kbps / 100 % 10)));
    button(g, kRouterStopButtons[0], false);
}

void draw_upstream_wifi(LovyanGFX &g, const ui_model_t &m, const State &s);

UI_NOINLINE void draw_router_run(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    if (m.router.config.up_wifi) {
        draw_upstream_wifi(g, m, s);
    } else {
        draw_router_status(g, m);
    }
}

// Advanced: the wire pairs and loopback. Both drop the link, so they wait for the router to stop.
UI_NOINLINE void draw_advanced(LovyanGFX &g, const ui_model_t &m)
{
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Wire pairs");
    text(g, fonts::DejaVu18, kMuted, kPad, 122, "Loopback");
    const bool idle = m.link.phy_ok && m.loop_state != UI_LOOP_RUNNING;
    for (const Button &b : kPairsButtons) {
        const bool selected = static_cast<int>(b.action) == static_cast<int>(Action::PairsAuto) + m.pairs;
        button(g, b, selected, idle);
    }
    button(g, kLoopButton, false, idle);
    const char *line = "Loopback: this device only.";
    uint32_t color = kMuted;
    Str result("%u of %u frames intact", m.loop_good, m.loop_sent);
    switch (m.loop_state) {
    case UI_LOOP_RUNNING: line = "Testing..."; color = kText; break;
    case UI_LOOP_PASS: line = "Passed: this device works."; color = kGood; break;
    case UI_LOOP_FAIL: line = "Failed: fault in this device."; color = kBad; break;
    default: break;
    }
    text_fit(g, fonts::DejaVu18, color, kPad, 232, kSize - 2 * kPad, line);
    text_fit(g, fonts::DejaVu18, kMuted, kPad, 260, kSize - 2 * kPad,
             m.loop_state == UI_LOOP_PASS || m.loop_state == UI_LOOP_FAIL ? result.s : "Pairs and loopback drop the link.");
}

void seconds(char (&out)[24], uint32_t ms)
{
    if (ms < 60000) {
        snprintf(out, sizeof(out), "%u.%u s", (unsigned)(ms / 1000), (unsigned)(ms / 100 % 10));
    } else {
        duration(out, ms);
    }
}

void milliseconds(char (&out)[24], uint32_t us)
{
    if (us < 10000) {
        snprintf(out, sizeof(out), "%u.%u ms", (unsigned)(us / 1000), (unsigned)(us / 100 % 10));
    } else {
        snprintf(out, sizeof(out), "%u ms", (unsigned)(us / 1000));
    }
}

// Log scale from 0.1 ms to 1 s, so that a normal reply and a very slow one both fit.
int reply_height(uint32_t us, int full)
{
    const float decades = log10f(std::max<uint32_t>(us, 100) / 100.0f);
    return std::min(full, static_cast<int>(decades * full / 4));
}

// Each bar covers one step (PING_BUCKET_US): fastest to slowest reply, with the average marked.
void reply_graph(LovyanGFX &g, const ping_check_t &p, uint64_t now_us, int y, int h)
{
    constexpr int bar = 7;
    constexpr int w = PING_BUCKETS * bar;
    constexpr int x0 = kSize - kPad - w;
    g.fillRect(x0, y, w, h, kPanel);
    static const char *const labels[] = { "1", "10", "100" };
    for (int i = 0; i < 3; i++) {
        const int line = y + h - h * (i + 1) / 4;
        g.drawFastHLine(x0, line, w, kLine);
        text(g, fonts::DejaVu12, kMuted, x0 - 4, line, labels[i], textdatum_t::middle_right);
    }
    text(g, fonts::DejaVu12, kMuted, x0 - 4, y, "ms", textdatum_t::top_right);
    for (int i = 0; i < PING_BUCKETS; i++) {
        const ping_bucket_t *b = ping_check_bucket(&p, now_us, i);
        if (!b) {
            continue;
        }
        const int x = x0 + w - (i + 1) * bar;
        if (b->replies) {
            const int low = reply_height(b->fastest_us, h), high = reply_height(b->slowest_us, h);
            const int avg = reply_height(static_cast<uint32_t>(b->rtt_total_us / b->replies), h);
            g.fillRect(x, y + h - high, bar - 1, std::max(high - low, 2), b->slow ? kWarn : kBar);
            g.fillRect(x, y + h - avg - 1, bar - 1, 3, kText);
        }
        if (b->lost[PING_SMALL] || b->lost[PING_LARGE]) {
            g.fillRect(x, y, bar - 1, 12, kBad);
        }
    }
}

void figure(LovyanGFX &g, int x, const char *label, const char *value, uint32_t color = kText)
{
    text(g, fonts::DejaVu18, kMuted, x, 86, label);
    text(g, fonts::DejaVu24, color, x, 108, value);
}

void draw_results(LovyanGFX &g, const ui_model_t &m, const verdict_t &v)
{
    const ping_check_t &p = m.ping;
    const bool active = ping_check_active(&p), quick = p.mode == PING_QUICK;
    const uint64_t end = active ? m.now_us : p.end_us;
    const ping_bucket_t w = ping_check_recent(&p, end);
    char a[24];
    text_fit(g, fonts::DejaVu24, level_color(v.level), kPad, 54, kSize - 2 * kPad, v.title);

    milliseconds(a, w.replies ? (uint32_t)(w.rtt_total_us / w.replies) : 0);
    figure(g, kPad, "Average", w.replies ? a : "-");
    milliseconds(a, w.slowest_us);
    figure(g, col(1), "Slowest", w.replies ? a : "-", w.slow ? kWarn : kText);
    figure(g, col(2), "Slow replies", Str("%u", (unsigned)w.slow), w.slow ? kWarn : kText);

    // The graph and the lines are packed above the two-way choice (kChoiceY), which the results must not reach.
    reply_graph(g, p, end, 140, 80);
    if (quick && !active && v.level != VERDICT_GOOD) {
        text_fit(g, fonts::DejaVu18, kText, kPad, 224, kSize - 2 * kPad, v.action);
    } else {
        duration(a, (uint32_t)((end - p.start_us) / 1000));
        text(g, fonts::DejaVu18, kMuted, kPad, 224, quick ? "15s ago" : "10m ago");
        text(g, fonts::DejaVu18, kMuted, kSize / 2, 224, Str("%s %s", active ? "running" : "ran", a),
             textdatum_t::top_center);
        text(g, fonts::DejaVu18, kMuted, kSize - kPad, 224, active ? "now" : "end", textdatum_t::top_right);
    }

    if (quick) { // the sizes decide the verdict
        for (int s = 0; s < PING_SIZES; s++) {
            row(g, 248 + 24 * s, s == PING_LARGE ? "Large frames lost" : "Small frames lost",
                Str("%u of %u", (unsigned)p.lost[s], (unsigned)(p.lost[s] + p.answered[s])), p.lost[s] ? kWarn : kText);
        }
        return;
    }
    const uint64_t lost = p.lost[PING_SMALL] + p.lost[PING_LARGE];
    const uint64_t settled = lost + p.answered[PING_SMALL] + p.answered[PING_LARGE];
    duration(a, (uint32_t)((m.now_us - p.last_loss_us) / 1000));
    row(g, 248, "Lost", lost ? Str("%llu of %llu, last %s ago", (unsigned long long)lost, (unsigned long long)settled, a)
                             : Str("0 of %llu", (unsigned long long)settled), lost ? kWarn : kText);
    seconds(a, p.longest_outage_ms);
    row(g, 272, "Outages", Str("%u%s%s, %u link drop%s", (unsigned)p.outage_count, p.outage_count ? ", longest " : "",
                               p.outage_count ? a : "", (unsigned)p.link_drops, p.link_drops == 1 ? "" : "s"),
        p.outage_count || p.link_drops ? kWarn : kText);
}

void draw_intro(LovyanGFX &g, const ui_model_t &m, const verdict_t &v)
{
    text(g, fonts::DejaVu18, kMuted, kPad, 60, "Send check to gateway");
    text(g, fonts::DejaVu18, kText, kSize - kPad, 60, m.gateway[0] ? m.gateway : "-", textdatum_t::top_right);
    verdict_panel(g, 88, 118, v);
    text(g, fonts::DejaVu18, kMuted, kPad, 218, "Quick: 1000 pings in 10 seconds.");
    text(g, fonts::DejaVu18, kMuted, kPad, 242, "Continuous: 10 per second until stopped,");
    text(g, fonts::DejaVu18, kMuted, kPad, 266, "for faults that come and go.");
}

bool in_load(Tab tab) { return tab >= Tab::Load && tab < Tab::Custom; }
bool in_custom(Tab tab) { return tab >= Tab::Custom; }

void mode_bar(LovyanGFX &g, Tab tab)
{
    const Action current = tab == Tab::Check ? Action::ShowCheck : tab == Tab::Load ? Action::ShowLoad : Action::ShowCustom;
    for (const Button &b : kModeButtons) {
        button(g, b, b.action == current);
    }
}

// Only one run at a time.
bool any_active(const ui_model_t &m)
{
    return ping_check_active(&m.ping) || load_active(&m.load) || custom_active(&m.custom);
}

void setting_row(LovyanGFX &g, int y, int h, const char *label, const char *value, bool active)
{
    const int middle = y + h / 2;
    g.fillRoundRect(kPad, y, kSize - 2 * kPad, h, 8, kPanel);
    text(g, fonts::DejaVu18, kMuted, kPad + 12, middle, label, textdatum_t::middle_left);
    text_fit(g, fonts::DejaVu18, active ? kMuted : kText, kSize - kPad - 34, middle, 300, value, textdatum_t::middle_right);
    text(g, fonts::DejaVu18, kMuted, kSize - kPad - 12, middle, active ? "" : ">", textdatum_t::middle_right);
}

// A row that is only shown, so it has no arrow and its value is not dimmed.
void info_row(LovyanGFX &g, int y, const char *label, const char *value, int value_right,
              const lgfx::IFont &font = fonts::DejaVu18)
{
    const int middle = y + kRouterRowH / 2;
    g.fillRoundRect(kPad, y, kSize - 2 * kPad, kRouterRowH, 8, kPanel);
    text(g, fonts::DejaVu18, kMuted, kPad + 12, middle, label, textdatum_t::middle_left);
    text_fit(g, font, kText, value_right, middle, 300, value, textdatum_t::middle_right);
}

// Speed and VLAN: the speed the port offers, and the VLAN it sends in. Grey while the router runs.
UI_NOINLINE void draw_net_settings(LovyanGFX &g, const ui_model_t &m)
{
    const bool router = m.router.on;
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Speed offered");
    for (const Button &b : kSpeedButtons) {
        const bool selected = static_cast<int>(b.action) == static_cast<int>(Action::SpeedAuto) + static_cast<int>(m.speed);
        button(g, b, selected, !router);
    }
    text(g, fonts::DejaVu18, kMuted, kPad, 122, "VLAN we send in");
    const Str vlan = m.vlan ? Str("VLAN %u", m.vlan) : Str("none");
    setting_row(g, kNetVlanY, kNetVlanRow.h, "VLAN", vlan, router);
}

void draw_router_setup(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const bool wifi = s.router.wifi, up_wifi = s.router.up_wifi;
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Router");
    text(g, fonts::DejaVu18, kMuted, kPad + 12, 66, "Serve on", textdatum_t::middle_left);
    button(g, kServeChoice[0], !wifi);
    button(g, kServeChoice[1], wifi);
    text(g, fonts::DejaVu18, kMuted, kPad + 12, 118, "Upstream", textdatum_t::middle_left);
    button(g, kUpstreamChoice[0], !up_wifi);
    button(g, kUpstreamChoice[1], up_wifi);
    // The served side is the network with the access point; otherwise the VLAN, untagged by default.
    if (wifi) {
        info_row(g, kRouterServedY, "Network", m.router.ssid, kSize - kPad - 12);
    } else {
        const Str served = s.router.served ? Str("VLAN %u", (unsigned)s.router.served) : Str("untagged");
        setting_row(g, kRouterServedY, kRouterRowH, "Served side", served, false);
    }
    if (up_wifi) {
        info_row(g, kRouterUpstreamY, "Network", "asked after start", kSize - kPad - 12);
    } else {
        const Str upstream = s.router.upstream ? Str("VLAN %u", (unsigned)s.router.upstream) : Str("untagged");
        setting_row(g, kRouterUpstreamY, kRouterRowH, "Upstream", upstream, false);
    }
    if (wifi) {
        info_row(g, kRouterPasswordY, "Password", m.router.password, kRouterNewButton.x - 12, fonts::DejaVu24);
        button(g, kRouterNewButton, false);
    }
    row(g, 292, "Addresses handed out", "192.168.50.x");
    const char *problem = router_config_error(&s.router);
    if (problem) {
        text(g, fonts::DejaVu18, kWarn, kPad, 316, problem);
    }
    button(g, kRouterStart, false, !problem);
}

// Network names: the font draws printable ASCII only. Anything else, and bytes that are not UTF-8, show as '?'.
// Each character is one byte or one code point, so a name cut at 32 bytes never splits a character.
Str plain(const char *name)
{
    char out[ROUTER_NET_SSID] = {};
    size_t n = 0;
    const unsigned char *p = reinterpret_cast<const unsigned char *>(name);
    while (*p && n < sizeof(out) - 1) {
        const unsigned char c = *p;
        size_t len = 1;
        if (c >= 0xc2 && c <= 0xf4) {
            len = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
        }
        for (size_t i = 1; i < len; i++) {
            if ((p[i] & 0xc0) != 0x80) {
                len = i;
                break;
            }
        }
        out[n++] = len == 1 && c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '?';
        p += len;
    }
    return Str("%s", out);
}

// The end of s that fits in width, so the newest characters of a long entry stay on screen.
void text_end(LovyanGFX &g, const lgfx::IFont &font, uint32_t color, int x, int y, int width, const char *s)
{
    g.setFont(&font);
    size_t start = 0;
    while (s[start] && g.textWidth(s + start) > width) {
        start++;
    }
    text(g, font, color, x, y, s + start);
}

int saved_index(const ui_model_t &m, const char *ssid)
{
    for (int i = 0; i < m.router.saved_count; i++) {
        if (!strcmp(m.router.saved[i], ssid)) {
            return i;
        }
    }
    return -1;
}

// A join was asked for and the router has not moved on from the state it had then.
bool expecting(const State &s, const ui_model_t &m)
{
    return s.wifi_expect && m.now_ms - s.wifi_expect_ms < static_cast<uint32_t>(kJoinWaitMs)
           && m.router.wifi_state == s.wifi_expect_state;
}

bool failed_join(const ui_model_t &m)
{
    return m.router.wifi_state == ROUTER_WIFI_WRONG_PASSWORD || m.router.wifi_state == ROUTER_WIFI_NOT_FOUND;
}

// The network the keyboard is for: the one picked from the list. A failure of an earlier join only applies to
// the keyboard that was opened for that network.
const char *keys_name(const State &s, const ui_model_t &m)
{
    return s.tab == Tab::RouterKeys || !failed_join(m) ? s.wifi_ssid : m.router.joined_ssid;
}

// The list page, or the first one when a scan returned fewer networks than the page was.
int net_page(const State &s, const ui_model_t &m)
{
    return s.page * kNetsPerPage < static_cast<int>(m.router.net_count) ? s.page : 0;
}

// Which Wi-Fi upstream screen shows. The model lags the taps by up to 100 ms, so the screen the user has
// just asked for (the list after Change network, the join after Join) wins over the state until it changes.
enum class WifiView { Status, Running, Joining, List, Saved, Keys };

// The screen for the given tab: the keyboard the user picked a network on stays up while the router is joined.
WifiView wifi_view_on(const State &s, const ui_model_t &m, Tab tab)
{
    const router_wifi_state_t w = m.router.wifi_state;
    if (m.router.state == ROUTER_STARTING || m.router.state == ROUTER_NO_WIFI) {
        return WifiView::Status;
    }
    if (tab == Tab::RouterSaved) {
        return WifiView::Saved;
    }
    if (tab == Tab::RouterNets) {
        return WifiView::List;
    }
    if (expecting(s, m)) {
        return WifiView::Joining;
    }
    if (tab == Tab::RouterKeys || failed_join(m)) {
        return WifiView::Keys;
    }
    if (w == ROUTER_WIFI_JOINING) {
        return WifiView::Joining;
    }
    if (w == ROUTER_WIFI_JOINED || w == ROUTER_WIFI_REJOINING) {
        return WifiView::Running;
    }
    return WifiView::List;
}

WifiView wifi_view(const State &s, const ui_model_t &m)
{
    return wifi_view_on(s, m, s.tab);
}

// Rescan does something only while the router is picking a network (router_join_rescan_keep).
bool rescan_works(const ui_model_t &m)
{
    return m.router.wifi_state == ROUTER_WIFI_PICK;
}

// More is grey when the list has one page; Rescan is grey unless it works.
UI_NOINLINE bool net_button_enabled(const Button &b, const ui_model_t &m)
{
    if (b.action == Action::More) {
        return m.router.net_count > kNetsPerPage;
    }
    return b.action != Action::RouterWifiRescan || rescan_works(m);
}

Button saved_up(int i)
{
    return { 330, kNetY + i * kNetStep, 56, kNetH, "Up", Action::RouterWifiUp };
}

Button saved_forget(int i)
{
    return { 392, kNetY + i * kNetStep, 72, kNetH, "Forget", Action::RouterWifiForget };
}

// The keyboard: lower case, upper case and symbols. Page 2 holds the digits and every other printable character.
enum class Key : uint8_t { Char, Shift, Numbers, Letters, Space, Delete };
struct Cell {
    int x, y, w, h;
    Key kind;
    char ch;
};
constexpr const char *kKeyRows[3][5] = {
    { "qwertyuiop", "asdfghjkl", "zxcvbnm", nullptr, nullptr },
    { "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM", nullptr, nullptr },
    { "1234567890", "!\"#$%&'()*", "+,-./:;<=>", "?@[\\]^_`{|", "}~" },
};

// Calls f with each key of a page: the letter rows centred, then the control row.
template <typename F>
void each_key(uint8_t page, F &&f)
{
    for (int r = 0; r < 5 && kKeyRows[page][r]; r++) {
        const char *row = kKeyRows[page][r];
        const int len = static_cast<int>(strlen(row));
        for (int i = 0; i < len; i++) {
            f(Cell { kPad + (10 - len) * kWifiKeyStep / 2 + i * kWifiKeyStep, kWifiKeyY + r * kWifiKeyRowStep,
                     kWifiKeyStep - 8, kWifiKeyH, Key::Char, row[i] });
        }
    }
    const int y = kWifiControlY, two = 2 * kWifiKeyStep - 8, four = 4 * kWifiKeyStep - 8;
    if (page == 2) {
        f(Cell { kPad, y, two, kWifiKeyH, Key::Letters, 0 });
        f(Cell { kPad + 2 * kWifiKeyStep, y, two, kWifiKeyH, Key::Shift, 0 });
    } else {
        f(Cell { kPad, y, two, kWifiKeyH, Key::Shift, 0 });
        f(Cell { kPad + 2 * kWifiKeyStep, y, two, kWifiKeyH, Key::Numbers, 0 });
    }
    f(Cell { kPad + 4 * kWifiKeyStep, y, four, kWifiKeyH, Key::Space, ' ' });
    f(Cell { kPad + 8 * kWifiKeyStep, y, two, kWifiKeyH, Key::Delete, 0 });
}

void draw_keyboard(LovyanGFX &g, uint8_t page)
{
    each_key(page, [&g, page](const Cell &c) {
        char one[2] = { c.ch, 0 };
        const char *label = one;
        switch (c.kind) {
        case Key::Char: break;
        case Key::Shift: label = page == 1 ? "abc" : "ABC"; break;
        case Key::Numbers: label = "123"; break;
        case Key::Letters: label = "abc"; break;
        case Key::Space: label = "space"; break;
        case Key::Delete: label = "Delete"; break;
        }
        button(g, Button { c.x, c.y, c.w, c.h, label, Action::None }, false);
    });
}

UI_NOINLINE void draw_keys(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    text_fit(g, fonts::DejaVu18, kMuted, kPad, 8, kSize - 2 * kPad, Str("Password for %s", plain(keys_name(s, m)).s));
    if (failed_join(m) && !strcmp(m.router.joined_ssid, keys_name(s, m))) {
        const bool missing = m.router.wifi_state == ROUTER_WIFI_NOT_FOUND;
        text(g, fonts::DejaVu18, kBad, kPad, 30, missing ? "Network not found" : "Wrong password");
    }
    text_end(g, fonts::DejaVu24, kText, kPad, 48, kSize - 2 * kPad, Str("%s_", s.wifi_password));
    draw_keyboard(g, s.keys_page);
    button(g, kKeysJoin, false, strlen(s.wifi_password) >= 8);
}

UI_NOINLINE void draw_nets(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const ui_router_t &r = m.router;
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Wi-Fi networks, 2.4 GHz");
    if (!r.net_count) {
        text(g, fonts::DejaVu18, kText, kPad, 56, "No networks in range yet.");
        text(g, fonts::DejaVu18, kText, kPad, 84, "Scanning again every 10 seconds.");
    }
    const unsigned first = net_page(s, m) * kNetsPerPage;
    for (unsigned i = 0; i < kNetsPerPage && first + i < r.net_count; i++) {
        const router_net_t &n = r.nets[first + i];
        const int y = kNetY + static_cast<int>(i) * kNetStep;
        const bool unsupported = n.security == ROUTER_NET_UNSUPPORTED;
        const bool saved = saved_index(m, n.ssid) >= 0;
        g.fillRoundRect(kPad, y, kSize - 2 * kPad, kNetH, 8, kPanel);
        text_fit(g, fonts::DejaVu18, unsupported ? kMuted : kText, kPad + 12, y + kNetH / 2, 220, plain(n.ssid).s,
                 textdatum_t::middle_left);
        const char *tag = unsupported ? "not supported" : saved ? "saved" : n.security == ROUTER_NET_PASSWORD_NEEDED ? "lock" : "";
        text(g, fonts::DejaVu18, kMuted, kSize - kPad - 12, y + kNetH / 2, Str("%s  %s", router_signal(n.rssi), tag),
             textdatum_t::middle_right);
    }
    for (const Button &b : kNetsButtons) {
        button(g, b, false, net_button_enabled(b, m));
    }
    button(g, kRouterStopButtons[0], false);
}

UI_NOINLINE void draw_saved(LovyanGFX &g, const ui_model_t &m)
{
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Saved networks, in the order they are tried");
    for (int i = 0; i < m.router.saved_count; i++) {
        const int y = kNetY + i * kNetStep;
        g.fillRoundRect(kPad, y, kSize - 2 * kPad, kNetH, 8, kPanel);
        text_fit(g, fonts::DejaVu18, kText, kPad + 12, y + kNetH / 2, 280, plain(m.router.saved[i]).s,
                 textdatum_t::middle_left);
        button(g, saved_up(i), false, i > 0);
        button(g, saved_forget(i), false);
    }
}

// The bottom of the joined and joining screens: the Change network row, then the full-width Stop.
UI_NOINLINE void draw_change_and_stop(LovyanGFX &g)
{
    setting_row(g, kChangeRow.y, kChangeRow.h, kChangeRow.label, "", false);
    button(g, kRouterStopButtons[0], false);
}

UI_NOINLINE void draw_wifi_running(LovyanGFX &g, const ui_model_t &m)
{
    const ui_router_t &r = m.router;
    {
        uint32_t color = kGood;
        Str headline = router_headline(r, color);
        if (r.wifi_state == ROUTER_WIFI_REJOINING) {
            headline = Str("Wi-Fi lost, rejoining");
            color = kWarn;
        }
        draw_headline(g, headline, color);
        int y = kRouterStatusY;
        row(g, y, "Served", router_vlan(r.config.served, r.served_ip));
        row(g, y += kRouterStatusStep, "Wi-Fi", plain(r.joined_ssid).s);
        row(g, y += kRouterStatusStep, "Signal", router_signal(r.rssi));
        row(g, y += kRouterStatusStep, "Upstream", r.upstream_ip[0] ? r.upstream_ip : "-");
        row(g, y += kRouterStatusStep, "Clients", Str("%u", r.clients));
        row(g, y += kRouterStatusStep, "From upstream",
            Str("%u.%u Mbit/s", (unsigned)(r.from_upstream_kbps / 1000), (unsigned)(r.from_upstream_kbps / 100 % 10)));
        row(g, y += kRouterStatusStep, "To upstream",
            Str("%u.%u Mbit/s", (unsigned)(r.to_upstream_kbps / 1000), (unsigned)(r.to_upstream_kbps / 100 % 10)));
        draw_change_and_stop(g);
    }
}

UI_NOINLINE void draw_wifi_joining(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const char *name = expecting(s, m) ? s.wifi_ssid : m.router.joined_ssid;
    text_fit(g, fonts::DejaVu24, kText, kPad, 16, kSize - 2 * kPad, Str("Joining %s", plain(name).s));
    draw_change_and_stop(g);
}

// The Wi-Fi upstream screens, in the order wifi_view() decides.
void draw_upstream_wifi(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    switch (wifi_view(s, m)) {
    case WifiView::Status: {
        uint32_t color = kWarn;
        draw_headline(g, router_headline(m.router, color), color);
        button(g, kRouterStopButtons[0], false);
        return;
    }
    case WifiView::Running: draw_wifi_running(g, m); return;
    case WifiView::Joining: draw_wifi_joining(g, m, s); return;
    case WifiView::List: draw_nets(g, m, s); return;
    case WifiView::Saved: draw_saved(g, m); return;
    case WifiView::Keys: draw_keys(g, m, s); return;
    }
}

// Full screen code to join the Wi-Fi network. Only while it is really up.
void draw_router_qr(LovyanGFX &g, const ui_model_t &m)
{
    g.fillScreen(TFT_WHITE);
    draw_join_code(g, m, 0, 0, kSize, 4);
}

void draw_check(LovyanGFX &g, const ui_model_t &m)
{
    const ping_check_t &p = m.ping;
    const bool active = ping_check_active(&p), busy = !active && any_active(m);
    verdict_t v = ping_check_verdict(&p, m.now_us);
    if (!active && !m.send_ready && p.state != PING_LINK_LOST) {
        v = { VERDICT_WARN, "Can't start yet", "There is no link or no IP address.", "See Network." };
    } else if (busy) {
        v = { VERDICT_WARN, load_active(&m.load) ? "Load is running" : "Custom packets running", "That would spoil this check.", "Stop that first." };
    }
    if (p.sent && !busy) {
        draw_results(g, m, v);
    } else {
        draw_intro(g, m, v);
    }

    for (Button b : kCheckButtons) {
        const bool start = b.action == Action::PingStart;
        if (start && active) {
            b.label = "Stop";
        }
        button(g, b, !start && static_cast<int>(b.action) == static_cast<int>(Action::PingQuick) + m.ping_mode,
               start ? active || (m.send_ready && !busy) : !active);
    }
}

Str ip_text(const uint8_t ip[4]) { return Str("%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]); }

Str target_text(const load_config_t &c, const char *gateway)
{
    switch (c.to) {
    case LOAD_TO_DEVICE: return ip_text(c.ip);
    case LOAD_TO_MULTICAST: return Str("Multicast 239.255.0.1");
    case LOAD_TO_BROADCAST: return Str("Broadcast");
    default: return Str("Gateway %s", gateway);
    }
}

Str time_text(uint16_t seconds)
{
    return seconds == LOAD_UNTIL_STOPPED ? Str("Until stopped")
           : seconds % 60 ? Str("%u seconds", seconds) : Str("%u minutes", seconds / 60);
}

const char *packet_text(load_packet_t p)
{
    return p == LOAD_UDP ? "UDP, port 9" : p == LOAD_PING ? "Ping" : "Test frame";
}

// The line under the settings: what will happen, is happening, or happened.
void load_message(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const char *line = "This can slow down your network.";
    uint32_t color = kMuted;
    if (load_active(&m.load)) {
        line = m.load.state == LOAD_RESOLVING ? "Looking for the target..." : "Sending...";
        color = kText;
    } else if (any_active(m)) {
        line = ping_check_active(&m.ping) ? "Stop the check first." : "Stop the custom packets first.";
        color = kWarn;
    } else if (!m.send_ready) {
        line = m.load.state == LOAD_LINK_LOST ? "Stopped: the link dropped." : "No link or no IP address. See Network.";
        color = kWarn;
    } else if (s.confirm) {
        line = s.load.to == LOAD_TO_BROADCAST ? "Every device on this network will get this." : "Many devices may get this.";
        color = kWarn;
    } else if (m.load.state == LOAD_LINK_LOST) {
        line = "Stopped: the link dropped.";
        color = kWarn;
    } else if (m.load.state == LOAD_NO_TARGET) {
        line = "The target didn't answer (ARP).";
        color = kWarn;
    } else if (load_to_group(s.load.to)) {
        line = "Reaches many devices at once.";
        color = kWarn;
    }
    text_fit(g, fonts::DejaVu18, color, kPad, 238, kSize - 2 * kPad, line);
}

void draw_load(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const load_run_t &l = m.load;
    const bool active = load_active(&l);
    const load_config_t &c = active ? l.config : s.load;
    const Str values[] = {
        target_text(c, m.gateway), Str("%s", packet_text(c.packet)), Str("%u bytes", c.size), Str("%u%%", c.percent),
        time_text(c.seconds),
    };
    static const char *const labels[] = { "To", "Packet", "Size", "Rate", "Time" };
    static_assert(std::size(labels) == std::size(kLoadRows) && std::size(values) == std::size(kLoadRows));
    for (int i = 0; i < static_cast<int>(std::size(kLoadRows)); i++) {
        setting_row(g, kLoadRowY + i * kLoadRowStep, kLoadRowStep - 4, labels[i], values[i], active);
    }
    load_message(g, m, s);

    if (l.link_kbps) {
        const uint32_t got = load_achieved_kbps(&l), asked = load_asked_kbps(&l);
        row(g, 264, active ? "Sending" : "Sent at", Str("%u.%u of %u.%u Mbit/s", (unsigned)(got / 1000), (unsigned)(got / 100 % 10),
                                                    (unsigned)(asked / 1000), (unsigned)(asked / 100 % 10)),
            !active && got < asked - asked / 20 ? kWarn : kText);
        const uint64_t us = (active ? m.now_us : l.end_us) - l.start_us;
        const uint64_t limit = l.config.seconds * UINT64_C(1000000);
        const bool endless = l.config.seconds == LOAD_UNTIL_STOPPED;
        char t[24];
        duration(t, (uint32_t)((active && !endless ? (us < limit ? limit - us : 0) : us) / 1000));
        row(g, 288, "Frames", Str(!active ? "%llu in %s" : endless ? "%llu, for %s" : "%llu, %s left", (unsigned long long)l.sent, t));
        if (l.config.packet == LOAD_PING) {
            row(g, 312, "Answered", Str("%llu", (unsigned long long)l.answered));
        }
    }
    Button b = kWideStart;
    b.label = active ? "Stop" : s.confirm ? "Tap again to send" : "Start";
    button(g, b, s.confirm && !active, active || (m.send_ready && !any_active(m)));
}

Str mac_text(const uint8_t m[6]) { return Str("%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]); }

bool is_broadcast(const custom_config_t &c)
{
    return !c.to_gateway && std::all_of(c.mac, c.mac + 6, [](uint8_t b) { return b == 0xff; });
}

const char *fill_text(const custom_config_t &c)
{
    return c.data_len ? "Exact bytes" : c.fill == FILL_ZEROS ? "All zeros" : c.fill == FILL_ONES ? "All ones" : "Number pattern";
}

bool custom_ready(const ui_model_t &m, const custom_config_t &c)
{
    return (c.to_gateway ? m.send_ready : m.link_ready) && !any_active(m) && !custom_config_error(&c);
}

void custom_message(LovyanGFX &g, const ui_model_t &m, const custom_config_t &c)
{
    const custom_run_t &r = m.custom;
    const char *problem = custom_config_error(&c);
    char t[24];
    duration(t, (c.count - 1) / std::max<uint32_t>(c.rate, 1) * 1000);
    const Str takes("Takes %s.", t);
    const char *line = c.count > c.rate ? takes.s : "";
    uint32_t color = kWarn;
    if (custom_active(&r)) {
        line = r.state == LOAD_RESOLVING ? "Looking for the target..." : "Sending...";
        color = kText;
    } else if (any_active(m)) {
        line = ping_check_active(&m.ping) ? "Stop the check first." : "Stop the load first.";
    } else if (r.state == LOAD_LINK_LOST) {
        line = "Stopped: the link dropped.";
    } else if (!m.link_ready) {
        line = "No link. See Network.";
    } else if (c.to_gateway && !m.send_ready) {
        line = "No IP address yet. A MAC address works.";
    } else if (problem) {
        line = problem;
    } else if (r.state == LOAD_NO_TARGET) {
        line = "The target didn't answer (ARP).";
    } else if (custom_to_group(&c)) {
        line = is_broadcast(c) ? "Every device on this network will get this." : "Many devices may get this.";
    } else {
        color = kMuted;
    }
    text_fit(g, fonts::DejaVu18, color, kPad, 288, kSize - 2 * kPad, line);
}

void draw_custom(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const custom_run_t &r = m.custom;
    const bool active = custom_active(&r);
    const custom_config_t &c = active ? r.config : s.custom;
    const Str values[] = {
        c.to_gateway ? Str("Gateway %s", m.gateway) : is_broadcast(c) ? Str("Broadcast") : mac_text(c.mac),
        c.vlan ? Str("%u", c.vlan) : m.vlan ? Str("%u, as the port", m.vlan) : Str("none"),
        Str("0x%04X", c.type), Str("%u bytes", c.size), Str("%u per second", c.rate), Str("%u", (unsigned)c.count),
        Str("%s", fill_text(c)),
    };
    static const char *const labels[] = { "To", "VLAN", "Type", "Size", "Rate", "Count", "Fill" };
    static_assert(std::size(labels) == std::size(kCustomRows) && std::size(values) == std::size(kCustomRows));
    for (int i = 0; i < static_cast<int>(std::size(kCustomRows)); i++) {
        setting_row(g, kCustomRowY + i * kCustomRowStep, kCustomRowStep - 3, labels[i], values[i], active);
    }
    custom_message(g, m, c);
    if (r.state != LOAD_IDLE) {
        row(g, 314, "Sent", Str("%u of %u", (unsigned)r.sent, (unsigned)r.config.count),
            !active && r.sent < r.config.count ? kWarn : kText);
    }
    Button b = kWideStart;
    b.label = active ? "Stop" : "Start";
    button(g, b, false, active || custom_ready(m, s.custom));
}

struct Option {
    Str label;
    bool selected;
    bool enabled;
};

int option_count(const State &s, const ui_model_t &m)
{
    switch (s.tab) {
    case Tab::PickTarget: return 4;
    case Tab::PickPacket: return 3;
    case Tab::PickSize: return std::size(kSizes);
    case Tab::PickRate: return std::size(kRates);
    case Tab::PickTime: return std::size(kTimes);
    case Tab::CustomTo: return 4;
    case Tab::CustomFill: return 3;
    case Tab::PickDevice:
    case Tab::CustomDevice: return std::clamp(m.devices.count - s.page * kDevicesPerPage, 0, kDevicesPerPage);
    default: return 0;
    }
}

Option option(const State &s, const ui_model_t &m, int i)
{
    const load_config_t &c = s.load;
    const custom_config_t &u = s.custom;
    switch (s.tab) {
    case Tab::CustomTo: {
        static const char *const names[] = { "Gateway", "One device...", "Broadcast: every device", "Type a MAC address..." };
        return { Str("%s", names[i]), (i == 0 && u.to_gateway) || (i == 2 && is_broadcast(u)), true };
    }
    case Tab::CustomFill: {
        static const char *const names[] = { "Number pattern: 00 01 02 ...", "All zeros", "All ones" };
        return { Str("%s", names[i]), u.fill == i, true };
    }
    case Tab::PickTarget: {
        static const char *const names[] = { "Gateway", "One device...", "Multicast 239.255.0.1", "Broadcast: every device" };
        return { Str("%s", names[i]), c.to == i, true };
    }
    case Tab::PickPacket: {
        static const char *const names[] = { "Test frame, type 0x88B5", "UDP, port 9 (discard)", "Ping, one device only" };
        return { Str("%s", names[i]), c.packet == i, i != LOAD_PING || !load_to_group(c.to) };
    }
    case Tab::PickSize: return { Str("%u bytes", kSizes[i]), c.size == kSizes[i], true };
    case Tab::PickRate: return { Str("%u%%", kRates[i]), c.percent == kRates[i], true };
    case Tab::PickTime: return { time_text(kTimes[i]), c.seconds == kTimes[i], true };
    default: {
        const device_t &d = m.devices.items[s.page * kDevicesPerPage + i];
        return { Str("%u.%u.%u.%u   %02x:%02x:%02x:%02x:%02x:%02x", d.ip[0], d.ip[1], d.ip[2], d.ip[3],
                     d.mac[0], d.mac[1], d.mac[2], d.mac[3], d.mac[4], d.mac[5]),
                 s.tab == Tab::CustomDevice ? !u.to_gateway && !memcmp(u.mac, d.mac, 6)
                                            : c.to == LOAD_TO_DEVICE && !memcmp(c.ip, d.ip, 4), true };
    }
    }
}

void draw_pick(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const char *title = "Devices heard on this network";
    switch (s.tab) {
    case Tab::PickTarget: case Tab::CustomTo: title = "Send to"; break;
    case Tab::PickPacket: title = "Packet"; break;
    case Tab::PickSize: title = "Size on the wire"; break;
    case Tab::PickRate: title = "Share of the link's speed"; break;
    case Tab::PickTime: title = "How long to send"; break;
    case Tab::CustomFill: title = "Fill the packet with"; break;
    default: break;
    }
    text(g, fonts::DejaVu18, kMuted, kPad, 14, title);
    const int n = option_count(s, m);
    for (int i = 0; i < n; i++) {
        const Option o = option(s, m, i);
        const Button b = { kPad, kOptionY + i * kOptionStep, kSize - 2 * kPad, kOptionStep - 6, o.label, Action::None };
        button(g, b, o.selected, o.enabled);
    }
    const bool devices = s.tab == Tab::PickDevice || s.tab == Tab::CustomDevice;
    if (devices && !n) {
        text(g, fonts::DejaVu18, kText, kPad, 56, "None heard yet. Devices show up");
        text(g, fonts::DejaVu18, kText, kPad, 84, "as they talk; this doesn't scan.");
    }
    if (devices) { // the other pickers have no buttons: the header's Back is their way out
        for (Button b : kPickButtons) {
            if (b.action == Action::TypeIp && s.tab == Tab::CustomDevice) {
                b.label = "Type MAC";
            }
            button(g, b, false, b.action != Action::More || m.devices.count > kDevicesPerPage);
        }
    }
}

struct Keypad {
    const char *title;
    const char *keys; // a space leaves a gap
    int columns;
    size_t max_length;
};

Keypad keypad(Tab tab)
{
    static constexpr char kDigits[] = "123456789 0", kHex[] = "0123456789ABCDEF";
    switch (tab) {
    case Tab::CustomMac: return { "MAC address", kHex, 4, 12 };
    case Tab::PortVlan: return { "VLAN: 1-4094, or empty for none", kDigits, 3, 4 };
    case Tab::CustomVlan: return { "VLAN: 1-4094, or empty for default", kDigits, 3, 4 };
    case Tab::CustomType: return { "Type: 0600-FFFF", kHex, 4, 4 };
    case Tab::CustomSize: return { "Bytes on the wire: 64-1518", kDigits, 3, 4 };
    case Tab::CustomRate: return { "Packets per second: 1-1000", kDigits, 3, 4 };
    case Tab::CustomCount: return { "Packets to send: 1-600000", kDigits, 3, 6 };
    case Tab::RouterServed: return { "Served VLAN: 1-4094, empty: untagged", kDigits, 3, 4 };
    case Tab::RouterUpstream: return { "Upstream VLAN: 1-4094, empty: untagged", kDigits, 3, 4 };
    default: return { "IP address of one device", "123456789.0", 3, 15 };
    }
}

Button key(const Keypad &k, int i)
{
    const int step = (kSize - 2 * kPad + 8) / k.columns;
    return { kPad + i % k.columns * step, kKeyY + i / k.columns * kKeyStep, step - 8, kKeyStep - 8, nullptr, Action::None };
}

// Puts what was typed into the settings and goes back to them. False, changing nothing, if it isn't allowed.
bool accept_entry(State &s)
{
    if (s.tab == Tab::EnterIp) {
        uint8_t ip[4];
        if (!load_parse_ip(s.entry, ip)) {
            return false;
        }
        load_set_target(&s.load, LOAD_TO_DEVICE);
        memcpy(s.load.ip, ip, 4);
        s.tab = Tab::Load;
        return true;
    }
    custom_config_t &c = s.custom;
    const unsigned v = strtoul(s.entry, nullptr, s.tab == Tab::CustomType ? 16 : 10);
    const auto within = [v](unsigned low, unsigned high) { return v >= low && v <= high; };
    switch (s.tab) {
    case Tab::PortVlan:
        if (s.entry[0] && !within(1, VLAN_MAX)) {
            return false;
        }
        s.vlan = v;
        s.tab = s.vlan_back;
        return true;
    case Tab::RouterServed:
    case Tab::RouterUpstream:
        if (s.entry[0] && !within(1, VLAN_MAX)) {
            return false;
        }
        (s.tab == Tab::RouterServed ? s.router.served : s.router.upstream) = v;
        s.tab = Tab::Router;
        return true;
    case Tab::CustomMac: {
        uint8_t mac[6];
        if (!custom_parse_mac(s.entry, mac) || std::all_of(mac, mac + 6, [](uint8_t b) { return !b; })) {
            return false;
        }
        memcpy(c.mac, mac, 6);
        c.to_gateway = false;
        break;
    }
    case Tab::CustomVlan:
        if (s.entry[0] && !within(1, VLAN_MAX)) {
            return false;
        }
        c.vlan = v;
        break;
    case Tab::CustomType:
        if (!within(0x600, 0xffff)) {
            return false;
        }
        c.type = v;
        break;
    case Tab::CustomSize:
        if (!within(FRAME_SMALL, FRAME_LARGE)) {
            return false;
        }
        c.size = v;
        break;
    case Tab::CustomRate:
        if (!within(1, CUSTOM_MAX_RATE)) {
            return false;
        }
        c.rate = v;
        break;
    case Tab::CustomCount:
        if (!within(1, CUSTOM_MAX_COUNT)) {
            return false;
        }
        c.count = v;
        break;
    default:
        return false;
    }
    s.tab = Tab::Custom;
    return true;
}

void draw_entry(LovyanGFX &g, const State &s)
{
    const Keypad k = keypad(s.tab);
    State would = s;
    const bool valid = accept_entry(would);
    text(g, fonts::DejaVu18, kMuted, kPad, 14, k.title);
    char shown[24];
    size_t n = 0;
    for (size_t i = 0; s.entry[i]; i++) {
        if (s.tab == Tab::CustomMac && i && i % 2 == 0) {
            shown[n++] = ':';
        }
        shown[n++] = s.entry[i];
    }
    shown[n] = 0;
    text(g, fonts::DejaVu24, valid ? kGood : kText, kPad, 42, Str("%s_", shown));
    for (int i = 0; k.keys[i]; i++) {
        if (k.keys[i] != ' ') {
            const char label[2] = { k.keys[i], 0 };
            Button b = key(k, i);
            b.label = label;
            button(g, b, false);
        }
    }
    for (const Button &b : kEntryButtons) {
        button(g, b, false, b.action != Action::Accept || valid);
    }
}

void draw_log(LovyanGFX &g, const ui_model_t &m)
{
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Link events and ping outages, newest first");
    if (!link_monitor_event(&m.link, 0) && !ping_check_outage(&m.ping, 0)) {
        text(g, fonts::DejaVu24, kText, kPad, 48, "Nothing yet");
        return;
    }
    int events = 0, outages = 0;
    for (int i = 0; i < 10; i++) {
        const link_event_t *e = link_monitor_event(&m.link, events);
        const ping_outage_t *o = ping_check_outage(&m.ping, outages);
        const int y = 48 + i * 35;
        char age[24];
        if (o && (!e || m.now_ms - o->start_ms <= m.now_ms - e->time_ms)) {
            outages++;
            char length[24];
            seconds(length, o->length_ms);
            duration(age, m.now_ms - o->start_ms);
            text(g, fonts::DejaVu18, kWarn, kPad, y, "No replies");
            text(g, fonts::DejaVu18, kText, 150, y, o->ongoing ? Str("%s so far", length) : Str("for %s", length));
            text(g, fonts::DejaVu18, kMuted, kSize - kPad, y, Str("%s ago", age), textdatum_t::top_right);
            continue;
        }
        if (!e) {
            break;
        }
        events++;
        duration(age, m.now_ms - e->time_ms);
        const char *what = "Up";
        uint32_t color = kGood;
        if (e->type == LINK_EV_DOWN) {
            what = e->expected ? "Down (mode change)" : "Down";
            color = e->expected ? kMuted : kBad;
        } else if (e->type == LINK_EV_GLITCH) {
            what = "Brief drop";
            color = e->expected ? kMuted : kWarn;
        }
        text(g, fonts::DejaVu18, color, kPad, y, what);
        if (!e->expected) {
            text(g, fonts::DejaVu18, kText, 150, y, mode_name(e->speed_100, e->full_duplex));
        }
        text(g, fonts::DejaVu18, kMuted, kSize - kPad, y, Str("%s ago", age), textdatum_t::top_right);
    }
}

// Traffic: the hosts heard by ARP, the VLANs of tagged frames, and the broadcast, ARP and DHCP counts. Listen only.
constexpr Button kTrafficButtons[] = {
    { col(0), 6, kThird, 42, "Hosts", Action::ShowHosts },
    { col(1), 6, kThird, 42, "VLANs", Action::ShowVlans },
    { col(2), 6, kThird, 42, "Traffic", Action::ShowRates },
};
constexpr Button kTrafficMore = { kPad, kBottomY, kSize - 2 * kPad, 60, "More", Action::More };
constexpr int kTrafficTop = 54; // the first line below the buttons
constexpr int kHostsPerPage = 5, kHostStep = 50;
constexpr int kVlansPerPage = 8, kVlanStep = 34;
constexpr int kVlanCountX = 140; // the frame count starts here; the age ends at the right edge
constexpr int kLineStep = 24;

int traffic_count(const State &s, const ui_model_t &m)
{
    return s.tab == Tab::TrafficVlans ? m.port.vlan_count : m.port.hosts.count;
}

int traffic_per_page(const State &s) { return s.tab == Tab::TrafficVlans ? kVlansPerPage : kHostsPerPage; }

// The page of hosts or VLANs, or the first when the list is shorter than the page was. Draw, tap and settle use it.
int traffic_page(const State &s, const ui_model_t &m)
{
    return s.page * traffic_per_page(s) < traffic_count(s, m) ? s.page : 0;
}

bool in_traffic(Tab tab) { return tab == Tab::Traffic || tab == Tab::TrafficVlans || tab == Tab::TrafficRates; }

Tab traffic_tab(Action a) { return a == Action::ShowHosts ? Tab::Traffic : a == Action::ShowVlans ? Tab::TrafficVlans : Tab::TrafficRates; }

void draw_traffic_bar(LovyanGFX &g, Tab tab)
{
    for (const Button &b : kTrafficButtons) {
        button(g, b, traffic_tab(b.action) == tab);
    }
}

// The address of a host with this MAC, else the MAC itself.
Str sender_name(const port_stats_t &p, const uint8_t mac[6])
{
    for (int i = 0; i < p.hosts.count; i++) {
        if (!memcmp(p.hosts.items[i].mac, mac, 6)) {
            return ip_text(p.hosts.items[i].ip);
        }
    }
    return mac_text(mac);
}

// A host: its address and age, then its MAC and the marks: gateway, and DHCP for the server heard.
UI_NOINLINE void draw_host(LovyanGFX &g, const ui_model_t &m, const device_t &d, int y)
{
    char age[24], marks[24] = "";
    duration(age, port_age_ms(d.seen_ms, m.now_ms));
    if (m.gateway[0] && !strcmp(ip_text(d.ip), m.gateway)) {
        strcat(marks, "gateway");
    }
    if (m.port.dhcp_server[0] && !memcmp(d.ip, m.port.dhcp_server, 4)) {
        strcat(marks, marks[0] ? ", DHCP" : "DHCP");
    }
    text(g, fonts::DejaVu18, kText, kPad, y, ip_text(d.ip));
    text(g, fonts::DejaVu18, kMuted, kSize - kPad, y, Str("%s ago", age), textdatum_t::top_right);
    text(g, fonts::DejaVu18, kMuted, kPad, y + kLineStep, mac_text(d.mac));
    text(g, fonts::DejaVu18, kAccent, kSize - kPad, y + kLineStep, marks, textdatum_t::top_right);
}

UI_NOINLINE void draw_hosts(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const int count = m.port.hosts.count;
    if (!count) {
        text(g, fonts::DejaVu18, kText, kPad, kTrafficTop, "No devices heard yet.");
        text(g, fonts::DejaVu18, kMuted, kPad, kTrafficTop + kLineStep, "Hosts appear as their ARP traffic is seen.");
        return;
    }
    const int page = traffic_page(s, m);
    const int first = page * kHostsPerPage, last = std::min(count, first + kHostsPerPage);
    for (int i = first; i < last; i++) {
        draw_host(g, m, m.port.hosts.items[i], kTrafficTop + (i - first) * kHostStep);
    }
    if (count > kHostsPerPage) {
        button(g, kTrafficMore, false);
    }
}

// One VLAN on one line: its number, its frame count and its age.
UI_NOINLINE void draw_vlan(LovyanGFX &g, const ui_model_t &m, const port_vlan_t &v, int y)
{
    char age[24];
    duration(age, port_age_ms(v.seen_ms, m.now_ms));
    text(g, fonts::DejaVu18, kAccent, kPad, y, Str("VLAN %u", (unsigned)v.vlan));
    text(g, fonts::DejaVu18, kText, kVlanCountX, y, Str("%u frames", (unsigned)v.frames));
    text(g, fonts::DejaVu18, kMuted, kSize - kPad, y, Str("%s ago", age), textdatum_t::top_right);
}

UI_NOINLINE void draw_vlans(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    const port_stats_t &p = m.port;
    if (!p.vlan_count) {
        text(g, fonts::DejaVu18, kText, kPad, kTrafficTop, "No tagged frames.");
        text(g, fonts::DejaVu18, kMuted, kPad, kTrafficTop + kLineStep, "An access port shows none.");
        return;
    }
    const int first = traffic_page(s, m) * kVlansPerPage, last = std::min<int>(p.vlan_count, first + kVlansPerPage);
    for (int i = first; i < last; i++) {
        draw_vlan(g, m, p.vlans[i], kTrafficTop + 6 + (i - first) * kVlanStep);
    }
    if (p.vlan_count > kVlansPerPage) {
        button(g, kTrafficMore, false);
    }
}

UI_NOINLINE void draw_senders(LovyanGFX &g, const ui_model_t &m, int y)
{
    port_sender_t top[PORT_TOP];
    const size_t n = port_stats_top(&m.port, top);
    text(g, fonts::DejaVu18, kMuted, kPad, y, "Biggest broadcast senders");
    if (!n) {
        text(g, fonts::DejaVu18, kText, kPad, y + kLineStep, "None yet");
    }
    for (size_t i = 0; i < n; i++) {
        const int line = y + kLineStep * (int)(i + 1);
        text(g, fonts::DejaVu18, kText, kPad, line, sender_name(m.port, top[i].mac));
        text(g, fonts::DejaVu18, kText, kSize - kPad, line, Str("%u frames", (unsigned)top[i].frames), textdatum_t::top_right);
    }
}

UI_NOINLINE void draw_asked(LovyanGFX &g, const ui_model_t &m, int y)
{
    port_asked_t out[PORT_TOP];
    uint8_t own[PORT_SKIP_MAX][4];
    ui_own_addresses(&m, own);
    const size_t n = port_stats_unheard(&m.port, own, out, PORT_TOP);
    text(g, fonts::DejaVu18, kMuted, kPad, y, "Asked for, not heard");
    if (!n) {
        text(g, fonts::DejaVu18, kText, kPad, y + kLineStep, "None");
    }
    for (size_t i = 0; i < n; i++) {
        const int line = y + kLineStep * (int)(i + 1);
        text(g, fonts::DejaVu18, kText, kPad, line, ip_text(out[i].ip));
        text(g, fonts::DejaVu18, kMuted, kSize - kPad, line, Str("asked %u times", (unsigned)out[i].times), textdatum_t::top_right);
    }
}

UI_NOINLINE void draw_rates(LovyanGFX &g, const ui_model_t &m)
{
    const port_stats_t &p = m.port;
    row(g, kTrafficTop, "Broadcast per second", Str("%u", (unsigned)p.broadcast_per_s));
    row(g, kTrafficTop + kLineStep, "Multicast per second", Str("%u", (unsigned)p.multicast_per_s));
    row(g, kTrafficTop + 2 * kLineStep, "ARP per second", Str("%u", (unsigned)p.arp_per_s));
    row(g, kTrafficTop + 3 * kLineStep, "DHCP requests", Str("%u", (unsigned)p.dhcp_requests));
    draw_senders(g, m, kTrafficTop + 4 * kLineStep + 12);
    draw_asked(g, m, kTrafficTop + 9 * kLineStep + 8);
}

UI_NOINLINE void draw_traffic(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    draw_traffic_bar(g, s.tab);
    switch (s.tab) {
    case Tab::TrafficVlans: draw_vlans(g, m, s); break;
    case Tab::TrafficRates: draw_rates(g, m); break;
    default: draw_hosts(g, m, s); break;
    }
}

template <size_t N>
Action find(const Button (&buttons)[N], int x, int y)
{
    for (const Button &b : buttons) {
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
            return b.action;
        }
    }
    return Action::None;
}

} // namespace

namespace {

// The header's Back and Home buttons. Home has neither; the tap handler checks their places.
constexpr Button kBackButton = { 0, kStatusH, 96, kHeaderH, "Back", Action::Back };
constexpr Button kHomeButton = { kSize - 96, kStatusH, 96, kHeaderH, "Home", Action::None };

// Home: seven tiles in three rows of three (the last row has one), each with its own screen.
struct Tile {
    int x, y;
    Tab tab;
    const char *label;
};
constexpr int kTileH = 125;
constexpr int kTileRowY[] = { 4, 137, 270 };
constexpr Tile kTiles[] = {
    { col(0), kTileRowY[0], Tab::Cable, "Cable check" },
    { col(1), kTileRowY[0], Tab::Link, "Network" },
    { col(2), kTileRowY[0], Tab::Peer, "Neighbours" },
    { col(0), kTileRowY[1], Tab::Check, "Test tools" },
    { col(1), kTileRowY[1], Tab::Router, "Router" },
    { col(2), kTileRowY[1], Tab::Log, "Log" },
    { col(0), kTileRowY[2], Tab::Traffic, "Traffic" },
};

// Icons from simple shapes, centred on cx, cy.
void tile_icon(LovyanGFX &g, Tab tab, int cx, int cy, uint32_t c)
{
    switch (tab) {
    case Tab::Cable: // a plug
        g.fillRoundRect(cx - 14, cy - 16, 28, 22, 4, c);
        g.fillRect(cx - 8, cy + 6, 4, 12, c);
        g.fillRect(cx + 4, cy + 6, 4, 12, c);
        break;
    case Tab::Link: // three linked nodes
        g.drawLine(cx, cy - 14, cx - 16, cy + 12, c);
        g.drawLine(cx, cy - 14, cx + 16, cy + 12, c);
        g.drawLine(cx - 16, cy + 12, cx + 16, cy + 12, c);
        g.fillCircle(cx, cy - 14, 6, c);
        g.fillCircle(cx - 16, cy + 12, 6, c);
        g.fillCircle(cx + 16, cy + 12, 6, c);
        break;
    case Tab::Peer: // two devices and the link between them
        g.fillRoundRect(cx - 24, cy - 8, 18, 16, 3, c);
        g.fillRoundRect(cx + 6, cy - 8, 18, 16, 3, c);
        g.fillRect(cx - 6, cy, 12, 2, c);
        break;
    case Tab::Check: // a gauge
        g.drawCircle(cx, cy, 20, c);
        g.drawLine(cx, cy, cx + 12, cy - 12, c);
        g.fillCircle(cx, cy, 3, c);
        break;
    case Tab::Router: // a box with two aerials
        g.fillRoundRect(cx - 22, cy - 4, 44, 22, 4, c);
        g.drawLine(cx - 12, cy - 4, cx - 18, cy - 22, c);
        g.drawLine(cx + 12, cy - 4, cx + 18, cy - 22, c);
        break;
    case Tab::Traffic: // three bars of rising height on a base line
        for (int i = 0; i < 3; i++) {
            g.fillRect(cx - 18 + i * 14, cy + 16 - (i + 1) * 12, 10, (i + 1) * 12, c);
        }
        g.fillRect(cx - 22, cy + 18, 44, 2, c);
        break;
    default: // a log: lines of shrinking length
        for (int i = 0; i < 4; i++) {
            g.fillRect(cx - 20, cy - 16 + i * 12, 40 - i * 6, 5, c);
        }
        break;
    }
}

// Appends to a tile line, cutting it at the buffer's end (the tile's text_fit then cuts it to the tile).
void append(TileInfo &t, const char *text)
{
    size_t n = strlen(t.line);
    while (n + 1 < sizeof(t.line) && *text) {
        t.line[n++] = *text++;
    }
    t.line[n] = 0;
}

void say(TileInfo &t, const char *line, verdict_level_t level)
{
    t.line[0] = 0;
    append(t, line);
    t.level = level;
}

// The Log tile: unexpected drops (not the link coming back up) and ping outages that started since the Log was last seen.
UI_NOINLINE unsigned new_log_items(const State &s, const ui_model_t &m)
{
    const uint32_t seen_age = m.now_ms - s.log_seen_ms; // ages are compared, so the millisecond clock may wrap
    unsigned fresh = 0;
    for (unsigned i = 0; const link_event_t *e = link_monitor_event(&m.link, i); i++) {
        if (m.now_ms - e->time_ms >= seen_age) {
            break; // newest first: the rest are older
        }
        if (!e->expected && e->type != LINK_EV_UP) {
            fresh++;
        }
    }
    for (unsigned i = 0; const ping_outage_t *o = ping_check_outage(&m.ping, i); i++) {
        if (m.now_ms - o->start_ms >= seen_age) {
            break;
        }
        fresh++;
    }
    return fresh;
}

UI_NOINLINE void draw_home(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    int index = 0;
    for (const Tile &t : kTiles) {
        const TileInfo info = tile_info(s, m, index++);
        const uint32_t tone = info.enabled ? level_color(info.level) : kMuted;
        g.fillRoundRect(t.x, t.y, kThird, kTileH, 12, kPanel);
        g.drawRoundRect(t.x, t.y, kThird, kTileH, 12, kLine);
        tile_icon(g, t.tab, t.x + kThird / 2, t.y + 36, info.enabled ? kAccent : kMuted);
        text(g, fonts::DejaVu18, info.enabled ? kText : kMuted, t.x + kThird / 2, t.y + 80, t.label, textdatum_t::middle_center);
        // A long line, such as an address, drops to the small font before it is cut.
        g.setFont(&fonts::DejaVu18);
        const bool wide = g.textWidth(info.line) > kThird - 8;
        text_fit(g, wide ? fonts::DejaVu12 : fonts::DejaVu18, tone, t.x + kThird / 2, t.y + 106, kThird - 8, info.line,
                 textdatum_t::middle_center);
    }
}

// The control centre: a panel over screen y 0 to 359, tiles in two rows of three, then the brightness row.
constexpr int kCentreH = 360, kCentreTileH = 112, kCentreTiles = 6;
constexpr int kCentreRowY[] = { 40, 160 };
constexpr int kBrightnessY = 290;
constexpr int kSliderY = 322;         // the track; the slider's touches are kBrightnessY to kBrightnessY + 50
constexpr int kBrightnessMin = 16, kBrightnessMax = 255;
constexpr int kSwipeMin = 60;         // px of travel for a swipe
constexpr int kTapSlop = 30;          // px a press may wander and still be a tap

// The knob's x for a brightness, and back: the track runs from kPad to kSize - kPad.
int slider_x(int brightness)
{
    return kPad + (brightness - kBrightnessMin) * (kSize - 2 * kPad) / (kBrightnessMax - kBrightnessMin);
}

uint8_t brightness_at(int x)
{
    const int v = kBrightnessMin + (x - kPad) * (kBrightnessMax - kBrightnessMin) / (kSize - 2 * kPad);
    return static_cast<uint8_t>(std::clamp(v, kBrightnessMin, kBrightnessMax));
}

Button centre_tile(int i)
{
    return { col(i % 3), kCentreRowY[i / 3], kThird, kCentreTileH, "", Action::None };
}

struct CentreInfo {
    const char *label;
    char line[ROUTER_NET_SSID]; // the joined network's name is the longest line
    bool enabled; // grey when false
};

// Router, Wi-Fi, VLAN, Speed, Ping, Screen off. Speed, VLAN and Ping are grey while the router runs.
UI_NOINLINE CentreInfo centre_info(const State &s, const ui_model_t &m, int i)
{
    CentreInfo c = { "", "", true };
    const bool sending = load_active(&m.load) || custom_active(&m.custom);
    switch (i) {
    case 0:
        c.label = "Router";
        snprintf(c.line, sizeof(c.line), "%s", !m.router.on ? "off" : s.centre_confirm ? "Stop?" : "running");
        break;
    case 1:
        c.label = "Wi-Fi";
        wifi_tile_text(m, c.line, sizeof(c.line));
        break;
    case 2:
        c.label = "VLAN";
        c.enabled = !m.router.on;
        if (m.router.on) {
            snprintf(c.line, sizeof(c.line), "router on");
        } else if (m.vlan) {
            snprintf(c.line, sizeof(c.line), "%u", (unsigned)m.vlan);
        } else {
            snprintf(c.line, sizeof(c.line), "none");
        }
        break;
    case 3:
        c.label = "Speed";
        c.enabled = !m.router.on;
        snprintf(c.line, sizeof(c.line), "%s",
                 m.router.on ? "router on" : m.speed == UI_SPEED_AUTO ? "auto" : m.speed == UI_SPEED_100 ? "100M" : "10M");
        break;
    case 4:
        c.label = "Ping";
        c.enabled = !m.router.on && (ping_check_active(&m.ping) || (m.send_ready && !sending));
        if (m.router.on) {
            snprintf(c.line, sizeof(c.line), "router on");
        } else if (ping_check_active(&m.ping)) {
            snprintf(c.line, sizeof(c.line), "running");
        } else if (sending) {
            snprintf(c.line, sizeof(c.line), "busy");
        } else if (!m.send_ready) {
            snprintf(c.line, sizeof(c.line), "no address");
        } else {
            snprintf(c.line, sizeof(c.line), "stopped");
        }
        break;
    default:
        c.label = "Screen off";
        break;
    }
    return c;
}

UI_NOINLINE void draw_centre_tile(LovyanGFX &g, int i, const CentreInfo &c)
{
    const Button b = centre_tile(i);
    g.fillRoundRect(b.x, b.y, b.w, b.h, 12, kPanel);
    g.drawRoundRect(b.x, b.y, b.w, b.h, 12, kLine);
    text(g, fonts::DejaVu18, c.enabled ? kText : kMuted, b.x + b.w / 2, b.y + 34, c.label, textdatum_t::middle_center);
    text_fit(g, fonts::DejaVu18, c.enabled ? kAccent : kMuted, b.x + b.w / 2, b.y + 76, b.w - 8, c.line,
             textdatum_t::middle_center);
}

// The panel covers the chrome and the screen below it, so only the panel shows.
UI_NOINLINE void draw_centre(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    g.fillRect(0, 0, kSize, kCentreH, kBg);
    for (int i = 0; i < kCentreTiles; i++) {
        draw_centre_tile(g, i, centre_info(s, m, i));
    }
    text(g, fonts::DejaVu18, kText, kPad, kBrightnessY, "Brightness", textdatum_t::top_left);
    g.fillRoundRect(kPad, kSliderY, kSize - 2 * kPad, 8, 4, kLine);
    g.fillCircle(slider_x(s.brightness), kSliderY + 4, 12, kAccent);
    g.drawFastHLine(0, kCentreH - 1, kSize, kLine);
}

// The address the device has: with Wi-Fi upstream it is the Wi-Fi address, the cable being only the served side.
const char *own_ip(const ui_model_t &m)
{
    return m.router.on && m.router.config.up_wifi ? m.router.upstream_ip : m.ip;
}

const char *title(Tab tab)
{
    switch (tab) {
    case Tab::Home: return "LinkScope";
    case Tab::Link: return "Network";
    case Tab::Cable: return "Cable check";
    case Tab::Peer: return "Neighbours";
    case Tab::Log: return "Log";
    case Tab::Check: case Tab::Load: case Tab::Custom: return "Test tools";
    case Tab::Advanced: return "Advanced";
    case Tab::NetSettings: return "Speed and VLAN";
    case Tab::PortVlan: return "VLAN";
    case Tab::Router: case Tab::RouterServed: case Tab::RouterUpstream: return "Router setup";
    case Tab::RouterRun: case Tab::RouterQr: return "Router";
    case Tab::RouterNets: case Tab::RouterKeys: case Tab::RouterSaved: return "Wi-Fi upstream";
    case Tab::Traffic: case Tab::TrafficVlans: case Tab::TrafficRates: return "Traffic";
    default: return "Settings";
    }
}

// The status bar (link and address) and the header (title, Back and Home).
// Link speed, VLAN, address, then the marks for the router and a running test, cut to fit.
UI_NOINLINE void draw_chrome(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    g.fillRect(0, 0, kSize, kStatusH, kPanel);
    const int mid = kStatusH / 2;
    constexpr int kGap = 12, kEdge = 8, kLinkX = kEdge, kLinkW = 96, kVlanX = 108, kVlanW = 110, kAddrX = 224;
    const bool up = m.link.phy_ok && m.link.last.link;
    g.setFont(&fonts::DejaVu18);
    // The marks are right-aligned; the address is cut to leave them room.
    int edge = kSize - kEdge;
    if (m.router.on) {
        text(g, fonts::DejaVu18, kAccent, edge, mid, "router", textdatum_t::middle_right);
        edge -= g.textWidth("router") + kGap;
    }
    if (any_active(m)) {
        text(g, fonts::DejaVu18, kAccent, edge, mid, "test", textdatum_t::middle_right);
        edge -= g.textWidth("test") + kGap;
    }
    const Str mode("%s %s", m.link.last.speed_100 ? "100M" : "10M", m.link.last.full_duplex ? "full" : "half");
    text_fit(g, fonts::DejaVu18, up ? kText : kWarn, kLinkX, mid, kLinkW, up ? static_cast<const char *>(mode) : "no link",
             textdatum_t::middle_left);
    const Str vlan = m.vlan ? Str("VLAN %u", (unsigned)m.vlan) : Str("VLAN -");
    text_fit(g, fonts::DejaVu18, kMuted, kVlanX, mid, kVlanW, vlan, textdatum_t::middle_left);
    const char *ip = own_ip(m);
    text_fit(g, fonts::DejaVu18, kMuted, kAddrX, mid, edge - kAddrX, ip[0] ? ip : "no address", textdatum_t::middle_left);
    text_fit(g, fonts::DejaVu24, kText, kSize / 2, kStatusH + kHeaderH / 2, 270, title(s.tab), textdatum_t::middle_center);
    if (s.tab != Tab::Home) {
        button(g, kBackButton, false);
        button(g, kHomeButton, false);
    }
}

// The screens, drawn in the content below the header.
UI_NOINLINE void draw_body(LovyanGFX &g, const ui_model_t &m, const State &s)
{
    switch (s.tab) {
    case Tab::Home: draw_home(g, m, s); break;
    case Tab::Link: draw_link(g, m); break;
    case Tab::Cable: draw_cable(g, m); break;
    case Tab::Peer: draw_peer(g, m); break;
    case Tab::Log: draw_log(g, m); break;
    case Tab::Traffic: case Tab::TrafficVlans: case Tab::TrafficRates: draw_traffic(g, m, s); break;
    case Tab::Advanced: draw_advanced(g, m); break;
    case Tab::NetSettings: draw_net_settings(g, m); break;
    case Tab::RouterRun: case Tab::RouterQr:
        if (m.router.on) {
            draw_router_run(g, m, s);
        } else {
            draw_home(g, m, s);
        }
        break;
    case Tab::RouterNets: case Tab::RouterKeys: case Tab::RouterSaved: draw_upstream_wifi(g, m, s); break;
    case Tab::Check: mode_bar(g, s.tab); draw_check(g, m); break;
    case Tab::Load: mode_bar(g, s.tab); draw_load(g, m, s); break;
    case Tab::Custom: mode_bar(g, s.tab); draw_custom(g, m, s); break;
    case Tab::Router: draw_router_setup(g, m, s); break;
    case Tab::PortVlan: case Tab::EnterIp: case Tab::CustomMac: case Tab::CustomVlan: case Tab::CustomType:
    case Tab::CustomSize: case Tab::CustomRate: case Tab::CustomCount: case Tab::RouterServed: case Tab::RouterUpstream:
        draw_entry(g, s);
        break;
    default: draw_pick(g, m, s); break;
    }
}

} // namespace

// The Network tile: with Wi-Fi upstream its address is the one to show, the cable being only the served side.
static UI_NOINLINE void network_info(TileInfo &t, const ui_model_t &m)
{
    const bool wifi_up = m.router.on && m.router.config.up_wifi;
    const char *ip = own_ip(m);
    if (!wifi_up && !(m.link.phy_ok && m.link.last.link)) {
        say(t, "no link", VERDICT_BAD);
    } else if (ip[0]) {
        say(t, ip, VERDICT_GOOD);
    } else {
        say(t, "no address", VERDICT_WARN);
    }
}

UI_NOINLINE TileInfo tile_info(const State &s, const ui_model_t &m, int index)
{
    TileInfo t = {};
    t.enabled = true;
    t.level = VERDICT_INFO;
    switch (index) {
    case 0: { // Cable check
        const bool up = m.link.phy_ok && m.link.last.link;
        const link_window_t w = link_monitor_window(&m.link, LINK_WINDOW_MS);
        if (!up) {
            say(t, "no link", VERDICT_BAD);
        } else if (w.sym || w.crc) {
            say(t, "errors", VERDICT_WARN);
        } else {
            say(t, "good", VERDICT_GOOD);
        }
        break;
    }
    case 1: // Network
        network_info(t, m);
        break;
    case 2: { // Neighbours: the switch from LLDP, else from CDP
        const neighbor_t *n = m.neighbors.lldp.valid ? &m.neighbors.lldp : m.neighbors.cdp.valid ? &m.neighbors.cdp : nullptr;
        if (!n) {
            say(t, "none heard", VERDICT_INFO);
        } else if (n->port[0]) {
            say(t, peer_name(*n), VERDICT_GOOD);
            append(t, ", ");
            append(t, n->port);
        } else {
            say(t, peer_name(*n), VERDICT_GOOD);
        }
        break;
    }
    case 3: // Test tools: the router forbids them
        if (m.router.on) {
            say(t, "router on", VERDICT_INFO);
            t.enabled = false;
        } else if (ping_check_active(&m.ping)) {
            say(t, "pinging", VERDICT_INFO);
        } else if (load_active(&m.load)) {
            say(t, "sending load", VERDICT_INFO);
        } else if (custom_active(&m.custom)) {
            say(t, "sending packets", VERDICT_INFO);
        } else {
            say(t, "idle", VERDICT_INFO);
        }
        break;
    case 4: // Router
        if (!m.router.on) {
            say(t, "off", VERDICT_INFO);
        } else if (m.router.state == ROUTER_SERVING && m.router.upstream_ip[0]) {
            say(t, "running", VERDICT_GOOD);
        } else if (m.router.state == ROUTER_OTHER_SERVER || m.router.state == ROUTER_NO_WIFI) {
            say(t, "problem", VERDICT_BAD);
        } else {
            say(t, "waiting", VERDICT_WARN);
        }
        break;
    case 5: { // Log
        const unsigned fresh = new_log_items(s, m);
        if (fresh) {
            snprintf(t.line, sizeof(t.line), "%u new", fresh);
            t.level = VERDICT_WARN;
        } else {
            say(t, "nothing new", VERDICT_GOOD);
        }
        break;
    }
    default: { // Traffic: the hosts heard on the port
        const unsigned hosts = m.port.hosts.count;
        if (!hosts) {
            say(t, "listening", VERDICT_INFO);
        } else {
            snprintf(t.line, sizeof(t.line), "%u %s", hosts, hosts == 1 ? "host" : "hosts");
        }
        break;
    }
    }
    return t;
}

void draw(LGFX_Sprite &g, const ui_model_t &m, const State &s)
{
    if (s.tab == Tab::RouterQr && router_qr_open(m)) {
        draw_router_qr(g, m);
        return;
    }
    g.fillScreen(kBg);
    draw_chrome(g, m, s);
    // The content is a sprite over the canvas rows from kTop down. It only borrows that memory: a preallocated
    // buffer is never freed by the sprite.
    LGFX_Sprite body(&g);
    const size_t row_bytes = g.bufferLength() / kSize;
    body.setBuffer(static_cast<uint8_t *>(g.getBuffer()) + kTop * row_bytes, kSize, kContentH,
                   static_cast<uint8_t>(g.getColorDepth()));
    body.fillScreen(kBg);
    draw_body(body, m, s);
    if (s.centre) {
        draw_centre(g, m, s);
    }
}

namespace {

void go(State &s, Tab tab)
{
    // Multicast and broadcast have to be chosen anew each time.
    if (!in_load(tab) && load_to_group(s.load.to)) {
        load_set_target(&s.load, LOAD_TO_GATEWAY);
    }
    if (!in_custom(tab) && custom_to_group(&s.custom)) {
        s.custom.to_gateway = true;
    }
    s.tab = tab;
}

Action tap_check(const ui_model_t &m, int x, int y)
{
    const Action a = find(kCheckButtons, x, y);
    if (ping_check_active(&m.ping)) {
        return a == Action::PingStart ? Action::Stop : Action::None;
    }
    return a == Action::PingStart && (!m.send_ready || any_active(m)) ? Action::None : a;
}

bool inside(const Button &b, int x, int y)
{
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

Action tap_router(State &s, int x, int y)
{
    if (inside(kRouterStart, x, y)) {
        return router_config_error(&s.router) ? Action::None : Action::RouterStart;
    }
    // Wi-Fi is on one side only: choosing it for one side sets the other to the cable.
    if (inside(kServeChoice[0], x, y)) {
        s.router.wifi = false;
        return Action::None;
    }
    if (inside(kServeChoice[1], x, y)) {
        s.router.wifi = true;
        s.router.up_wifi = false;
        return Action::None;
    }
    if (inside(kUpstreamChoice[0], x, y)) {
        s.router.up_wifi = false;
        return Action::None;
    }
    if (inside(kUpstreamChoice[1], x, y)) {
        s.router.up_wifi = true;
        s.router.wifi = false;
        return Action::None;
    }
    if (s.router.wifi && inside(kRouterNewButton, x, y)) {
        return Action::RouterNewPassword;
    }
    if (x < kPad || x >= kSize - kPad) {
        return Action::None;
    }
    // With Wi-Fi the served side is the network itself, and with Wi-Fi upstream the upstream is asked after start,
    // so there is no VLAN to type in either case.
    if (!s.router.wifi && y >= kRouterServedY && y < kRouterServedY + kRouterRowH) {
        s.entry[0] = 0;
        go(s, Tab::RouterServed);
    } else if (!s.router.up_wifi && y >= kRouterUpstreamY && y < kRouterUpstreamY + kRouterRowH) {
        s.entry[0] = 0;
        go(s, Tab::RouterUpstream);
    }
    return Action::None;
}

// A Join was asked for: the join screen shows until the router moves on.
void begin_join(State &s, const ui_model_t &m)
{
    s.tab = Tab::RouterRun;
    s.wifi_expect = true;
    s.wifi_expect_ms = m.now_ms;
    s.wifi_expect_state = m.router.wifi_state;
}

// A network picked from the list: a saved or open one joins at once, a new password one asks for the keyboard.
Action choose_net(State &s, const ui_model_t &m, unsigned i)
{
    const router_net_t &n = m.router.nets[i];
    if (n.security == ROUTER_NET_UNSUPPORTED) {
        return Action::None;
    }
    snprintf(s.wifi_ssid, sizeof(s.wifi_ssid), "%s", n.ssid);
    s.wifi_password[0] = 0;
    s.wifi_use_saved = saved_index(m, n.ssid) >= 0;
    if (s.wifi_use_saved || n.security == ROUTER_NET_OPEN) {
        begin_join(s, m);
        return Action::RouterWifiJoin;
    }
    s.keys_page = 0;
    s.tab = Tab::RouterKeys;
    return Action::None;
}

void press(State &s, const Cell &c)
{
    const size_t len = strlen(s.wifi_password);
    switch (c.kind) {
    case Key::Char:
    case Key::Space:
        if (len < ROUTER_NET_PASSWORD - 1) {
            s.wifi_password[len] = c.ch;
            s.wifi_password[len + 1] = 0;
        }
        break;
    case Key::Delete:
        if (len) {
            s.wifi_password[len - 1] = 0;
        }
        break;
    case Key::Shift: s.keys_page = s.keys_page == 1 ? 0 : 1; break;
    case Key::Numbers: s.keys_page = 2; break;
    case Key::Letters: s.keys_page = 0; break;
    }
}

UI_NOINLINE Action tap_nets(State &s, const ui_model_t &m, int x, int y)
{
    if (inside(kRouterStopButtons[0], x, y)) {
        return Action::RouterStop;
    }
    if (inside(kNetsButtons[0], x, y)) {
        s.tab = Tab::RouterSaved;
        return Action::None;
    }
    const Action a = find(kNetsButtons, x, y);
    if (a == Action::More) {
        const int page = net_page(s, m);
        s.page = (page + 1) * kNetsPerPage < static_cast<int>(m.router.net_count) ? page + 1 : 0;
        return Action::None;
    }
    if (a == Action::RouterWifiRescan) {
        return rescan_works(m) ? a : Action::None;
    }
    // A row acts on the network drawn there: the model is the one the screen was drawn from.
    const bool in_rows = x >= kPad && x < kSize - kPad && y >= kNetY && y < kNetY + kNetsPerPage * kNetStep;
    if (in_rows && (y - kNetY) % kNetStep < kNetH) {
        const unsigned i = net_page(s, m) * kNetsPerPage + (y - kNetY) / kNetStep;
        if (i < m.router.net_count) {
            return choose_net(s, m, i);
        }
    }
    return Action::None;
}

UI_NOINLINE Action tap_saved(State &s, const ui_model_t &m, int x, int y)
{
    for (int i = 0; i < m.router.saved_count; i++) {
        if (inside(saved_up(i), x, y) && i > 0) {
            snprintf(s.wifi_ssid, sizeof(s.wifi_ssid), "%s", m.router.saved[i]);
            return Action::RouterWifiUp;
        }
        if (inside(saved_forget(i), x, y)) {
            snprintf(s.wifi_ssid, sizeof(s.wifi_ssid), "%s", m.router.saved[i]);
            return Action::RouterWifiForget;
        }
    }
    return Action::None;
}

UI_NOINLINE Action tap_keys(State &s, const ui_model_t &m, int x, int y)
{
    if (inside(kKeysJoin, x, y)) {
        if (strlen(s.wifi_password) < 8) {
            return Action::None;
        }
        char name[ROUTER_NET_SSID];
        snprintf(name, sizeof(name), "%s", keys_name(s, m));
        snprintf(s.wifi_ssid, sizeof(s.wifi_ssid), "%s", name);
        s.wifi_use_saved = false;
        begin_join(s, m);
        return Action::RouterWifiJoin;
    }
    bool pressed = false;
    each_key(s.keys_page, [&](const Cell &c) {
        if (!pressed && x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h) {
            press(s, c);
            pressed = true;
        }
    });
    return Action::None;
}

Action tap_wifi(State &s, const ui_model_t &m, int x, int y)
{
    switch (wifi_view(s, m)) {
    case WifiView::Status: return find(kRouterStopButtons, x, y);
    case WifiView::Running:
    case WifiView::Joining:
        if (inside(kChangeRow, x, y)) {
            s.tab = Tab::RouterNets;
            s.page = 0;
            return Action::RouterWifiChange;
        }
        return find(kRouterStopButtons, x, y);
    case WifiView::List: return tap_nets(s, m, x, y);
    case WifiView::Saved: return tap_saved(s, m, x, y);
    case WifiView::Keys: return tap_keys(s, m, x, y);
    }
    return Action::None;
}

Action tap_load(State &s, const ui_model_t &m, int x, int y)
{
    const bool confirmed = s.confirm;
    s.confirm = false;
    const Button &b = kWideStart;
    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
        if (load_active(&m.load)) {
            return Action::Stop;
        }
        if (!m.send_ready || any_active(m)) {
            return Action::None;
        }
        if (load_to_group(s.load.to) && s.load.percent > 1 && !confirmed) {
            s.confirm = true;
            return Action::None;
        }
        return Action::LoadStart;
    }
    const int i = (y - kLoadRowY) / kLoadRowStep;
    if (!load_active(&m.load) && y >= kLoadRowY && i < static_cast<int>(std::size(kLoadRows))) {
        go(s, kLoadRows[i]);
    }
    return Action::None;
}

Action tap_custom(State &s, const ui_model_t &m, int x, int y)
{
    const bool active = custom_active(&m.custom);
    const Button &b = kWideStart;
    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
        return active ? Action::Stop : custom_ready(m, s.custom) ? Action::CustomStart : Action::None;
    }
    const int i = (y - kCustomRowY) / kCustomRowStep;
    if (!active && y >= kCustomRowY && i < static_cast<int>(std::size(kCustomRows))) {
        s.entry[0] = 0;
        go(s, kCustomRows[i]);
    }
    return Action::None;
}

void choose(State &s, const ui_model_t &m, int i)
{
    if (!option(s, m, i).enabled) {
        return;
    }
    switch (s.tab) {
    case Tab::PickTarget:
        if (i == LOAD_TO_DEVICE) {
            s.page = 0;
            go(s, Tab::PickDevice);
            return;
        }
        load_set_target(&s.load, static_cast<load_to_t>(i));
        break;
    case Tab::PickDevice:
        load_set_target(&s.load, LOAD_TO_DEVICE);
        memcpy(s.load.ip, m.devices.items[s.page * kDevicesPerPage + i].ip, 4);
        break;
    case Tab::CustomTo:
        if (i == 1 || i == 3) {
            s.page = 0;
            s.entry[0] = 0;
            go(s, i == 1 ? Tab::CustomDevice : Tab::CustomMac);
            return;
        }
        s.custom.to_gateway = i == 0;
        memset(s.custom.mac, 0xff, 6);
        break;
    case Tab::CustomDevice:
        s.custom.to_gateway = false;
        memcpy(s.custom.mac, m.devices.items[s.page * kDevicesPerPage + i].mac, 6);
        break;
    case Tab::CustomFill: s.custom.fill = static_cast<custom_fill_t>(i); break;
    case Tab::PickPacket: s.load.packet = static_cast<load_packet_t>(i); break;
    case Tab::PickSize: s.load.size = kSizes[i]; break;
    case Tab::PickRate: s.load.percent = kRates[i]; break;
    case Tab::PickTime: s.load.seconds = kTimes[i]; break;
    default: break;
    }
    go(s, in_custom(s.tab) ? Tab::Custom : Tab::Load);
}

void tap_pick(State &s, const ui_model_t &m, int x, int y)
{
    const Action a = find(kPickButtons, x, y);
    const bool custom = in_custom(s.tab), devices = s.tab == Tab::PickDevice || s.tab == Tab::CustomDevice;
    if (a == Action::More && devices) {
        s.page = (s.page + 1) * kDevicesPerPage < m.devices.count ? s.page + 1 : 0;
    } else if (a == Action::TypeIp && devices) {
        s.entry[0] = 0;
        go(s, custom ? Tab::CustomMac : Tab::EnterIp);
    } else if (y >= kOptionY && y < kBottomY && (y - kOptionY) / kOptionStep < option_count(s, m)) {
        choose(s, m, (y - kOptionY) / kOptionStep);
    }
}

Action tap_entry(State &s, int x, int y)
{
    const size_t len = strlen(s.entry);
    switch (find(kEntryButtons, x, y)) {
    case Action::Delete:
        if (len) {
            s.entry[len - 1] = 0;
        }
        return Action::None;
    case Action::Accept: {
        const bool port = s.tab == Tab::PortVlan;
        const bool done = accept_entry(s);
        if (done && port) {
            s.entry[0] = 0; // the next keypad to open starts empty
        }
        return done && port ? Action::SetVlan : Action::None;
    }
    default:
        break;
    }
    const Keypad k = keypad(s.tab);
    for (int i = 0; k.keys[i]; i++) {
        const Button b = key(k, i);
        if (k.keys[i] != ' ' && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h && len < k.max_length) {
            s.entry[len] = k.keys[i];
            s.entry[len + 1] = 0;
        }
    }
    return Action::None;
}

Action tap_cable(State &s, const ui_model_t &m, int x, int y)
{
    const Action a = find(kCableButtons, x, y);
    if (a == Action::ShowAdvanced) {
        if (!m.router.on) { // the router uses the link, so the advanced tests wait for it to stop
            go(s, Tab::Advanced);
        }
        return Action::None;
    }
    return a;
}

Action tap_advanced(const ui_model_t &m, int x, int y)
{
    if (m.router.on) {
        return Action::None;
    }
    const Action a = find(kPairsButtons, x, y);
    return a != Action::None ? a : inside(kLoopButton, x, y) ? kLoopButton.action : Action::None;
}

// Network: the primary button opens the settings, and is grey (no tap) while the router runs.
Action tap_link(State &s, const ui_model_t &m, int x, int y)
{
    if (!m.router.on && inside(kLinkButton, x, y)) {
        go(s, Tab::NetSettings);
    }
    return Action::None;
}

// Speed and VLAN: the speed is picked in place; the VLAN row opens the keypad, which returns here.
Action tap_net_settings(State &s, const ui_model_t &m, int x, int y)
{
    if (m.router.on) {
        return Action::None;
    }
    const Action a = find(kSpeedButtons, x, y);
    if (a != Action::None) {
        return a;
    }
    if (inside(kNetVlanRow, x, y)) {
        s.entry[0] = 0;
        s.vlan_back = Tab::NetSettings;
        go(s, Tab::PortVlan);
    }
    return Action::None;
}

// The running router: its Stop, the status, the code and the Wi-Fi screens, as the router is set up.
Action tap_router_run(State &s, const ui_model_t &m, int x, int y)
{
    if (!m.router.on) {
        return Action::None;
    }
    if (m.router.config.up_wifi) {
        return tap_wifi(s, m, x, y);
    }
    if (!m.router.config.wifi) {
        return find(kRouterStopButtons, x, y);
    }
    if (inside(kRouterQrArea, x, y)) {
        if (router_qr_open(m)) {
            go(s, Tab::RouterQr);
        }
        return Action::None;
    }
    return find(kRouterStopButtons, x, y);
}

// The Traffic screens: the buttons switch pages (Hosts opens first); More cycles the host pages.
UI_NOINLINE Action tap_traffic(State &s, const ui_model_t &m, int x, int y)
{
    const Action a = find(kTrafficButtons, x, y);
    if (a != Action::None) {
        s.page = 0;
        go(s, traffic_tab(a));
    } else if (s.tab != Tab::TrafficRates && inside(kTrafficMore, x, y)) {
        const int page = traffic_page(s, m);
        s.page = (page + 1) * traffic_per_page(s) < traffic_count(s, m) ? page + 1 : 0;
    }
    return Action::None;
}

// Home: a tile opens its screen. Test tools is grey while the router runs; Router opens the status while it runs.
void tap_home(State &s, const ui_model_t &m, int x, int y)
{
    for (const Tile &t : kTiles) {
        if (x < t.x || x >= t.x + kThird || y < t.y || y >= t.y + kTileH) {
            continue;
        }
        if (t.tab == Tab::Check && m.router.on) {
            return;
        }
        if (t.tab == Tab::Router) {
            if (m.router.on) {
                go(s, Tab::RouterRun);
            } else {
                s.router = m.router.config;
                go(s, Tab::Router);
            }
            return;
        }
        s.page = 0;
        go(s, t.tab);
        return;
    }
}

void open_centre(State &s)
{
    s.centre = true;
    s.centre_confirm = false;
}

// The header: Back goes to the parent screen, Home to Home. Any other tap at the top, including the status bar
// and the buttons' places on Home, opens the control centre.
void tap_header(State &s, const ui_model_t &m, int x, int y)
{
    if (s.tab != Tab::Home && inside(kBackButton, x, y)) {
        s.confirm = false;
        if (s.tab == Tab::PortVlan) {
            s.entry[0] = 0;
        }
        go(s, parent(s, m));
    } else if (s.tab != Tab::Home && inside(kHomeButton, x, y)) {
        s.confirm = false;
        go(s, Tab::Home);
    } else {
        open_centre(s);
    }
}

void close_centre(State &s)
{
    s.centre = false;
    s.centre_confirm = false;
}

// The VLAN keypad from the centre. Not go(): Back or OK comes back to Load or Custom with its target kept.
UI_NOINLINE void open_vlan_from_centre(State &s)
{
    s.entry[0] = 0;
    s.confirm = false;
    if (s.tab != Tab::PortVlan) {
        s.vlan_back = s.tab;
        s.tab = Tab::PortVlan;
    }
    close_centre(s);
}

// A tile's tap. Router asks once before it stops; Wi-Fi opens the list only with Wi-Fi upstream; VLAN keeps
// the panel's screen to return to; Speed and Ping keep the panel open so its lines show the change.
UI_NOINLINE Action centre_tap(State &s, const ui_model_t &m, int i)
{
    if (!centre_info(s, m, i).enabled) {
        return Action::None;
    }
    switch (i) {
    case 0: // Router
        if (!m.router.on) {
            s.router = m.router.config;
            s.confirm = false;
            go(s, Tab::Router);
            close_centre(s);
            return Action::None;
        }
        if (!s.centre_confirm) {
            s.centre_confirm = true;
            return Action::None;
        }
        close_centre(s);
        return Action::RouterStop;
    case 1: // Wi-Fi
        if (m.router.on && m.router.config.up_wifi) {
            s.page = 0;
            s.confirm = false;
            go(s, Tab::RouterNets);
            close_centre(s);
        }
        return Action::None;
    case 2: // VLAN
        open_vlan_from_centre(s);
        return Action::None;
    case 3: { // Speed: auto, 100, 10, then auto again
        const int next = (static_cast<int>(m.speed) + 1) % 3;
        return static_cast<Action>(static_cast<int>(Action::SpeedAuto) + next);
    }
    case 4: // Ping
        return Action::PingToggle;
    default: // Screen off: the next press only wakes the screen
        close_centre(s);
        s.screen_off = true;
        return Action::None;
    }
}

// A tap on the panel: the tiles act, and below the panel closes it.
UI_NOINLINE Action tap_centre(State &s, const ui_model_t &m, int x, int y)
{
    if (y >= kCentreH) {
        close_centre(s);
        return Action::None;
    }
    for (int i = 0; i < kCentreTiles; i++) {
        if (inside(centre_tile(i), x, y)) {
            return centre_tap(s, m, i);
        }
    }
    return Action::None;
}

// Screens that need the router to be off: they go Home when it comes on.
bool sealed_by_router(Tab tab)
{
    return tab == Tab::Advanced || tab == Tab::NetSettings || tab == Tab::PortVlan || tab == Tab::Check || in_load(tab)
           || (tab >= Tab::Custom && tab <= Tab::CustomFill);
}

// The router's setup screens: they go to the running router when it comes on.
bool router_setup(Tab tab)
{
    return tab == Tab::Router || tab == Tab::RouterServed || tab == Tab::RouterUpstream;
}

// The running router's screens: they go Home when it goes off.
bool router_screen(Tab tab)
{
    return tab == Tab::RouterRun || tab == Tab::RouterQr || tab == Tab::RouterNets || tab == Tab::RouterKeys
           || tab == Tab::RouterSaved;
}

} // namespace

void wifi_tile_text(const ui_model_t &m, char *out, size_t size)
{
    const char *name = m.router.on && m.router.config.wifi ? m.router.ssid
                       : m.router.joined_ssid[0]           ? m.router.joined_ssid
                                                           : "-";
    snprintf(out, size, "%s", plain(name).s);
}

// A press that fires on the press edge: one tap, as before the swipes.
static Action tap_screen(State &s, const ui_model_t &m, int x, int y)
{
    if (x < 0 || y < 0 || x >= kSize || y >= kSize) {
        return Action::None;
    }
    if (s.centre) { // the panel is over everything: nothing under it gets the tap
        return tap_centre(s, m, x, y);
    }
    if (s.tab == Tab::RouterQr) { // any tap closes the code, whether or not it is still shown
        go(s, Tab::RouterRun);
        return Action::None;
    }
    if (y < kTop) {
        tap_header(s, m, x, y);
        return Action::None;
    }
    y -= kTop; // the content is drawn from kTop down
    if (s.tab == Tab::Check || s.tab == Tab::Load || s.tab == Tab::Custom) {
        const Action a = find(kModeButtons, x, y);
        if (a != Action::None) {
            s.confirm = false;
            go(s, a == Action::ShowCheck ? Tab::Check : a == Action::ShowLoad ? Tab::Load : Tab::Custom);
            return Action::None;
        }
    }
    if (in_traffic(s.tab)) {
        return tap_traffic(s, m, x, y);
    }
    switch (s.tab) {
    case Tab::Home:
        tap_home(s, m, x, y);
        return Action::None;
    case Tab::Link: return tap_link(s, m, x, y);
    case Tab::NetSettings: return tap_net_settings(s, m, x, y);
    case Tab::Peer: case Tab::Log:
        return Action::None;
    case Tab::Cable: return tap_cable(s, m, x, y);
    case Tab::Advanced: return tap_advanced(m, x, y);
    case Tab::RouterRun: return tap_router_run(s, m, x, y);
    case Tab::RouterNets: case Tab::RouterKeys: case Tab::RouterSaved: return tap_wifi(s, m, x, y);
    case Tab::Check: return tap_check(m, x, y);
    case Tab::Load: return tap_load(s, m, x, y);
    case Tab::Custom: return tap_custom(s, m, x, y);
    case Tab::Router: return tap_router(s, x, y);
    case Tab::PortVlan: case Tab::EnterIp: case Tab::CustomMac: case Tab::CustomVlan: case Tab::CustomType:
    case Tab::CustomSize: case Tab::CustomRate: case Tab::CustomCount: case Tab::RouterServed: case Tab::RouterUpstream:
        return tap_entry(s, x, y);
    default: tap_pick(s, m, x, y); return Action::None;
    }
}

static Action tap(State &s, const ui_model_t &m, int x, int y)
{
    const Tab before = s.tab;
    const Action a = tap_screen(s, m, x, y);
    if (before == Tab::Log || s.tab == Tab::Log) { // going in or out of the Log: everything so far has been seen
        s.log_seen_ms = m.now_ms;
    }
    return a;
}

uint8_t usable_brightness(uint8_t stored)
{
    return stored < kBrightnessMin ? 160 : stored;
}

// Moves the brightness to the finger's x while the slider is held.
UI_NOINLINE void drag_slider(State &s, int x)
{
    s.brightness = brightness_at(x);
}

// The touch's start: a wake, a slider grab, a header touch (decided on release) or a press that fires now.
UI_NOINLINE Action touch_start(State &s, const ui_model_t &m, int x, int y)
{
    if (s.screen_off) { // a wake: the whole touch is ignored
        s.screen_off = false;
        s.touch_kind = State::TOUCH_IGNORED;
        return Action::None;
    }
    if (s.centre && y >= kBrightnessY && y < kBrightnessY + 50) {
        s.touch_kind = State::TOUCH_SLIDER;
        s.touch_brightness = s.brightness;
        drag_slider(s, x);
        return Action::None;
    }
    if (!s.centre && s.tab == Tab::RouterQr) { // the code takes any touch: a press that closes it, never a header or a swipe
        s.touch_kind = State::TOUCH_PRESS;
        return tap(s, m, x, y);
    }
    if (!s.centre && y < kTop) {
        s.touch_kind = State::TOUCH_HEADER;
        return Action::None;
    }
    if (s.centre) { // the panel acts on release, so a swipe up can close it without running a tile
        s.touch_kind = State::TOUCH_CENTRE;
        return Action::None;
    }
    s.touch_kind = State::TOUCH_PRESS;
    return tap(s, m, x, y);
}

// The release: the header's tap or swipe, the slider's save, or the open centre's tap or swipe up.
UI_NOINLINE Action touch_end(State &s, const ui_model_t &m)
{
    const int dx = s.touch_x - s.touch_x0, dy = s.touch_y - s.touch_y0;
    switch (s.touch_kind) {
    case State::TOUCH_SLIDER:
        if (dy <= -kSwipeMin && std::abs(dy) > std::abs(dx)) { // a swipe up closes the centre, and undoes the slide
            s.brightness = s.touch_brightness;
            close_centre(s);
            return Action::None;
        }
        return Action::SaveBrightness;
    case State::TOUCH_HEADER:
        if (dy >= kSwipeMin) {
            open_centre(s);
        } else if (std::abs(dx) < kTapSlop && std::abs(dy) < kTapSlop) {
            return tap(s, m, s.touch_x0, s.touch_y0); // a short press: the header's button, if any
        }
        return Action::None;
    case State::TOUCH_CENTRE:
        if (-dy >= kSwipeMin) {
            close_centre(s);
            return Action::None;
        }
        if (std::abs(dx) < kTapSlop && std::abs(dy) < kTapSlop) {
            return tap(s, m, s.touch_x0, s.touch_y0); // a short tap: the tile or the gap below the panel
        }
        return Action::None;
    case State::TOUCH_PRESS:
        return Action::None;
    default:
        return Action::None;
    }
}

Action touch(State &s, const ui_model_t &m, bool down, int x, int y)
{
    if (!down) {
        if (!s.touch_held) {
            return Action::None;
        }
        s.touch_held = false;
        return touch_end(s, m);
    }
    if (!s.touch_held) {
        s.touch_held = true;
        s.touch_x0 = s.touch_x = x;
        s.touch_y0 = s.touch_y = y;
        return touch_start(s, m, x, y);
    }
    s.touch_x = x;
    s.touch_y = y;
    if (s.touch_kind == State::TOUCH_SLIDER) {
        drag_slider(s, x);
    }
    return Action::None;
}

// The screen the header's Back goes to.
Tab parent(const State &s, const ui_model_t &m)
{
    switch (s.tab) {
    case Tab::Advanced: return Tab::Cable;
    case Tab::NetSettings: return Tab::Link;
    case Tab::PortVlan: return s.vlan_back;
    case Tab::RouterServed: case Tab::RouterUpstream: return Tab::Router;
    case Tab::RouterQr: return Tab::RouterRun;
    case Tab::RouterRun:
        // A failed join shows the keyboard on the running screen: its Back goes to the list.
        return m.router.on && m.router.config.up_wifi && wifi_view(s, m) == WifiView::Keys ? Tab::RouterNets : Tab::Home;
    case Tab::RouterNets: {
        if (!m.router.on) {
            return Tab::Home;
        }
        // The running screen would show this list, or its keyboard, again: Back goes Home instead of looping.
        const WifiView v = wifi_view_on(s, m, Tab::RouterRun);
        return m.router.config.up_wifi && (v == WifiView::List || v == WifiView::Keys) ? Tab::Home : Tab::RouterRun;
    }
    case Tab::RouterKeys: case Tab::RouterSaved: return Tab::RouterNets;
    case Tab::PickTarget: case Tab::PickPacket: case Tab::PickSize: case Tab::PickRate: case Tab::PickTime:
        return Tab::Load;
    case Tab::PickDevice: return Tab::PickTarget;
    case Tab::EnterIp: return Tab::PickDevice;
    case Tab::CustomTo: case Tab::CustomVlan: case Tab::CustomType: case Tab::CustomSize: case Tab::CustomRate:
    case Tab::CustomCount: case Tab::CustomFill:
        return Tab::Custom;
    case Tab::CustomDevice: case Tab::CustomMac: return Tab::CustomTo;
    default: return Tab::Home;
    }
}

static UI_NOINLINE void forget_password(State &s)
{
    if (s.tab != Tab::RouterKeys) {
        s.wifi_password[0] = 0;
    }
}

void settle(State &s, const ui_model_t &m)
{
    if (!s.booted) {
        s.booted = true;
        if (m.router.on) { // a router that was already running at start-up has its screen first
            go(s, Tab::RouterRun);
        }
    }
    if (m.router.on) {
        if (sealed_by_router(s.tab)) {
            go(s, Tab::Home);
        } else if (router_setup(s.tab)) {
            go(s, Tab::RouterRun);
        }
    } else if (router_screen(s.tab)) {
        go(s, Tab::Home);
    }
    if (s.tab == Tab::Traffic || s.tab == Tab::TrafficVlans) { // a list that shrank: its page is past the end
        s.page = traffic_page(s, m);
    }
    if (s.wifi_expect && !expecting(s, m)) {
        s.wifi_expect = false;
    }
    if (m.router.wifi_state == ROUTER_WIFI_JOINED && !s.wifi_expect) {
        forget_password(s); // the password was only for the join; the keyboard keeps it while it is up
    }
    if (m.router.on != s.centre_seen_on || m.router.state != s.centre_seen_state) {
        s.centre_confirm = false; // the router changed: a Stop asked for before is not carried over
    }
    s.centre_seen_on = m.router.on;
    s.centre_seen_state = m.router.state;
}

} // namespace ui
