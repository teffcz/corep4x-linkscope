#include "ui_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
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
constexpr int kTabH = 72;
constexpr int kTabY = kSize - kTabH;
constexpr int kTabW = kSize / static_cast<int>(Tab::Count);

struct Button {
    int x, y, w, h;
    const char *label;
    Action action;
};

constexpr int kThird = (kSize - 2 * kPad - 2 * 8) / 3;
constexpr int col(int i) { return kPad + i * (kThird + 8); }
constexpr int kHalf = (kSize - 2 * kPad - 8) / 2;

constexpr Button kTestButtons[] = {
    { col(0), 42, kThird, 64, "Auto", Action::SpeedAuto },
    { col(1), 42, kThird, 64, "100M", Action::Speed100 },
    { col(2), 42, kThird, 64, "10M", Action::Speed10 },
    { col(0), 150, kThird, 64, "Auto", Action::PairsAuto },
    { col(1), 150, kThird, 64, "MDI", Action::PairsMdi },
    { col(2), 150, kThird, 64, "MDIX", Action::PairsMdix },
    { kPad, 258, kHalf, 64, "Loopback", Action::Loopback },
    { kPad + kHalf + 8, 258, kHalf, 64, "Send", Action::OpenSend },
};
constexpr Button kSendButtons[] = {
    { col(0), 340, kThird, 60, "Quick", Action::PingQuick },
    { col(1), 340, kThird, 60, "Continuous", Action::PingContinuous },
    { col(2), 340, kThird, 60, "Start", Action::PingStart },
};
constexpr Button kCableButtons[] = {
    { kSize - kPad - 120, 338, 120, 60, "Reset", Action::ResetCounters },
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
    const int step = (h - 64) / 2;
    text_fit(g, fonts::DejaVu24, c, 40, y + 16, 410, v.title);
    text_fit(g, fonts::DejaVu18, kText, 40, y + 24 + step, 410, v.cause);
    text_fit(g, fonts::DejaVu18, kText, 40, y + 24 + 2 * step, 410, v.action);
}

void draw_link(LovyanGFX &g, const ui_model_t &m)
{
    const verdict_t v = link_monitor_verdict(&m.link, m.now_ms);
    const phy_sample_t &s = m.link.last;
    const bool up = m.link.phy_ok && s.link;

    verdict_panel(g, 12, 132, v);

    int y = 162;
    constexpr int step = 34;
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
    row(g, y += step, "IP address", m.ip[0] ? m.ip : "-");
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
    text(g, fonts::DejaVu18, status ? kWarn : kText, kPad, 348,
         status ? Str("%s", status) : Str("Symbol total  %llu", (unsigned long long)m.link.sym_total));
    text(g, fonts::DejaVu18, m.link.crc_total ? kBad : kText, kPad, 376,
         Str("CRC total  %llu", (unsigned long long)m.link.crc_total));
    button(g, kCableButtons[0], false);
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

void draw_test(LovyanGFX &g, const ui_model_t &m)
{
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Speed to offer");
    text(g, fonts::DejaVu18, kMuted, kPad, 122, "Wire pairs");
    text(g, fonts::DejaVu18, kMuted, kPad, 230, "Checks");
    const bool idle = m.link.phy_ok && m.loop_state != UI_LOOP_RUNNING;
    for (const Button &b : kTestButtons) {
        const int a = static_cast<int>(b.action);
        const bool selected = a == static_cast<int>(Action::SpeedAuto) + static_cast<int>(m.speed)
                              || a == static_cast<int>(Action::PairsAuto) + m.pairs;
        button(g, b, selected, idle);
    }
    const char *line = "Loopback tests only this device.";
    uint32_t color = kMuted;
    Str result("%u of %u frames came back intact", m.loop_good, m.loop_sent);
    switch (m.loop_state) {
    case UI_LOOP_RUNNING: line = "Testing..."; color = kText; break;
    case UI_LOOP_PASS: line = "Passed: this device works."; color = kGood; break;
    case UI_LOOP_FAIL: line = "Failed: fault inside this device."; color = kBad; break;
    default: break;
    }
    text(g, fonts::DejaVu18, color, kPad, 338, line);
    text(g, fonts::DejaVu18, kMuted, kPad, 370,
         m.loop_state == UI_LOOP_PASS || m.loop_state == UI_LOOP_FAIL ? result.s : "All but Send drop the link briefly.");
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
    text(g, fonts::DejaVu18, kMuted, x, 44, label);
    text(g, fonts::DejaVu24, color, x, 66, value);
}

void draw_results(LovyanGFX &g, const ui_model_t &m, const verdict_t &v)
{
    const ping_check_t &p = m.ping;
    const bool active = ping_check_active(&p), quick = p.mode == PING_QUICK;
    const uint64_t end = active ? m.now_us : p.end_us;
    const ping_bucket_t w = ping_check_recent(&p, end);
    char a[24];
    text_fit(g, fonts::DejaVu24, level_color(v.level), kPad, 10, kSize - 2 * kPad, v.title);

    milliseconds(a, w.replies ? (uint32_t)(w.rtt_total_us / w.replies) : 0);
    figure(g, kPad, "Average", w.replies ? a : "-");
    milliseconds(a, w.slowest_us);
    figure(g, col(1), "Slowest", w.replies ? a : "-", w.slow ? kWarn : kText);
    figure(g, col(2), "Slow replies", Str("%u", (unsigned)w.slow), w.slow ? kWarn : kText);

    reply_graph(g, p, end, 102, 160);
    if (quick && !active && v.level != VERDICT_GOOD) {
        text_fit(g, fonts::DejaVu18, kText, kPad, 267, kSize - 2 * kPad, v.action);
    } else {
        duration(a, (uint32_t)((end - p.start_us) / 1000));
        text(g, fonts::DejaVu18, kMuted, kPad, 267, quick ? "15s ago" : "10m ago");
        text(g, fonts::DejaVu18, kMuted, kSize / 2, 267, Str("%s %s", active ? "running" : "ran", a),
             textdatum_t::top_center);
        text(g, fonts::DejaVu18, kMuted, kSize - kPad, 267, active ? "now" : "end", textdatum_t::top_right);
    }

    if (quick) { // the sizes decide the verdict
        for (int s = 0; s < PING_SIZES; s++) {
            row(g, 292 + 24 * s, s == PING_LARGE ? "Large frames lost" : "Small frames lost",
                Str("%u of %u", (unsigned)p.lost[s], (unsigned)(p.lost[s] + p.answered[s])), p.lost[s] ? kWarn : kText);
        }
        return;
    }
    const uint64_t lost = p.lost[PING_SMALL] + p.lost[PING_LARGE];
    const uint64_t settled = lost + p.answered[PING_SMALL] + p.answered[PING_LARGE];
    duration(a, (uint32_t)((m.now_us - p.last_loss_us) / 1000));
    row(g, 292, "Lost", lost ? Str("%llu of %llu, last %s ago", (unsigned long long)lost, (unsigned long long)settled, a)
                             : Str("0 of %llu", (unsigned long long)settled), lost ? kWarn : kText);
    seconds(a, p.longest_outage_ms);
    row(g, 316, "Outages", Str("%u%s%s, %u link drop%s", (unsigned)p.outage_count, p.outage_count ? ", longest " : "",
                               p.outage_count ? a : "", (unsigned)p.link_drops, p.link_drops == 1 ? "" : "s"),
        p.outage_count || p.link_drops ? kWarn : kText);
}

void draw_intro(LovyanGFX &g, const ui_model_t &m, const verdict_t &v)
{
    text(g, fonts::DejaVu18, kMuted, kPad, 14, "Send check to gateway");
    text(g, fonts::DejaVu18, kText, kSize - kPad, 14, m.gateway[0] ? m.gateway : "-", textdatum_t::top_right);
    verdict_panel(g, 42, 118, v);
    text(g, fonts::DejaVu18, kMuted, kPad, 180, "Quick: 1000 pings in 10 seconds.");
    text(g, fonts::DejaVu18, kMuted, kPad, 210, "Continuous: 10 per second until stopped,");
    text(g, fonts::DejaVu18, kMuted, kPad, 240, "for faults that come and go.");
}

void draw_send(LovyanGFX &g, const ui_model_t &m)
{
    const ping_check_t &p = m.ping;
    const bool active = ping_check_active(&p);
    verdict_t v = ping_check_verdict(&p, m.now_us);
    if (!active && !m.ping_ready && p.state != PING_LINK_LOST) {
        v = { VERDICT_WARN, "Can't start yet", "There is no link or no IP address.", "See the Link tab." };
    }
    if (p.sent) {
        draw_results(g, m, v);
    } else {
        draw_intro(g, m, v);
    }

    for (Button b : kSendButtons) {
        const bool start = b.action == Action::PingStart;
        if (start && active) {
            b.label = "Stop";
        }
        button(g, b, !start && static_cast<int>(b.action) == static_cast<int>(Action::PingQuick) + m.ping_mode,
               start ? active || m.ping_ready : !active);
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

void draw(LovyanGFX &g, const ui_model_t &m, Tab tab)
{
    g.fillScreen(kBg);
    switch (tab) {
    case Tab::Link: draw_link(g, m); break;
    case Tab::Cable: draw_cable(g, m); break;
    case Tab::Peer: draw_peer(g, m); break;
    case Tab::Test: draw_test(g, m); break;
    case Tab::Log: draw_log(g, m); break;
    case Tab::Send: draw_send(g, m); break;
    default: break;
    }

    static const char *const names[] = { "Link", "Cable", "Peer", "Test", "Log" };
    static_assert(std::size(names) == static_cast<size_t>(Tab::Count));
    g.fillRect(0, kTabY, kSize, kTabH, kPanel);
    for (int i = 0; i < static_cast<int>(Tab::Count); i++) {
        const bool on = i == static_cast<int>(tab == Tab::Send ? Tab::Test : tab);
        if (on) {
            g.fillRect(i * kTabW, kTabY, kTabW, 5, kAccent);
        }
        text(g, fonts::DejaVu18, on ? kText : kMuted, i * kTabW + kTabW / 2, kTabY + kTabH / 2, names[i],
             textdatum_t::middle_center);
    }
}

Action hit(const ui_model_t &m, Tab tab, int x, int y)
{
    if (x < 0 || y < 0 || x >= kSize || y >= kSize) {
        return Action::None;
    }
    if (y >= kTabY) {
        return static_cast<Action>(static_cast<int>(Action::ShowLink) + x / kTabW);
    }
    if (tab == Tab::Test) {
        return find(kTestButtons, x, y);
    }
    if (tab == Tab::Send) {
        const Action a = find(kSendButtons, x, y);
        if (ping_check_active(&m.ping)) {
            return a == Action::PingStart ? Action::PingStop : Action::None;
        }
        return a == Action::PingStart && !m.ping_ready ? Action::None : a;
    }
    if (tab == Tab::Cable) {
        return find(kCableButtons, x, y);
    }
    return Action::None;
}

} // namespace ui
