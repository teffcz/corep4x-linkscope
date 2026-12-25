// Draws every screen in several states and saves PNGs. Fails if a button can't be tapped.
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "ui_view.hpp"

static int s_failed;

static void save(const std::string &dir, const char *name, const ui_model_t &m, const ui::State &state)
{
    M5Canvas c;
    c.setColorDepth(16);
    c.createSprite(ui::kSize, ui::kSize);
    ui::draw(c, m, state);
    size_t len = 0;
    void *png = c.createPng(&len, 0, 0, ui::kSize, ui::kSize);
    FILE *f = fopen((dir + "/" + name + ".png").c_str(), "wb");
    if (!png || !f || fwrite(png, 1, len, f) != len) {
        printf("FAIL: could not save %s\n", name);
        s_failed++;
    }
    if (f) {
        fclose(f);
    }
    free(png);
}

static void save(const std::string &dir, const char *name, const ui_model_t &m, ui::Tab tab)
{
    ui::State s;
    s.tab = tab;
    save(dir, name, m, s);
}

static void feed(ui_model_t &m, phy_sample_t s, int n, bool noisy = false)
{
    for (int i = 0; i < n; i++) {
        m.now_ms += LINK_SAMPLE_MS;
        s.packets += 40;
        s.sym_errors = noisy ? (i % 23 < 5 ? rand() % (1 << (i % 14)) : 0) : 0;
        s.crc_errors = noisy && i % 23 == 3;
        link_monitor_feed(&m.link, &s, m.now_ms);
    }
}

// Loses every nth large ping, or all of them if n is 1.
static void ping(ui_model_t &m, int ms, uint32_t n)
{
    for (int i = 0; i < ms; i++) {
        m.now_us += 1000;
        ping_check_tick(&m.ping, m.now_us);
        uint32_t seq;
        if (ping_check_next(&m.ping, m.now_us, &seq) && n != 1 && (!n || seq % 2 == 0 || seq % n)) {
            // Mostly 3 to 5 ms, with rare spikes.
            const uint32_t rtt = 3000 + rand() % 2000 + (rand() % 700 ? 0 : 10000 << rand() % 6);
            ping_check_reply(&m.ping, (uint16_t)seq, m.now_us + rtt);
        }
    }
}

#define CHECK(x) do { if (!(x)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); s_failed++; } } while (0)

static ui_model_t s_model;
static ui::State s_state;

// The poll: down with a position, or the release, which has none.
static ui::Action touch_at(bool down, int x, int y)
{
    return ui::touch(s_state, s_model, down, x, y);
}

// One press and release at a spot. The action of whichever of the two gives one.
static ui::Action tap(int x, int y)
{
    const ui::Action down = touch_at(true, x, y);
    const ui::Action up = touch_at(false, x, y);
    return down != ui::Action::None ? down : up;
}

// A drag from (x0, y0) to (x1, y1), released there. Like tap(), the action of whichever part gives one.
static ui::Action drag(int x0, int y0, int x1, int y1)
{
    const ui::Action down = touch_at(true, x0, y0);
    touch_at(true, (x0 + x1) / 2, (y0 + y1) / 2);
    touch_at(true, x1, y1);
    const ui::Action up = touch_at(false, 0, 0);
    return down != ui::Action::None ? down : up;
}

static ui::Action tap_on(ui::Tab tab, int x, int y)
{
    s_state.tab = tab;
    return tap(x, y);
}

static void test_taps()
{
    using ui::Action;
    using ui::Tab;
    s_state = ui::State{};
    CHECK(s_state.tab == Tab::Home);
    CHECK(tap(88, 150) == Action::None && s_state.tab == Tab::Cable);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);
    tap(240, 150); CHECK(s_state.tab == Tab::Link);
    tap(440, 56);  CHECK(s_state.tab == Tab::Home);
    tap(392, 150); CHECK(s_state.tab == Tab::Peer);   tap(440, 56);
    tap(88, 280);  CHECK(s_state.tab == Tab::Check);  tap(440, 56);
    tap(240, 280); CHECK(s_state.tab == Tab::Router); tap(440, 56);
    tap(392, 280); CHECK(s_state.tab == Tab::Log);    tap(440, 56);
    CHECK(tap_on(Tab::Cable, 270, 448) == Action::None && s_state.tab == Tab::Advanced);
    tap(40, 56); CHECK(s_state.tab == Tab::Cable);

    // Router on: the Test tools tile is grey, the Router tile opens the status, and forced screens go Home.
    s_model.router.on = true;
    s_state = ui::State{};
    ui::settle(s_state, s_model); CHECK(s_state.tab == Tab::RouterRun);
    s_state.tab = Tab::Home; ui::settle(s_state, s_model); CHECK(s_state.tab == Tab::Home);
    tap(88, 280); CHECK(s_state.tab == Tab::Home);
    tap(240, 280); CHECK(s_state.tab == Tab::RouterRun);
    s_state.tab = Tab::Advanced; ui::settle(s_state, s_model); CHECK(s_state.tab == Tab::Home);
    s_model.router.on = false;
    s_state = ui::State{};
    CHECK(tap_on(Tab::Cable, 400, 445) == Action::ResetCounters);
    // Advanced: wire pairs and loopback only.
    CHECK(tap_on(Tab::Advanced, 80, 150) == Action::PairsAuto);
    CHECK(tap(240, 150) == Action::PairsMdi);
    CHECK(tap(400, 150) == Action::PairsMdix);
    CHECK(tap(100, 260) == Action::Loopback);
    CHECK(tap(-1, 150) == Action::None);
    CHECK(tap(400, 260) == Action::None && s_state.tab == Tab::Advanced); // no speed or VLAN here

    // Network: the button opens the speed and VLAN settings, and is grey (no tap) while the router runs.
    s_state = ui::State();
    s_state.tab = Tab::Link;
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::NetSettings);
    s_state.tab = Tab::Link;
    s_model.router.on = true;
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::Link);
    s_model.router.on = false;

    // Settings: the speed offered is picked in place; the VLAN keypad's Back and OK return to the settings.
    s_state.tab = Tab::NetSettings;
    CHECK(tap(80, 154) == Action::SpeedAuto);
    CHECK(tap(240, 154) == Action::Speed100);
    CHECK(tap(400, 154) == Action::Speed10);
    CHECK(tap(240, 260) == Action::None && s_state.tab == Tab::PortVlan && s_state.vlan_back == Tab::NetSettings);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::NetSettings); // header Back
    tap(240, 260);
    CHECK(s_state.tab == Tab::PortVlan && !s_state.entry[0]);
    tap(240, 180); // 2
    tap(240, 370); // 0
    CHECK(tap(400, 450) == Action::SetVlan && s_state.vlan == 20 && s_state.tab == Tab::NetSettings);
    tap(240, 260);
    for (int i = 0; i < 4; i++) {
        tap(400, 310); // 9999
    }
    CHECK(tap(400, 450) == Action::None && s_state.tab == Tab::PortVlan);
    CHECK(tap(40, 56) == Action::None && s_state.vlan == 20 && s_state.tab == Tab::NetSettings);
    tap(240, 260);
    CHECK(tap(400, 450) == Action::SetVlan && s_state.vlan == 0 && s_state.tab == Tab::NetSettings); // empty: none
    s_model.router.on = true;
    CHECK(tap(240, 154) == Action::None && tap(240, 260) == Action::None && s_state.tab == Tab::NetSettings);
    s_model.router.on = false;
    CHECK(tap_on(Tab::Home, 88, 280) == Action::None && s_state.tab == Tab::Check);
    // Check: Quick and Continuous are a two-way choice above the full-width Start.
    CHECK(tap(360, 394) == Action::PingContinuous);
    CHECK(tap(240, 450) == Action::None); // no address yet
    CHECK(tap(120, 370) == Action::None); // above the choice: nothing
    s_model.send_ready = true;
    CHECK(tap(120, 394) == Action::PingQuick);
    CHECK(tap(20, 450) == Action::PingStart); // the edges of the full-width Start count
    ping_check_start(&s_model.ping, PING_QUICK, 1);
    CHECK(tap(240, 450) == Action::Stop);
    CHECK(tap(360, 394) == Action::None); // the mode is fixed during a run
    CHECK(tap(240, 100) == Action::None && s_state.tab == Tab::Load);
    CHECK(tap(240, 450) == Action::None); // the check is running
    ping_check_end(&s_model.ping, PING_STOPPED, 2);
    CHECK(tap(240, 450) == Action::LoadStart && s_state.load.to == LOAD_TO_GATEWAY);

    // Ping, 64 bytes, 50%
    tap(240, 200);
    CHECK(s_state.tab == Tab::PickPacket);
    tap(240, 240);
    CHECK(s_state.tab == Tab::Load && s_state.load.packet == LOAD_PING);
    tap(240, 240);
    tap(240, 140);
    CHECK(s_state.tab == Tab::Load && s_state.load.size == 64);
    tap(240, 260);
    tap(240, 240);
    CHECK(s_state.tab == Tab::Load && s_state.load.percent == 50);
    tap(240, 300);
    CHECK(s_state.tab == Tab::PickTime);
    tap(240, 385);
    CHECK(s_state.tab == Tab::Load && s_state.load.seconds == LOAD_UNTIL_STOPPED);

    // Broadcast lowers the rate and rules out ping. A higher rate needs a second tap.
    tap(240, 150);
    CHECK(s_state.tab == Tab::PickTarget);
    tap(240, 285);
    CHECK(s_state.load.to == LOAD_TO_BROADCAST && s_state.load.percent == 1 && s_state.load.packet == LOAD_TEST_FRAME);
    CHECK(s_state.load.seconds == LOAD_UNTIL_STOPPED);
    tap(240, 300);
    tap(240, 240);
    CHECK(s_state.tab == Tab::Load && s_state.load.seconds == 300);
    CHECK(tap(240, 450) == Action::LoadStart);
    tap(240, 200);
    tap(240, 240);
    CHECK(s_state.tab == Tab::PickPacket && s_state.load.packet == LOAD_TEST_FRAME);
    tap(40, 56); // header Back
    CHECK(s_state.tab == Tab::Load);
    tap(240, 260);
    tap(240, 190);
    CHECK(s_state.load.percent == 10);
    CHECK(tap(240, 450) == Action::None && s_state.confirm);
    CHECK(tap(240, 380) == Action::None && !s_state.confirm);
    CHECK(tap(240, 450) == Action::None && tap(240, 450) == Action::LoadStart);
    // Leaving Load drops the broadcast choice.
    tap(100, 100);
    tap(240, 100);
    CHECK(s_state.tab == Tab::Load && s_state.load.to == LOAD_TO_GATEWAY);

    // One device: from the list, then typed
    s_model.devices.count = 8;
    for (int i = 0; i < 8; i++) {
        s_model.devices.items[i].ip[0] = 10;
        s_model.devices.items[i].ip[3] = (uint8_t)(i + 1);
        s_model.devices.items[i].mac[0] = 2;
    }
    tap(240, 150);
    tap(240, 190);
    CHECK(s_state.tab == Tab::PickDevice);
    tap(120, 450); // More, on the left half of the bottom row
    CHECK(s_state.page == 1);
    tap(240, 240); // empty: the second page has two
    CHECK(s_state.tab == Tab::PickDevice);
    tap(240, 190);
    CHECK(s_state.tab == Tab::Load && s_state.load.to == LOAD_TO_DEVICE && s_state.load.ip[3] == 8);
    tap(240, 150);
    tap(240, 190);
    tap(400, 450);
    CHECK(s_state.tab == Tab::EnterIp);
    const char *const keys = "123456789.0";
    for (const char *c = "10.0.0.255"; *c; c++) {
        const int i = (int)(strchr(keys, *c) - keys);
        tap(80 + i % 3 * 150, 180 + i / 3 * 64);
    }
    CHECK(!strcmp(s_state.entry, "10.0.0.255"));
    tap(120, 450); // Delete
    CHECK(!strcmp(s_state.entry, "10.0.0.25"));
    tap(400, 450);
    CHECK(s_state.tab == Tab::Load && s_state.load.ip[0] == 10 && s_state.load.ip[3] == 25);

    // During a run, only Stop works.
    load_start(&s_model.load, &s_state.load, 1);
    CHECK(tap(240, 150) == Action::None && s_state.tab == Tab::Load);
    CHECK(tap(240, 450) == Action::Stop);
    CHECK(tap_on(Tab::Check, 400, 450) == Action::None);
    load_end(&s_model.load, LOAD_STOPPED, 2);

    // Custom: a typed MAC address works without an IP address.
    s_model.send_ready = false;
    s_model.link_ready = true;
    s_state.tab = Tab::Load;
    tap(400, 100);
    CHECK(s_state.tab == Tab::Custom && s_state.custom.to_gateway);
    CHECK(tap(240, 450) == Action::None);
    tap(240, 150);
    CHECK(s_state.tab == Tab::CustomTo);
    tap(240, 285);
    CHECK(s_state.tab == Tab::CustomMac);
    const auto type = [](const char *what, bool hex) {
        for (; *what; what++) {
            const char *const all = hex ? "0123456789ABCDEF" : "123456789 0";
            const int i = (int)(strchr(all, *what) - all), columns = hex ? 4 : 3;
            tap(40 + i % columns * (456 / columns), 180 + i / columns * 64);
        }
    };
    type("02ABCDEF012", true);
    tap(400, 450);
    CHECK(s_state.tab == Tab::CustomMac); // a digit short
    type("34", true); // one too many: ignored
    CHECK(!strcmp(s_state.entry, "02ABCDEF0123"));
    tap(400, 450);
    CHECK(s_state.tab == Tab::Custom && !s_state.custom.to_gateway && s_state.custom.mac[5] == 0x23);
    CHECK(tap(240, 450) == Action::CustomStart);
    const struct { int y; Tab tab; const char *bad, *good; bool hex; } fields[] = {
        { 180, Tab::CustomVlan, "4095", "20", false },   { 215, Tab::CustomType, "5FF", "86DD", true },
        { 245, Tab::CustomSize, "1519", "1518", false }, { 280, Tab::CustomRate, "1001", "200", false },
        { 310, Tab::CustomCount, "600001", "120001", false },
    };
    for (const auto &f : fields) {
        tap(240, f.y);
        CHECK(s_state.tab == f.tab && !s_state.entry[0]);
        type(f.bad, f.hex);
        CHECK(!strcmp(s_state.entry, f.bad));
        tap(400, 450);
        CHECK(s_state.tab == f.tab);
        for (size_t i = 0; i < strlen(f.bad); i++) {
            tap(120, 450); // Delete
        }
        type(f.good, f.hex);
        tap(400, 450);
        CHECK(s_state.tab == Tab::Custom);
    }
    const custom_config_t &c = s_state.custom;
    CHECK(c.vlan == 20 && c.type == 0x86dd && c.size == 1518 && c.rate == 200 && c.count == 120001);
    CHECK(tap(240, 450) == Action::None); // over 10 minutes
    tap(240, 310);
    type("5", false);
    tap(400, 450);
    CHECK(tap(240, 450) == Action::CustomStart);
    tap(240, 180);
    tap(400, 450); // empty: no VLAN
    CHECK(s_state.tab == Tab::Custom && c.vlan == 0);
    tap(240, 345);
    CHECK(s_state.tab == Tab::CustomFill);
    tap(240, 240);
    CHECK(s_state.tab == Tab::Custom && c.fill == FILL_ONES);
    tap(240, 150);
    tap(240, 240);
    CHECK(s_state.tab == Tab::Custom && custom_to_group(&c));
    CHECK(tap(240, 450) == Action::None); // 200 per second is too fast for broadcast
    tap(240, 280);
    type("100", false);
    tap(400, 450);
    CHECK(custom_to_group(&c) && tap(240, 450) == Action::CustomStart);
    custom_start(&s_model.custom, &c, 1);
    CHECK(tap(240, 150) == Action::None && s_state.tab == Tab::Custom);
    CHECK(tap(240, 450) == Action::Stop);
    s_model.send_ready = true;
    tap(240, 100);
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::Load); // busy
    CHECK(c.to_gateway && c.rate == 100); // leaving Custom drops only the broadcast choice
    custom_end(&s_model.custom, LOAD_STOPPED, 2);
    tap(400, 100);
    tap(240, 150);
    tap(240, 190);
    CHECK(s_state.tab == Tab::CustomDevice);
    tap(240, 140);
    CHECK(s_state.tab == Tab::Custom && !c.to_gateway);

    // Whatever is tapped, a run that starts is allowed, and group loads over 1% were confirmed.
    for (int i = 0; i < 300000; i++) {
        s_model.devices.count = (uint8_t)(rand() % 9);
        const ui::State before = s_state;
        const Action a = tap(rand() % 480, rand() % 480);
        if (a == Action::LoadStart) {
            const load_config_t &c = s_state.load;
            CHECK(!load_config_error(&c));
            CHECK(!load_to_group(c.to) || c.percent == 1 || before.confirm);
        }
        CHECK(a != Action::SetVlan || s_state.vlan <= 4094);
        CHECK(a != Action::CustomStart || !custom_config_error(&s_state.custom));
        // The VLAN keypad opened from a Custom screen keeps a broadcast target: it comes back to that screen.
        const bool from_custom = s_state.vlan_back >= Tab::Custom && s_state.vlan_back <= Tab::CustomFill;
        CHECK(s_state.tab == Tab::Custom || s_state.tab > Tab::Custom || !custom_to_group(&s_state.custom)
              || (s_state.tab == Tab::PortVlan && from_custom));
        if (s_failed > 10) {
            return;
        }
    }
}


// The header's Back takes each picker and keypad to the screen it was opened from, keeping the settings. The
// old in-content Back is gone: a tap where it was changes nothing about the screen.
static void test_header_back()
{
    using ui::Action;
    using ui::Tab;
    struct Case { Tab tab, back; };
    static const Case cases[] = {
        { Tab::PickTarget, Tab::Load }, { Tab::PickPacket, Tab::Load }, { Tab::PickSize, Tab::Load },
        { Tab::PickRate, Tab::Load }, { Tab::PickTime, Tab::Load }, { Tab::PickDevice, Tab::PickTarget },
        { Tab::EnterIp, Tab::PickDevice }, { Tab::CustomTo, Tab::Custom }, { Tab::CustomDevice, Tab::CustomTo },
        { Tab::CustomMac, Tab::CustomTo }, { Tab::CustomVlan, Tab::Custom }, { Tab::CustomType, Tab::Custom },
        { Tab::CustomSize, Tab::Custom }, { Tab::CustomRate, Tab::Custom }, { Tab::CustomCount, Tab::Custom },
        { Tab::CustomFill, Tab::Custom }, { Tab::PortVlan, Tab::NetSettings }, { Tab::PortVlan, Tab::Advanced },
        { Tab::RouterServed, Tab::Router }, { Tab::RouterUpstream, Tab::Router },
    };
    for (const Case &c : cases) {
        ui::State base;
        base.load.percent = 10;
        base.load.size = 512;
        base.custom.rate = 200;
        base.vlan = 20;
        base.router.served = 10;
        base.vlan_back = c.back == Tab::Advanced ? Tab::Advanced : Tab::NetSettings;
        base.tab = c.tab;
        s_model.devices.count = 8;
        s_state = base;
        const Tab expected = c.tab == Tab::PortVlan ? base.vlan_back : c.back;
        CHECK(tap(40, 56) == Action::None && s_state.tab == expected);
        CHECK(s_state.load.percent == 10 && s_state.load.size == 512 && s_state.custom.rate == 200);
        CHECK(s_state.vlan == 20 && s_state.router.served == 10);
        s_state = base;
        CHECK(tap(20, 450) == Action::None && s_state.tab == c.tab); // where the old Back was
    }
    // Pickers that serve a device list: the header's Back, and the pages stay where they are.
    s_state = ui::State();
    s_state.tab = Tab::PickDevice;
    s_state.page = 1;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::PickTarget && s_state.page == 1);
    s_state = ui::State();
    s_state.tab = Tab::PickDevice;
    s_state.page = 1;
    CHECK(tap(120, 450) == Action::None && s_state.page == 0 && s_state.tab == Tab::PickDevice); // More wraps
    s_state.page = 0;
    s_state.load.to = LOAD_TO_GATEWAY;
    s_state.tab = Tab::PickPacket;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Load);
}

// Router mode: the setup from the Home screen, the keypads, and the status screen while it serves.
static void router_key(char c)
{
    const char *keys = "123456789 0";
    const int i = (int)(strchr(keys, c) - keys);
    tap(16 + i % 3 * 152 + 40, 160 + i / 3 * 64 + 20);
}

static void test_router_taps()
{
    using ui::Action;
    using ui::Tab;
    s_state = ui::State();
    s_model.router = {};

    s_model.router.config = { 0, 0, false, false };
    CHECK(tap_on(Tab::Home, 240, 280) == Action::None && s_state.tab == Tab::Router);
    CHECK(s_state.router.served == 0 && s_state.router.upstream == 0);
    CHECK(tap(320, 450) == Action::None && s_state.tab == Tab::Router); // served and upstream are equal
    CHECK(tap(240, 248) == Action::None && s_state.tab == Tab::RouterServed);
    router_key('1');
    router_key('0');
    CHECK(tap(400, 450) == Action::None && s_state.tab == Tab::Router && s_state.router.served == 10);
    CHECK(tap(240, 450) == Action::RouterStart);

    tap(240, 248);
    router_key('4');
    router_key('0');
    router_key('9');
    router_key('5');
    CHECK(tap(400, 450) == Action::None && s_state.tab == Tab::RouterServed && s_state.router.served == 10);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Router && s_state.router.served == 10); // header Back

    tap(240, 248);
    CHECK(tap(400, 450) == Action::None && s_state.tab == Tab::Router && s_state.router.served == 0); // empty: untagged

    CHECK(tap(240, 296) == Action::None && s_state.tab == Tab::RouterUpstream);
    router_key('2');
    router_key('0');
    CHECK(tap(400, 450) == Action::None && s_state.tab == Tab::Router && s_state.router.upstream == 20);
    CHECK(tap(240, 450) == Action::RouterStart); // served untagged, upstream 20: allowed
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home); // header Back

    // While the router runs, only its Stop works; the header's Home still goes Home.
    s_model.router.on = true;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 450) == Action::RouterStop);
    CHECK(tap(400, 150) == Action::None && tap(100, 370) == Action::None);
    CHECK(s_state.tab == Tab::RouterRun);
    CHECK(tap(440, 56) == Action::None && s_state.tab == Tab::Home);
    s_model.router = {};
    s_state = ui::State();
}

// Wi-Fi served side: the setup choice, its password button, and the QR code on the status screen.
static void test_wifi_taps()
{
    using ui::Action;
    using ui::Tab;
    s_state = ui::State();
    s_model.router = {};
    s_model.router.config = { 0, 0, false, false };

    CHECK(tap_on(Tab::Home, 240, 280) == Action::None && s_state.tab == Tab::Router);
    CHECK(tap(391, 146) == Action::None && s_state.router.wifi); // Wi-Fi
    CHECK(tap(235, 146) == Action::None && !s_state.router.wifi); // Cable VLAN again
    tap(391, 146);
    CHECK(tap(240, 248) == Action::None && s_state.tab == Tab::Router); // served is the network: no keypad
    CHECK(tap(240, 296) == Action::None && s_state.tab == Tab::RouterUpstream);
    router_key('2');
    router_key('0');
    CHECK(tap(400, 450) == Action::None && s_state.tab == Tab::Router && s_state.router.upstream == 20);
    CHECK(tap(240, 450) == Action::RouterStart);
    s_state.router.upstream = 0;
    CHECK(tap(240, 450) == Action::RouterStart); // untagged upstream, served ignored
    CHECK(tap(440, 344) == Action::RouterNewPassword && s_state.tab == Tab::Router);
    CHECK(tap(200, 344) == Action::None && s_state.tab == Tab::Router); // the password itself is not a button

    // Running with Wi-Fi: the code is on the screen, a tap on it fills the screen. Stop covers the bottom row.
    s_model.router.on = true;
    s_model.router.config = { 0, 0, true, false };
    s_model.router.state = ROUTER_SERVING;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(120, 450) == Action::RouterStop);
    CHECK(tap(350, 450) == Action::RouterStop);
    CHECK(tap(350, 280) == Action::None && s_state.tab == Tab::RouterRun); // the figures are not a button
    CHECK(tap(120, 300) == Action::None && s_state.tab == Tab::RouterQr);
    CHECK(tap(240, 320) == Action::None && s_state.tab == Tab::RouterRun);
    s_model.router.state = ROUTER_NO_WIFI;
    CHECK(tap(120, 300) == Action::None && s_state.tab == Tab::RouterRun); // no code while the module is not answering
    s_model.router.state = ROUTER_SERVING;
    CHECK(tap(120, 450) == Action::RouterStop); // Stop still works from any state

    // Without Wi-Fi there is no QR: Stop covers the whole row.
    s_model.router.config = { 10, 0, false, false };
    s_state.tab = Tab::RouterRun;
    CHECK(tap(350, 450) == Action::RouterStop && s_state.tab == Tab::RouterRun);

    // A code that is no longer valid closes on the next tap, and the status shows again.
    s_model.router.config = { 0, 0, true, false };
    s_state.tab = Tab::RouterQr;
    s_model.router.state = ROUTER_NO_WIFI;
    CHECK(tap(10, 90) == Action::None && s_state.tab == Tab::RouterRun);

    s_model.router = {};
    s_state = ui::State();
}

// Wi-Fi upstream: the setup choices, the running screen, the list, the keyboard and the saved list. Key and row
// positions are the ones the screens draw: keys are 45 px apart, five rows of ten from y 80, the control row at 280.
static const char *const kKeyRows[3][5] = {
    { "qwertyuiop", "asdfghjkl", "zxcvbnm", nullptr, nullptr },
    { "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM", nullptr, nullptr },
    { "1234567890", "!\"#$%&'()*", "+,-./:;<=>", "?@[\\]^_`{|", "}~" },
};
static constexpr int kShiftX = 57, kNumX = 147, kSpaceX = 282, kDeleteX = 417, kControlY = 378;

// The centre of a key on the given page, or false if the page has none.
static bool key_centre(int page, char c, int *x, int *y)
{
    for (int r = 0; r < 5; r++) {
        const char *row = kKeyRows[page][r];
        if (!row) {
            break;
        }
        const int n = (int)strlen(row);
        for (int i = 0; i < n; i++) {
            if (row[i] == c) {
                *x = 16 + (10 - n) * 45 / 2 + i * 45 + 18;
                *y = 160 + r * 40 + 18;
                return true;
            }
        }
    }
    return false;
}

// Types one character on the keyboard, switching the page first when needed.
static void type_key(char c)
{
    if (c == ' ') {
        tap(kSpaceX, kControlY);
        return;
    }
    const int page = islower((unsigned char)c) ? 0 : isupper((unsigned char)c) ? 1 : 2;
    for (int tries = 0; tries < 3 && s_state.keys_page != page; tries++) {
        if (page == 2) {
            tap(kNumX, kControlY); // 123
        } else {
            tap(kShiftX, kControlY); // shift between the letter pages; abc on the symbol page
        }
    }
    int x = 0, y = 0;
    key_centre(page, c, &x, &y);
    tap(x, y);
}

// Back to the start of a new entry, keeping the page.
static void reset_wifi_view()
{
    const uint8_t page = s_state.keys_page;
    s_state = ui::State();
    s_state.keys_page = page;
    s_model.router.wifi_state = ROUTER_WIFI_SEARCHING;
}

static void test_wifi_upstream()
{
    using ui::Action;
    using ui::Tab;
    s_state = ui::State();
    s_model = ui_model_t();

    // Setup: one side is Wi-Fi at a time.
    s_model.router.config = { 0, 0, false, false };
    CHECK(tap_on(Tab::Home, 240, 280) == Action::None && s_state.tab == Tab::Router);
    CHECK(tap(391, 198) == Action::None && s_state.router.up_wifi && !s_state.router.wifi); // upstream Wi-Fi
    CHECK(tap(391, 146) == Action::None && s_state.router.wifi && !s_state.router.up_wifi); // served Wi-Fi sets upstream to cable
    CHECK(tap(235, 198) == Action::None && !s_state.router.up_wifi && s_state.router.wifi);
    CHECK(tap(235, 146) == Action::None && !s_state.router.wifi);
    CHECK(tap(391, 198) == Action::None && s_state.router.up_wifi && !s_state.router.wifi);
    CHECK(tap(240, 248) == Action::None && s_state.tab == Tab::RouterServed); // served VLAN still asked
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Router);
    CHECK(tap(240, 296) == Action::None && s_state.tab == Tab::Router); // network row: asked after start, no keypad
    CHECK(tap(240, 450) == Action::RouterStart);

    // Running and joined: Change network opens the list at once, Stop works.
    s_model.router = {};
    s_model.router.on = true;
    s_model.router.config = { 0, 0, false, true };
    s_model.router.state = ROUTER_SERVING;
    s_model.router.wifi_state = ROUTER_WIFI_JOINED;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Home");
    s_model.router.rssi = -55;
    s_model.now_ms = 10000;
    s_state = ui::State();
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 394) == Action::RouterWifiChange && s_state.tab == Tab::RouterNets); // the row
    s_state.tab = Tab::RouterRun;
    CHECK(tap(350, 450) == Action::RouterStop);
    CHECK(tap(350, 280) == Action::None && s_state.tab == Tab::RouterRun); // the figures are not a button

    // Starting and module-down keep their own screen, with Stop.
    s_model.router.state = ROUTER_STARTING;
    CHECK(tap(120, 450) == Action::RouterStop && s_state.tab == Tab::RouterRun); // Stop covers the row
    CHECK(tap(350, 450) == Action::RouterStop);
    s_model.router.state = ROUTER_NO_WIFI;
    CHECK(tap(120, 450) == Action::RouterStop && s_state.tab == Tab::RouterRun);
    CHECK(tap(350, 450) == Action::RouterStop);
    s_model.router.state = ROUTER_SERVING;

    // The list: 5 a page. Row 2 is unsupported, row 0 is saved, row 1 needs a password.
    s_model.router.wifi_state = ROUTER_WIFI_PICK;
    s_model.router.net_count = 7;
    const char *names[] = { "Home", "Cafe", "Office", "Anna\xE2\x80\x99s Caf\xC3\xA9 Wi-Fi Lounge 2.4G", "Sixth", "Seventh", "Eighth" };
    const router_security_t sec[] = { ROUTER_NET_OPEN, ROUTER_NET_PASSWORD_NEEDED, ROUTER_NET_UNSUPPORTED, ROUTER_NET_PASSWORD_NEEDED, ROUTER_NET_OPEN, ROUTER_NET_OPEN, ROUTER_NET_OPEN };
    for (int i = 0; i < 7; i++) {
        snprintf(s_model.router.nets[i].ssid, sizeof(s_model.router.nets[i].ssid), "%s", names[i]);
        s_model.router.nets[i].rssi = (int8_t)(-50 - 3 * i);
        s_model.router.nets[i].security = (uint8_t)sec[i];
    }
    CHECK(strlen(names[3]) == 32);
    snprintf(s_model.router.saved[0], sizeof(s_model.router.saved[0]), "Home");
    s_model.router.saved_count = 1;
    s_state.tab = Tab::RouterNets;
    CHECK(tap(240, 237) == Action::None && s_state.tab == Tab::RouterNets); // unsupported: not tappable
    CHECK(tap(240, 141) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Home") && s_state.wifi_use_saved
          && s_state.tab == Tab::RouterRun); // saved: joins without the keyboard
    reset_wifi_view();
    s_state.tab = Tab::RouterNets;
    CHECK(tap(240, 189) == Action::None && s_state.tab == Tab::RouterKeys); // password needed, not saved
    CHECK(!strcmp(s_state.wifi_ssid, "Cafe") && !s_state.wifi_password[0]);
    CHECK(tap(120, 450) == Action::None && s_state.tab == Tab::RouterKeys); // no Back in the content
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets); // header Back
    CHECK(tap(240, 285) == Action::None && s_state.tab == Tab::RouterKeys && !strcmp(s_state.wifi_ssid, names[3]));
    CHECK(tap(120, 450) == Action::None);
    reset_wifi_view();
    s_state.tab = Tab::RouterNets;
    CHECK(tap(240, 333) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Sixth") && s_state.tab == Tab::RouterRun
          && !s_state.wifi_use_saved && !s_state.wifi_password[0]); // open: joins at once, with no password
    reset_wifi_view();
    s_state.tab = Tab::RouterNets;
    s_state.page = 1;                                        // the list shrank: page 1 no longer has rows
    s_model.router.net_count = 3;
    CHECK(tap(240, 141) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Home"));
    s_model.router.net_count = 7;
    reset_wifi_view();
    s_state.tab = Tab::RouterNets;
    CHECK(tap(392, 388) == Action::None && s_state.page == 1); // More
    CHECK(tap(392, 388) == Action::None && s_state.page == 0);
    s_model.router.wifi_state = ROUTER_WIFI_SEARCHING;
    CHECK(tap(240, 388) == Action::None); // Rescan is grey while the router is searching: nothing to rescan
    s_model.router.wifi_state = ROUTER_WIFI_PICK;
    CHECK(tap(240, 388) == Action::RouterWifiRescan); // Rescan: only a scan, not Change network
    CHECK(tap(240, 450) == Action::RouterStop);
    CHECK(tap(88, 388) == Action::None && s_state.tab == Tab::RouterSaved); // Saved
    s_model.router.saved_count = 2;
    snprintf(s_model.router.saved[1], sizeof(s_model.router.saved[1]), "Office");
    CHECK(tap(358, 145) == Action::None && s_state.tab == Tab::RouterSaved); // Up on the first: nothing
    CHECK(tap(358, 193) == Action::RouterWifiUp && !strcmp(s_state.wifi_ssid, "Office"));
    CHECK(tap(428, 145) == Action::RouterWifiForget && !strcmp(s_state.wifi_ssid, "Home"));
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::RouterSaved); // no Back in the content
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets); // header Back

    // The keyboard: every printable ASCII character types, and Delete takes it back off.
    reset_wifi_view();
    s_model.router.wifi_state = ROUTER_WIFI_PICK;
    s_state.tab = Tab::RouterKeys;
    snprintf(s_state.wifi_ssid, sizeof(s_state.wifi_ssid), "Cafe");
    for (int c = 0x20; c <= 0x7e; c++) {
        type_key((char)c);
        CHECK(s_state.wifi_password[strlen(s_state.wifi_password) - 1] == (char)c);
        tap(kDeleteX, kControlY);
    }
    CHECK(!s_state.wifi_password[0] && s_state.tab == Tab::RouterKeys);
    CHECK(tap(240, 450) == Action::None); // Join: nothing under 8
    for (const char c : std::string("abcdefg")) {
        type_key(c);
    }
    CHECK(tap(240, 450) == Action::None && !strcmp(s_state.wifi_password, "abcdefg")); // 7 characters
    type_key('h');
    CHECK(tap(240, 450) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Cafe")
          && !strcmp(s_state.wifi_password, "abcdefgh") && !s_state.wifi_use_saved && s_state.tab == Tab::RouterRun);

    // Joining: a tap on the keyboard does nothing, even though the model still has the old state.
    s_model.now_ms += 100;
    CHECK(tap(98, 178) == Action::None && !strcmp(s_state.wifi_password, "abcdefgh") && s_state.tab == Tab::RouterRun);
    s_model.router.wifi_state = ROUTER_WIFI_JOINING;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Cafe");
    CHECK(tap(98, 178) == Action::None && !strcmp(s_state.wifi_password, "abcdefgh"));
    CHECK(tap(240, 394) == Action::RouterWifiChange && s_state.tab == Tab::RouterNets); // the row

    // Wrong password: the keyboard comes back with the text kept, and it types on.
    reset_wifi_view();
    s_model.router.wifi_state = ROUTER_WIFI_WRONG_PASSWORD;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Cafe");
    snprintf(s_state.wifi_password, sizeof(s_state.wifi_password), "abcdefgh");
    s_state.tab = Tab::RouterRun;
    type_key('x');
    CHECK(!strcmp(s_state.wifi_password, "abcdefghx"));
    tap(kDeleteX, kControlY);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets); // header Back from the failed join to the list
    s_model.router.wifi_state = ROUTER_WIFI_NOT_FOUND;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 450) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Cafe") && s_state.tab == Tab::RouterRun);

    // A failed join for Home, then Back and Cafe picked: the keyboard is for Cafe, and Join joins Cafe.
    reset_wifi_view();
    s_model.router.wifi_state = ROUTER_WIFI_WRONG_PASSWORD;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Home");
    s_state.tab = Tab::RouterNets;
    CHECK(tap(240, 189) == Action::None && s_state.tab == Tab::RouterKeys && !strcmp(s_state.wifi_ssid, "Cafe"));
    for (const char c : std::string("abcdefgh")) {
        type_key(c);
    }
    CHECK(tap(240, 450) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Cafe")
          && !strcmp(s_state.wifi_password, "abcdefgh") && s_state.tab == Tab::RouterRun);
    reset_wifi_view();
    s_model.router.wifi_state = ROUTER_WIFI_SEARCHING;

    // Reconnecting keeps the running screen, Change network still works.
    reset_wifi_view();
    s_model.router.wifi_state = ROUTER_WIFI_REJOINING;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 394) == Action::RouterWifiChange);

    s_model.router = {};
    s_state = ui::State();
}

// Header and Home: Back and Home buttons, the status bar takes no taps, parents, and the router taking screens over.
static void test_navigation()
{
    using ui::Action;
    using ui::Tab;
    s_state = ui::State();
    s_model = ui_model_t();

    // Home has no Back or Home buttons, so its header taps open the control centre, as the status bar's do.
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home && s_state.centre);
    tap(240, 450);
    CHECK(tap(440, 56) == Action::None && s_state.tab == Tab::Home && s_state.centre);
    tap(240, 450);
    tap(240, 150);
    CHECK(tap(240, 10) == Action::None && s_state.tab == Tab::Link && s_state.centre); // the status bar
    tap(240, 450);
    CHECK(tap(440, 56) == Action::None && s_state.tab == Tab::Home);

    // Back from Load goes Home and drops the broadcast choice, as leaving Load always did.
    s_state = ui::State();
    load_set_target(&s_state.load, LOAD_TO_BROADCAST);
    s_state.tab = Tab::Load;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home && s_state.load.to == LOAD_TO_GATEWAY);

    // Parents of the nested screens.
    const struct { Tab from, to; } parents[] = {
        { Tab::Advanced, Tab::Cable }, { Tab::NetSettings, Tab::Link }, { Tab::PickDevice, Tab::PickTarget },
        { Tab::EnterIp, Tab::PickDevice }, { Tab::PickTime, Tab::Load }, { Tab::CustomDevice, Tab::CustomTo },
        { Tab::CustomCount, Tab::Custom }, { Tab::RouterServed, Tab::Router }, { Tab::RouterKeys, Tab::RouterNets },
        { Tab::Router, Tab::Home }, { Tab::Check, Tab::Home }, { Tab::RouterSaved, Tab::RouterNets },
    };
    for (const auto &p : parents) {
        s_state = ui::State();
        s_state.tab = p.from;
        CHECK(tap(40, 56) == Action::None && s_state.tab == p.to);
    }

    // The Cable screen's Advanced is locked while the router runs.
    s_state = ui::State();
    s_state.tab = Tab::Cable;
    s_model.router.on = true;
    CHECK(tap(270, 448) == Action::None && s_state.tab == Tab::Cable);
    s_model.router.on = false;
    CHECK(tap(270, 448) == Action::None && s_state.tab == Tab::Advanced);

    // The router taking over and giving back the screens.
    s_state = ui::State();
    s_state.tab = Tab::Router;
    s_model.router.on = true;
    ui::settle(s_state, s_model);
    CHECK(s_state.tab == Tab::RouterRun);
    s_state.tab = Tab::RouterNets;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterRun); // Back from the list
    s_state.tab = Tab::Advanced;
    ui::settle(s_state, s_model);
    CHECK(s_state.tab == Tab::Home);
    s_state.tab = Tab::NetSettings; // sealed like the other tests that need the router off
    ui::settle(s_state, s_model);
    CHECK(s_state.tab == Tab::Home);
    s_model.router.on = false;
    s_state.tab = Tab::RouterRun;
    ui::settle(s_state, s_model);
    CHECK(s_state.tab == Tab::Home);
    s_state = ui::State();
    s_model = ui_model_t();
}

// The new layout: one full-width primary button per screen, Change network as a row, and no in-content Back.
static void test_router_layout()
{
    using ui::Action;
    using ui::Tab;
    s_state = ui::State();
    s_model = ui_model_t();

    // Setup: Start router covers the bottom row; the old Back place does nothing; the header goes Home.
    s_model.router.config = { 0, 0, false, false };
    s_state.tab = Tab::Router;
    s_state.router = { 10, 20, false, false };
    CHECK(tap(60, 450) == Action::RouterStart && s_state.tab == Tab::Router); // no Back in the content: Start covers it
    CHECK(tap(400, 450) == Action::RouterStart);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);

    // The keyboard: Join covers the bottom row; the old Back place does nothing.
    s_model.router.wifi_state = ROUTER_WIFI_PICK;
    s_state = ui::State();
    s_state.tab = Tab::RouterKeys;
    snprintf(s_state.wifi_password, sizeof(s_state.wifi_password), "abcdefgh");
    snprintf(s_state.wifi_ssid, sizeof(s_state.wifi_ssid), "Cafe");
    CHECK(tap(120, 450) == Action::RouterWifiJoin && s_state.tab == Tab::RouterRun);
    s_state.tab = Tab::RouterKeys;
    s_state.wifi_expect = false;
    CHECK(tap(400, 450) == Action::RouterWifiJoin);
    s_state.tab = Tab::RouterKeys;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets); // header Back to the list

    // Joined and joining: Change network is a row above the full-width Stop router.
    s_model.router = {};
    s_model.router.on = true;
    s_model.router.config = { 0, 0, false, true };
    s_model.router.state = ROUTER_SERVING;
    s_model.router.wifi_state = ROUTER_WIFI_JOINED;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Home");
    s_model.now_ms = 10000;
    s_state = ui::State();
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 394) == Action::RouterWifiChange && s_state.tab == Tab::RouterNets);
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 450) == Action::RouterStop && s_state.tab == Tab::RouterRun);
    CHECK(tap(240, 200) == Action::None && s_state.tab == Tab::RouterRun); // the figures are not a row
    s_model.router.wifi_state = ROUTER_WIFI_JOINING;
    CHECK(tap(240, 394) == Action::RouterWifiChange && s_state.tab == Tab::RouterNets);
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 450) == Action::RouterStop && s_state.tab == Tab::RouterRun);

    // Header Back from the running screen: a failed join's keyboard goes to the list, the joined screen goes Home.
    s_model.router.wifi_state = ROUTER_WIFI_WRONG_PASSWORD;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Cafe");
    s_state = ui::State();
    s_state.tab = Tab::RouterRun;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets);
    s_model.router.wifi_state = ROUTER_WIFI_JOINED;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);

    // Saved list: no Back in the content; the header goes to the list.
    s_model.router.wifi_state = ROUTER_WIFI_PICK;
    s_state = ui::State();
    s_state.tab = Tab::RouterSaved;
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::RouterSaved);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets);

    s_model.router = {};
    s_state = ui::State();
}

// Screens of the Wi-Fi upstream, saved as PNGs and checked by eye.
static void save_wifi_upstream(const std::string &dir)
{
    using ui::Tab;
    ui_model_t m = {};
    m.router.config = { 0, 0, false, true };
    ui::State st;
    st.tab = Tab::Router;
    st.router = { 0, 0, false, true };
    save(dir, "wifi_up_setup", m, st);
    st.router = { 10, 0, false, true };
    save(dir, "wifi_up_setup_vlan", m, st);
    // A failed join for Home, and Cafe picked from the list: the keyboard is for Cafe, with no failure line.
    m.router.config = { 0, 0, false, true };
    m.router.wifi_state = ROUTER_WIFI_WRONG_PASSWORD;
    snprintf(m.router.joined_ssid, sizeof(m.router.joined_ssid), "Home");
    st.tab = Tab::RouterKeys;
    snprintf(st.wifi_ssid, sizeof(st.wifi_ssid), "Cafe");
    save(dir, "wifi_up_keys_new_network", m, st);
    m.router.wifi_state = ROUTER_WIFI_SEARCHING;

    m.router.on = true;
    m.router.state = ROUTER_SERVING;
    m.router.wifi_state = ROUTER_WIFI_JOINED;
    snprintf(m.router.joined_ssid, sizeof(m.router.joined_ssid), "Anna\xE2\x80\x99s Caf\xC3\xA9 Wi-Fi Lounge 2.4G");
    m.router.rssi = -58;
    snprintf(m.router.served_ip, sizeof(m.router.served_ip), "192.168.50.1");
    snprintf(m.router.upstream_ip, sizeof(m.router.upstream_ip), "192.168.100.123");
    m.router.clients = 3;
    m.router.from_upstream_kbps = 52345;
    m.router.to_upstream_kbps = 1200;
    save(dir, "wifi_up_running", m, Tab::RouterRun);
    m.router.wifi_state = ROUTER_WIFI_REJOINING;
    save(dir, "wifi_up_rejoining", m, Tab::RouterRun);
    m.router.state = ROUTER_STARTING;
    save(dir, "wifi_up_starting", m, Tab::RouterRun);
    m.router.state = ROUTER_NO_WIFI;
    save(dir, "wifi_up_no_module", m, Tab::RouterRun);
    m.router.state = ROUTER_SERVING;
    m.router.wifi_state = ROUTER_WIFI_JOINING;
    save(dir, "wifi_up_joining", m, Tab::RouterRun);

    m.router.wifi_state = ROUTER_WIFI_PICK;
    m.router.net_count = 7;
    const char *names[] = { "Home", "Cafe", "Office", "Anna\xE2\x80\x99s Caf\xC3\xA9 Wi-Fi Lounge 2.4G", "Sixth", "Seventh", "Eighth" };
    const router_security_t sec[] = { ROUTER_NET_OPEN, ROUTER_NET_PASSWORD_NEEDED, ROUTER_NET_UNSUPPORTED, ROUTER_NET_PASSWORD_NEEDED, ROUTER_NET_OPEN, ROUTER_NET_OPEN, ROUTER_NET_OPEN };
    for (int i = 0; i < 7; i++) {
        snprintf(m.router.nets[i].ssid, sizeof(m.router.nets[i].ssid), "%s", names[i]);
        m.router.nets[i].rssi = (int8_t)(-50 - 3 * i);
        m.router.nets[i].security = (uint8_t)sec[i];
    }
    snprintf(m.router.saved[0], sizeof(m.router.saved[0]), "Home");
    m.router.saved_count = 1;
    ui::State ls;
    ls.tab = Tab::RouterNets;
    save(dir, "wifi_up_list", m, ls);
    ls.page = 1;
    save(dir, "wifi_up_list_page2", m, ls);
    m.router.net_count = 0;
    ls.page = 0;
    save(dir, "wifi_up_list_empty", m, ls);

    m.router.net_count = 7;
    ui::State ks;
    ks.tab = Tab::RouterKeys;
    snprintf(ks.wifi_ssid, sizeof(ks.wifi_ssid), "%s", names[3]);
    save(dir, "wifi_up_keys_empty", m, ks);
    snprintf(ks.wifi_password, sizeof(ks.wifi_password), "k7m4p2qx");
    save(dir, "wifi_up_keys_typed", m, ks);
    ks.keys_page = 1;
    snprintf(ks.wifi_password, sizeof(ks.wifi_password), "K7m4p2qx!#%%&");
    save(dir, "wifi_up_keys_upper", m, ks);
    ks.keys_page = 2;
    snprintf(ks.wifi_password, sizeof(ks.wifi_password), "~`{|}[]\\^_@");
    save(dir, "wifi_up_keys_symbols", m, ks);
    ks.keys_page = 0;
    snprintf(ks.wifi_password, sizeof(ks.wifi_password), "%063d", 0);
    save(dir, "wifi_up_keys_full", m, ks);

    m.router.wifi_state = ROUTER_WIFI_WRONG_PASSWORD;
    snprintf(m.router.joined_ssid, sizeof(m.router.joined_ssid), "Cafe");
    ui::State ws;
    ws.tab = Tab::RouterRun;
    snprintf(ws.wifi_password, sizeof(ws.wifi_password), "k7m4p2qx");
    save(dir, "wifi_up_wrong_password", m, ws);
    m.router.wifi_state = ROUTER_WIFI_NOT_FOUND;
    save(dir, "wifi_up_not_found", m, ws);

    m.router.saved_count = 3;
    snprintf(m.router.saved[1], sizeof(m.router.saved[1]), "Office");
    snprintf(m.router.saved[2], sizeof(m.router.saved[2]), "%s", names[3]);
    ui::State ss;
    ss.tab = Tab::RouterSaved;
    save(dir, "wifi_up_saved", m, ss);
}

// Home tiles: each live line, its level and whether the tile can be tapped. Log counts what is new since it was last open.
static void expect_tile(int index, const char *line, verdict_level_t level, bool enabled = true)
{
    const ui::TileInfo t = ui::tile_info(s_state, s_model, index);
    if (strcmp(t.line, line) || t.level != level || t.enabled != enabled) {
        printf("FAIL %s: tile %d is \"%s\" level %d enabled %d, want \"%s\" level %d enabled %d\n", __func__, index,
               t.line, (int)t.level, (int)t.enabled, line, (int)level, (int)enabled);
        s_failed++;
    }
}

static void reset_model()
{
    s_model = ui_model_t();
    s_state = ui::State();
}

// The control centre: opened from the header and status bar, its tiles and how it closes.
// Swipes, the slider, the screen off and the wake touch. Positions: the header is y 0 to 79, the panel's gap is y 280
// to 289, the slider is y 290 to 339.
static void test_swipes()
{
    using ui::Action;
    using ui::Tab;

    // Swipe down from the header opens the centre; 59 px does not, and does nothing else.
    s_state = ui::State{};
    CHECK(drag(240, 20, 240, 90) == Action::None && s_state.centre);
    s_state = ui::State{};
    CHECK(drag(240, 20, 240, 79) == Action::None && !s_state.centre && s_state.tab == Tab::Home);

    // A short press on Back still goes back.
    s_state = ui::State{};
    s_state.tab = Tab::Cable;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);

    // A drag that starts on the header and ends elsewhere presses nothing.
    s_state = ui::State{};
    s_state.tab = Tab::Cable;
    CHECK(drag(40, 56, 240, 100) == Action::None && s_state.tab == Tab::Cable && !s_state.centre);
    CHECK(drag(40, 56, 40, 110) == Action::None && s_state.tab == Tab::Cable && !s_state.centre);

    // Swipe up in the open centre closes it; 59 px does not.
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(drag(240, 280, 240, 200) == Action::None && !s_state.centre);
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(drag(240, 280, 240, 221) == Action::None && s_state.centre);

    // In the open centre nothing happens on press: the tile acts on release, and a swipe up closes the panel
    // without running the tile it started on (Speed here).
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(touch_at(true, 88, 200) == Action::None && s_state.centre);
    CHECK(touch_at(false, 88, 200) == Action::Speed100 && s_state.centre);
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(drag(88, 200, 88, 120) == Action::None && !s_state.centre);
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(drag(88, 200, 300, 200) == Action::None && s_state.centre); // sideways: nothing

    // The slider follows the finger, clamps at 16 and 255, and saves on release.
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(drag(240, 315, -50, 315) == Action::SaveBrightness && s_state.brightness == 16);
    CHECK(drag(100, 315, 600, 315) == Action::SaveBrightness && s_state.brightness == 255);
    CHECK(s_state.centre);

    // A stored brightness of 0, a missing one (also 0 here) or one under 16 is the default, 160.
    CHECK(ui::usable_brightness(0) == 160);
    CHECK(ui::usable_brightness(15) == 160);
    CHECK(ui::usable_brightness(16) == 16);
    CHECK(ui::usable_brightness(255) == 255);

    // The Screen off tile turns the screen off. The next touch only wakes it, and that whole touch is ignored.
    s_state = ui::State{};
    s_state.centre = true;
    CHECK(tap(392, 200) == Action::None && s_state.screen_off && !s_state.centre);
    CHECK(tap(88, 150) == Action::None && !s_state.screen_off && s_state.tab == Tab::Home);
    CHECK(tap(88, 150) == Action::None && s_state.tab == Tab::Cable);
    s_state = ui::State{};
    s_state.screen_off = true;
    CHECK(drag(88, 150, 240, 240) == Action::None && !s_state.screen_off && s_state.tab == Tab::Home);
}

// The Wi-Fi tile's line: the served network with the router on as an access point, else the joined one, else "-".
static void test_wifi_tile()
{
    char line[64];
    s_model = ui_model_t{};
    ui::wifi_tile_text(s_model, line, sizeof(line));
    CHECK(strcmp(line, "-") == 0);

    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "TestNet");
    ui::wifi_tile_text(s_model, line, sizeof(line));
    CHECK(strcmp(line, "TestNet") == 0);

    s_model.router.on = true;
    s_model.router.config.wifi = true;
    snprintf(s_model.router.ssid, sizeof(s_model.router.ssid), "LinkScope-1");
    ui::wifi_tile_text(s_model, line, sizeof(line));
    CHECK(strcmp(line, "LinkScope-1") == 0);

    s_model.router.config.wifi = false; // cable served: the joined network
    ui::wifi_tile_text(s_model, line, sizeof(line));
    CHECK(strcmp(line, "TestNet") == 0);

    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Caf\xc3\xa9");
    ui::wifi_tile_text(s_model, line, sizeof(line));
    CHECK(strcmp(line, "Caf?") == 0); // through plain(): the font has no e-acute
    s_model = ui_model_t{};
}

static void test_centre()
{
    using ui::Action;
    using ui::Tab;
    // Tile centres: columns at x 88, 240, 392; rows at y 96 and 216. Taps at y 10 and 56 are in the chrome.
    reset_model();
    CHECK(tap(200, 10) == Action::None && s_state.centre); // status bar
    CHECK(tap(88, 350) == Action::None && s_state.tab == Tab::Home && s_state.centre); // panel gap: no effect
    CHECK(tap(240, 450) == Action::None && !s_state.centre); // below the panel closes it
    CHECK(tap(200, 56) == Action::None && s_state.centre && s_state.tab == Tab::Home); // Home: the header opens it
    tap(240, 450);
    CHECK(tap(440, 56) == Action::None && s_state.centre && s_state.tab == Tab::Home); // Home button, on Home
    tap(240, 450);
    tap(240, 150); CHECK(s_state.tab == Tab::Link);
    s_state.tab = Tab::Cable;
    CHECK(tap(240, 56) == Action::None && s_state.centre && s_state.tab == Tab::Cable); // header middle
    tap(240, 450);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home && !s_state.centre); // Back is still Back

    // Router off: the tile opens Router setup and closes the panel.
    reset_model();
    tap(200, 10);
    CHECK(tap(88, 96) == Action::None && s_state.tab == Tab::Router && !s_state.centre);

    // Router on: the first tap asks, the second stops; closing forgets the question.
    reset_model();
    s_model.router.on = true;
    s_state.tab = Tab::RouterRun;
    ui::settle(s_state, s_model);
    tap(200, 10);
    CHECK(tap(88, 96) == Action::None && s_state.centre && s_state.centre_confirm);
    CHECK(tap(88, 96) == Action::RouterStop && !s_state.centre && !s_state.centre_confirm);
    tap(200, 10);
    CHECK(tap(88, 96) == Action::None && s_state.centre_confirm);
    tap(240, 450);
    CHECK(!s_state.centre_confirm);
    tap(200, 10);
    CHECK(tap(88, 96) == Action::None && s_state.centre_confirm); // a fresh question, not a stop
    CHECK(tap(240, 450) == Action::None && !s_state.centre_confirm);
    // A router state change forgets the question too.
    tap(200, 10);
    tap(88, 96);
    CHECK(s_state.centre_confirm);
    s_model.router.state = ROUTER_NO_WIFI;
    ui::settle(s_state, s_model);
    CHECK(!s_state.centre_confirm && s_state.centre);
    s_model.router.state = ROUTER_SERVING;
    s_model.router.on = false;

    // Wi-Fi: only with the router on and Wi-Fi upstream.
    reset_model();
    tap(200, 10);
    CHECK(tap(240, 96) == Action::None && s_state.tab == Tab::Home && s_state.centre);
    s_model.router.on = true;
    s_model.router.config.up_wifi = false;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 96) == Action::None && s_state.tab == Tab::RouterRun && s_state.centre);
    s_model.router.config.up_wifi = true;
    CHECK(tap(240, 96) == Action::None && s_state.tab == Tab::RouterNets && !s_state.centre);

    // VLAN: the keypad, and Back and OK return to where the user came from.
    reset_model();
    tap(200, 10);
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::PortVlan && !s_state.centre);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);
    tap(200, 10);
    tap(392, 96);
    tap(240, 180); // 2
    tap(240, 370); // 0
    CHECK(tap(400, 450) == Action::SetVlan && s_state.vlan == 20 && s_state.tab == Tab::Home);
    s_state.tab = Tab::Cable;
    tap(200, 10);
    tap(392, 96);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Cable); // the keypad's header Back
    s_state.tab = Tab::Advanced;
    tap(200, 10);
    s_model.router.on = true;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::RouterRun && s_state.centre); // router on: no VLAN
    s_model.router.on = false;

    // Speed: cycles auto, 100, 10; the panel stays open.
    reset_model();
    tap(200, 10);
    s_model.speed = UI_SPEED_AUTO;
    CHECK(tap(88, 216) == Action::Speed100 && s_state.centre);
    s_model.speed = UI_SPEED_100;
    CHECK(tap(88, 216) == Action::Speed10);
    s_model.speed = UI_SPEED_10;
    CHECK(tap(88, 216) == Action::SpeedAuto);
    s_model.router.on = true;
    CHECK(tap(88, 216) == Action::None && s_state.centre);
    s_model.router.on = false;

    // Ping: starts or stops; grey without an address, during load or custom packets, and with the router on.
    reset_model();
    tap(200, 10);
    CHECK(tap(240, 216) == Action::None && s_state.centre); // no address: grey
    s_model.send_ready = true;
    CHECK(tap(240, 216) == Action::PingToggle && s_state.centre);
    ping_check_start(&s_model.ping, PING_CONTINUOUS, s_model.now_us);
    CHECK(tap(240, 216) == Action::PingToggle); // a running ping stops
    ping_check_end(&s_model.ping, PING_STOPPED, s_model.now_us);
    s_model.load.state = LOAD_RUNNING;
    CHECK(tap(240, 216) == Action::None);
    s_model.load.state = LOAD_IDLE;
    s_model.custom.state = LOAD_RUNNING;
    CHECK(tap(240, 216) == Action::None);
    s_model.custom.state = LOAD_IDLE;
    s_model.router.on = true;
    CHECK(tap(240, 216) == Action::None);
    s_model.router.on = false;

    // Screen off closes the panel and turns the screen off (its wake touch is in test_swipes). A tap on the slider
    // saves the brightness it sets.
    CHECK(tap(392, 216) == Action::None && s_state.screen_off && !s_state.centre);
    s_state.screen_off = false;
    s_state.centre = true;
    CHECK(tap(240, 310) == Action::SaveBrightness && s_state.centre);
    CHECK(tap(240, 450) == Action::None && !s_state.centre);
}

static void test_tiles()
{
    using ui::Tab;
    phy_sample_t up = {};
    up.link = up.speed_100 = up.full_duplex = up.partner_autoneg = true;
    up.advertised = 0x01e1;
    up.partner = 0x45e1;
    phy_sample_t down = {};

    // Cable check and Network: no link until the PHY is up; errors only count in the last 10 s.
    reset_model();
    expect_tile(0, "no link", VERDICT_BAD);
    expect_tile(1, "no link", VERDICT_BAD);
    feed(s_model, up, 300);
    expect_tile(0, "good", VERDICT_GOOD);
    expect_tile(1, "no address", VERDICT_WARN);
    snprintf(s_model.ip, sizeof(s_model.ip), "192.0.2.23");
    expect_tile(1, "192.0.2.23", VERDICT_GOOD);
    feed(s_model, up, 100, true);
    expect_tile(0, "errors", VERDICT_WARN);
    feed(s_model, up, 150);
    expect_tile(0, "good", VERDICT_GOOD);
    feed(s_model, down, 5);
    expect_tile(0, "no link", VERDICT_BAD);
    expect_tile(1, "no link", VERDICT_BAD);

    // Neighbours: LLDP first, then CDP, else none heard.
    reset_model();
    expect_tile(2, "none heard", VERDICT_INFO);
    neighbor_t &cdp = s_model.neighbors.cdp;
    cdp.valid = true;
    cdp.cdp = true;
    snprintf(cdp.name, sizeof(cdp.name), "router-1");
    snprintf(cdp.port, sizeof(cdp.port), "ether5");
    expect_tile(2, "router-1, ether5", VERDICT_GOOD);
    neighbor_t &lldp = s_model.neighbors.lldp;
    lldp.valid = true;
    snprintf(lldp.name, sizeof(lldp.name), "core-switch-02");
    snprintf(lldp.port, sizeof(lldp.port), "Gi1/0/24");
    expect_tile(2, "core-switch-02, Gi1/0/24", VERDICT_GOOD);
    // The longest name the model keeps, with a long port: the line is cut to fit its buffer.
    snprintf(lldp.name, sizeof(lldp.name), "%s", std::string(47, 'n').c_str());
    snprintf(lldp.port, sizeof(lldp.port), "%s", "GigabitEthernet1/0/24");
    const ui::TileInfo long_line = ui::tile_info(s_state, s_model, 2);
    CHECK(long_line.line[0] == 'n' && strlen(long_line.line) < sizeof(long_line.line) && long_line.level == VERDICT_GOOD);

    // Test tools: idle, pinging, sending load or packets; disabled while the router runs.
    reset_model();
    expect_tile(3, "idle", VERDICT_INFO);
    ping_check_start(&s_model.ping, PING_CONTINUOUS, s_model.now_us);
    expect_tile(3, "pinging", VERDICT_INFO);
    s_model.ping = ping_check_t();
    load_config_t lc = load_defaults();
    load_start(&s_model.load, &lc, s_model.now_us);
    expect_tile(3, "sending load", VERDICT_INFO);
    s_model.load = load_run_t();
    custom_config_t cc = custom_defaults();
    custom_start(&s_model.custom, &cc, s_model.now_us);
    expect_tile(3, "sending packets", VERDICT_INFO);
    s_model.custom = custom_run_t();
    s_model.router.on = true;
    expect_tile(3, "router on", VERDICT_INFO, false);
    s_model.router.on = false;

    // Router: off, waiting, running (good), problem (bad).
    reset_model();
    expect_tile(4, "off", VERDICT_INFO);
    s_model.router.on = true;
    s_model.router.state = ROUTER_SERVING;
    expect_tile(4, "waiting", VERDICT_WARN);
    snprintf(s_model.router.upstream_ip, sizeof(s_model.router.upstream_ip), "192.0.2.10");
    expect_tile(4, "running", VERDICT_GOOD);
    s_model.router.state = ROUTER_NO_UPSTREAM;
    expect_tile(4, "waiting", VERDICT_WARN);
    s_model.router.state = ROUTER_NO_WIFI;
    expect_tile(4, "problem", VERDICT_BAD);
    s_model.router.state = ROUTER_OTHER_SERVER;
    expect_tile(4, "problem", VERDICT_BAD);

    // Log: unexpected drops and outages since the Log was last open. Opening or leaving it marks them seen.
    reset_model();
    expect_tile(5, "nothing new", VERDICT_GOOD);
    feed(s_model, up, 300);
    expect_tile(5, "nothing new", VERDICT_GOOD); // the first link up is not a fault
    feed(s_model, down, 20);
    expect_tile(5, "1 new", VERDICT_WARN);
    tap_on(Tab::Home, 392, 280);
    CHECK(s_state.tab == Tab::Log);
    tap(40, 56);
    CHECK(s_state.tab == Tab::Home);
    expect_tile(5, "nothing new", VERDICT_GOOD);
    feed(s_model, up, 30);
    link_monitor_expect_drop(&s_model.link, s_model.now_ms);
    feed(s_model, down, 30); // our own mode change
    expect_tile(5, "nothing new", VERDICT_GOOD);
    feed(s_model, up, 30);
    feed(s_model, down, 30);
    expect_tile(5, "1 new", VERDICT_WARN);
    tap_on(Tab::Home, 392, 280);
    tap(40, 56);
    expect_tile(5, "nothing new", VERDICT_GOOD);

    // A ping outage counts too. Ping and link share one clock, so the ping starts at the model's time.
    reset_model();
    feed(s_model, up, 300);
    s_model.now_us = (uint64_t)s_model.now_ms * 1000;
    ping_check_start(&s_model.ping, PING_CONTINUOUS, s_model.now_us);
    ping(s_model, 6000, 1);
    s_model.now_ms = (uint32_t)(s_model.now_us / 1000);
    expect_tile(5, "1 new", VERDICT_WARN);
}

// Review fixes: each block is one finding. Positions are the ones the screens draw (see the tests above).
static void test_review_fixes()
{
    using ui::Action;
    using ui::Tab;

    // 1. Joined, the centre's Wi-Fi tile opens the list; a password network then opens the keyboard and Join
    //    returns the typed password. Rescan is grey while joined, so a tap on it does nothing.
    s_state = ui::State();
    s_model = ui_model_t();
    s_model.router.on = true;
    s_model.router.config = { 0, 0, false, true };
    s_model.router.state = ROUTER_SERVING;
    s_model.router.wifi_state = ROUTER_WIFI_JOINED;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Home");
    s_model.router.rssi = -55;
    s_model.router.net_count = 2;
    snprintf(s_model.router.nets[0].ssid, sizeof(s_model.router.nets[0].ssid), "Open");
    s_model.router.nets[0].security = ROUTER_NET_OPEN;
    snprintf(s_model.router.nets[1].ssid, sizeof(s_model.router.nets[1].ssid), "Cafe");
    s_model.router.nets[1].security = ROUTER_NET_PASSWORD_NEEDED;
    s_model.now_ms = 10000;
    s_state.booted = true; // the start-up settle would send a running router to its screen
    tap(200, 10);
    CHECK(tap(240, 96) == Action::None && s_state.tab == Tab::RouterNets && !s_state.centre);
    CHECK(tap(240, 388) == Action::None && s_state.tab == Tab::RouterNets); // Rescan: not while joined
    CHECK(tap(240, 189) == Action::None && s_state.tab == Tab::RouterKeys && !strcmp(s_state.wifi_ssid, "Cafe"));
    for (const char c : std::string("abcdefgh")) {
        type_key(c);
        ui::settle(s_state, s_model);
        CHECK(s_state.tab == Tab::RouterKeys);
    }
    CHECK(!strcmp(s_state.wifi_password, "abcdefgh"));
    CHECK(tap(240, 450) == Action::RouterWifiJoin && !strcmp(s_state.wifi_ssid, "Cafe")
          && !strcmp(s_state.wifi_password, "abcdefgh") && s_state.tab == Tab::RouterRun);
    s_state = ui::State();
    s_model = ui_model_t();

    // 2. A touch on the code only closes it: a swipe down from the header does not open the centre.
    s_model.router.on = true;
    s_model.router.config = { 0, 0, true, false };
    s_model.router.state = ROUTER_SERVING;
    s_state.tab = Tab::RouterQr;
    CHECK(drag(240, 20, 240, 90) == Action::None && !s_state.centre && s_state.tab == Tab::RouterRun);
    s_state.tab = Tab::RouterQr;
    CHECK(drag(240, 300, 240, 100) == Action::None && !s_state.centre && s_state.tab == Tab::RouterRun);

    // 3. The VLAN keypad opened from the centre starts empty, and OK and Back both leave it empty.
    s_state = ui::State();
    s_model = ui_model_t();
    s_state.tab = Tab::EnterIp;
    snprintf(s_state.entry, sizeof(s_state.entry), "12");
    tap(200, 10);
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::PortVlan && !s_state.centre && !s_state.entry[0]);
    tap(240, 180); // 2
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::EnterIp && !s_state.entry[0]); // Back
    tap(200, 10);
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::PortVlan);
    tap(240, 180); // 2
    CHECK(tap(400, 450) == Action::SetVlan && s_state.vlan == 2 && s_state.tab == Tab::EnterIp && !s_state.entry[0]); // OK

    // 4. From Load or Custom, the centre's VLAN keypad keeps the chosen group target on Back and OK. Home still
    //    resets it, and the centre clears a pending Start confirmation.
    s_state = ui::State();
    s_model = ui_model_t();
    s_state.tab = Tab::Load;
    load_set_target(&s_state.load, LOAD_TO_BROADCAST);
    s_state.confirm = true;
    tap(200, 10);
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::PortVlan && !s_state.confirm);
    CHECK(s_state.load.to == LOAD_TO_BROADCAST);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Load && s_state.load.to == LOAD_TO_BROADCAST);
    tap(200, 10);
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::PortVlan);
    CHECK(tap(400, 450) == Action::SetVlan && s_state.tab == Tab::Load && s_state.load.to == LOAD_TO_BROADCAST);
    tap(200, 10);
    tap(392, 96);
    CHECK(tap(440, 56) == Action::None && s_state.tab == Tab::Home && s_state.load.to == LOAD_TO_GATEWAY); // Home resets

    s_state = ui::State();
    s_state.tab = Tab::Custom;
    s_state.custom.to_gateway = false;
    memset(s_state.custom.mac, 0xff, 6);
    tap(200, 10);
    CHECK(tap(392, 96) == Action::None && s_state.tab == Tab::PortVlan);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Custom && custom_to_group(&s_state.custom));

    // 5. Back from the list goes Home when the running router would show the list or the keyboard, and from the
    //    keyboard it goes to the list; the header never loops.
    s_state = ui::State();
    s_model = ui_model_t();
    s_model.router.on = true;
    s_model.router.config = { 0, 0, false, true };
    s_model.router.state = ROUTER_SERVING;
    s_model.router.wifi_state = ROUTER_WIFI_WRONG_PASSWORD;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Home");
    s_state.tab = Tab::RouterKeys;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterNets);
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);
    s_model.router.wifi_state = ROUTER_WIFI_PICK;
    s_state.tab = Tab::RouterNets;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);
    s_model.router.wifi_state = ROUTER_WIFI_JOINED;
    s_state.tab = Tab::RouterNets;
    CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::RouterRun);

    // 6. A swipe up that starts on the brightness row closes the centre and restores the brightness it started at.
    s_state = ui::State();
    s_state.centre = true;
    s_state.brightness = 100;
    CHECK(drag(240, 315, 240, 200) == Action::None && !s_state.centre && s_state.brightness == 100);
    s_state.centre = true;
    s_state.brightness = 100;
    CHECK(drag(240, 315, 240, 265) == Action::SaveBrightness && s_state.centre); // 50 px: a slide, not a swipe
    s_state.brightness = 100;
    CHECK(drag(240, 315, 100, 200) == Action::SaveBrightness && s_state.centre); // more sideways than up

    // 8. The Network tile shows the upstream address with Wi-Fi upstream, whether or not the cable is up.
    s_state = ui::State();
    s_model = ui_model_t();
    s_model.router.on = true;
    s_model.router.config = { 0, 0, false, true };
    snprintf(s_model.router.upstream_ip, sizeof(s_model.router.upstream_ip), "192.168.7.5");
    ui::TileInfo t = ui::tile_info(s_state, s_model, 1);
    CHECK(!strcmp(t.line, "192.168.7.5") && t.level == VERDICT_GOOD);
    s_model.router.upstream_ip[0] = 0;
    t = ui::tile_info(s_state, s_model, 1);
    CHECK(!strcmp(t.line, "no address") && t.level == VERDICT_WARN);
    s_model.router.config.up_wifi = false; // the cable upstream, down: no link as before
    t = ui::tile_info(s_state, s_model, 1);
    CHECK(!strcmp(t.line, "no link") && t.level == VERDICT_BAD);
    s_model = ui_model_t();

    // 9. Change network leaves a 12 px gap above Stop router: its bottom is at most 328, and it still takes taps.
    s_state = ui::State();
    s_model = ui_model_t();
    s_model.router.on = true;
    s_model.router.config = { 0, 0, false, true };
    s_model.router.state = ROUTER_SERVING;
    s_model.router.wifi_state = ROUTER_WIFI_JOINED;
    snprintf(s_model.router.joined_ssid, sizeof(s_model.router.joined_ssid), "Home");
    s_model.now_ms = 10000;
    s_state.tab = Tab::RouterRun;
    CHECK(tap(240, 80 + 328) == Action::None && s_state.tab == Tab::RouterRun);
    CHECK(tap(240, 80 + 296 + 4) == Action::RouterWifiChange && s_state.tab == Tab::RouterNets);

    s_state = ui::State();
    s_model = ui_model_t();
}

// Traffic: the seventh tile and its three pages. Hosts are filled by hand; the counting is tested in test_port.c.
static void fill_hosts(port_stats_t &p, int n)
{
    p.hosts = device_list_t{};
    p.hosts.count = (uint8_t)n;
    for (int i = 0; i < n; i++) {
        device_t &d = p.hosts.items[i];
        d.ip[0] = 192; d.ip[1] = 0; d.ip[2] = 2; d.ip[3] = (uint8_t)(1 + i);
        d.mac[0] = 0x02; d.mac[5] = (uint8_t)i;
        d.seen_ms = 100000 - 1000 * i;
    }
}

static void test_traffic()
{
    using ui::Action;
    using ui::Tab;
    reset_model();
    s_model.now_ms = 100000;
    // Home: Traffic is the seventh tile, first in the third row. Its line counts the hosts.
    expect_tile(6, "listening", VERDICT_INFO);
    fill_hosts(s_model.port, 12);
    expect_tile(6, "12 hosts", VERDICT_INFO);
    s_model.port.hosts.count = 1;
    expect_tile(6, "1 host", VERDICT_INFO);
    s_model.port.hosts.count = 0;
    expect_tile(6, "listening", VERDICT_INFO);

    // The tile opens Traffic on Hosts. The buttons switch pages; the header's Back goes Home from each.
    fill_hosts(s_model.port, 12);
    s_state = ui::State();
    CHECK(tap(88, 412) == Action::None && s_state.tab == Tab::Traffic);
    CHECK(tap(240, 107) == Action::None && s_state.tab == Tab::TrafficVlans);
    CHECK(tap(392, 107) == Action::None && s_state.tab == Tab::TrafficRates);
    CHECK(tap(88, 107) == Action::None && s_state.tab == Tab::Traffic);
    for (Tab t : { Tab::Traffic, Tab::TrafficVlans, Tab::TrafficRates }) {
        s_state.tab = t;
        CHECK(tap(40, 56) == Action::None && s_state.tab == Tab::Home);
    }

    // Twelve hosts are three pages of five: More cycles through them, from the Hosts page only.
    tap_on(Tab::Home, 88, 412);
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::Traffic && s_state.page == 1);
    CHECK(tap(240, 450) == Action::None && s_state.page == 2);
    CHECK(tap(240, 450) == Action::None && s_state.page == 0);
    s_state.tab = Tab::TrafficVlans;
    CHECK(tap(240, 450) == Action::None && s_state.tab == Tab::TrafficVlans && s_state.page == 0);
    // VLANs are eight to a page: More cycles two pages of sixteen, and eight or fewer have no More.
    s_model.port.vlan_count = 16;
    s_state.page = 0;
    CHECK(tap(240, 450) == Action::None && s_state.page == 1);
    CHECK(tap(240, 450) == Action::None && s_state.page == 0);
    s_model.port.vlan_count = 8;
    CHECK(tap(240, 450) == Action::None && s_state.page == 0);
    s_model.port.vlan_count = 0;
    // A short list has no More: the bottom of the page does nothing.
    fill_hosts(s_model.port, 5);
    s_state.tab = Tab::Traffic;
    CHECK(tap(240, 450) == Action::None && s_state.page == 0);

    // The page follows the list: a page past the end reads as the first, More counts from there, and settle resets it.
    fill_hosts(s_model.port, 7);
    s_state.tab = Tab::Traffic;
    s_state.page = 2;
    CHECK(tap(240, 450) == Action::None && s_state.page == 1);
    s_state.page = 2;
    ui::settle(s_state, s_model);
    CHECK(s_state.page == 0);

    // The control centre and its status bar tap still work over the pages.
    s_state.tab = Tab::TrafficRates;
    CHECK(tap(200, 10) == Action::None && s_state.centre);
    s_state.centre = false;
}

// Traffic renders: a typical port (12 hosts, 3 VLANs, 3 senders, 2 asks) and a full one (every table at its size).
static void fill_traffic(ui_model_t &m, int hosts, int vlans, int senders, int asked)
{
    m.port = port_stats_t{};
    fill_hosts(m.port, hosts);
    m.now_ms = 100000;
    snprintf(m.gateway, sizeof(m.gateway), "192.0.2.1");
    m.port.dhcp_server[0] = 192; m.port.dhcp_server[1] = 0; m.port.dhcp_server[2] = 2; m.port.dhcp_server[3] = 2;
    m.port.broadcast_per_s = 37; m.port.multicast_per_s = 4; m.port.arp_per_s = 9; m.port.dhcp_requests = 6;
    m.port.broadcast = 9100; m.port.multicast = 412; m.port.arp = 1800;
    m.port.vlan_count = (uint8_t)vlans;
    for (int i = 0; i < vlans; i++) {
        m.port.vlans[i] = { (uint16_t)(10 + i * 11), (uint32_t)(3 + i * 700), m.now_ms - 4000 * i };
    }
    m.port.sender_count = (uint8_t)senders;
    for (int i = 0; i < senders; i++) {
        memset(m.port.senders[i].mac, 0x10 + i, 6);
        m.port.senders[i].frames = (uint32_t)(5000 - 300 * i);
        m.port.senders[i].seen_ms = m.now_ms - 1000 * i;
    }
    if (senders && hosts > 1) { // the busiest sender is a known host
        memcpy(m.port.senders[0].mac, m.port.hosts.items[1].mac, 6);
    }
    m.port.asked_count = (uint8_t)asked;
    for (int i = 0; i < asked; i++) {
        m.port.asked[i].ip[0] = 192; m.port.asked[i].ip[1] = 0; m.port.asked[i].ip[2] = 2;
        m.port.asked[i].ip[3] = (uint8_t)(200 + i);
        m.port.asked[i].times = (uint8_t)(i % 2 ? 1 : 3);
        m.port.asked[i].seen_ms = m.now_ms - 2000 * i;
    }
}

int main(int argc, char **argv)
{
    const std::string dir = argc > 1 ? argv[1] : ".";
    phy_sample_t up = {};
    up.link = up.speed_100 = up.full_duplex = up.partner_autoneg = true;
    up.advertised = 0x01e1;
    up.partner = 0x45e1;

    static ui_model_t none = {};
    save(dir, "link_no_phy", none, ui::Tab::Link);

    static ui_model_t down = {};
    feed(down, {}, 100);
    save(dir, "link_down", down, ui::Tab::Link);
    save(dir, "peer_waiting", down, ui::Tab::Peer);
    save(dir, "cable_down", down, ui::Tab::Cable);
    save(dir, "log_empty", down, ui::Tab::Log);

    static ui_model_t good = {};
    feed(good, up, 300);
    snprintf(good.ip, sizeof(good.ip), "192.168.100.123");
    snprintf(good.gateway, sizeof(good.gateway), "192.168.100.1");
    neighbor_t &sw = good.neighbors.lldp;
    sw.valid = true;
    snprintf(sw.name, sizeof(sw.name), "core-switch-02.building-a.example.net");
    snprintf(sw.port, sizeof(sw.port), "GigabitEthernet1/0/24");
    snprintf(sw.description, sizeof(sw.description), "Desk 14, left socket");
    snprintf(sw.mgmt_ip, sizeof(sw.mgmt_ip), "10.200.100.254");
    sw.vlan = 120;
    good.frames_per_s = 148809;
    good.kbit_per_s = 99999;
    good.unicast = 1234567;
    good.multicast = 45678;
    good.broadcast = 9012;
    good.loop_state = UI_LOOP_PASS;
    good.loop_sent = good.loop_good = 200;
    save(dir, "link_good", good, ui::Tab::Link);
    save(dir, "cable_good", good, ui::Tab::Cable);
    save(dir, "peer_good", good, ui::Tab::Peer);
    save(dir, "test_pass", good, ui::Tab::Advanced);

    static ui_model_t two = good;
    neighbor_t &far = two.neighbors.cdp;
    far = sw;
    far.cdp = true;
    snprintf(far.name, sizeof(far.name), "router-1");
    snprintf(far.port, sizeof(far.port), "lan/ether5 - attic access point");
    snprintf(far.mgmt_ip, sizeof(far.mgmt_ip), "192.168.100.1");
    save(dir, "peer_both", two, ui::Tab::Peer);
    two.neighbors.lldp.valid = false;
    save(dir, "peer_cdp_only", two, ui::Tab::Peer);

    static ui_model_t send = good;
    send.now_us = 20000000;
    save(dir, "send_no_ip", send, ui::Tab::Check);
    send.send_ready = true;
    save(dir, "send_ready", send, ui::Tab::Check);
    ping_check_start(&send.ping, PING_QUICK, send.now_us);
    ping(send, 4000, 0);
    save(dir, "send_quick_running", send, ui::Tab::Check);
    ping(send, 6100, 0);
    save(dir, "send_quick_good", send, ui::Tab::Check);
    ping_check_start(&send.ping, PING_QUICK, send.now_us);
    ping(send, 11200, 9);
    save(dir, "send_quick_bad", send, ui::Tab::Check);
    send.ping_mode = PING_CONTINUOUS;
    save(dir, "send_continuous_ready", send, ui::Tab::Check);
    ping_check_start(&send.ping, PING_CONTINUOUS, send.now_us);
    ping(send, 95000, 0);
    save(dir, "send_continuous_early", send, ui::Tab::Check);
    ping_check_end(&send.ping, PING_STOPPED, send.now_us);
    ping_check_start(&send.ping, PING_CONTINUOUS, send.now_us);
    ping(send, 3 * 3600 * 1000 + 720000, 0);
    ping(send, 1500, 1);
    ping(send, 250000, 0);
    ping_check_offline(&send.ping, send.now_us);
    ping_check_resume(&send.ping, send.now_us);
    ping(send, 300, 0);
    save(dir, "send_continuous", send, ui::Tab::Check);
    ping_check_offline(&send.ping, send.now_us);
    save(dir, "send_paused", send, ui::Tab::Check);
    ping_check_resume(&send.ping, send.now_us);
    send.now_ms = send.now_us / 1000;
    feed(send, up, 20);
    save(dir, "log_outage", send, ui::Tab::Log);

    static ui_model_t bad = {};
    up.mdix = up.polarity_reversed = true;
    feed(bad, up, 60);
    phy_sample_t glitch = up;
    glitch.link_dropped = true;
    feed(bad, glitch, 1);
    link_monitor_expect_drop(&bad.link, bad.now_ms);
    feed(bad, {}, 15);
    feed(bad, up, 220, true);
    bad.loop_state = UI_LOOP_FAIL;
    bad.loop_sent = 200;
    bad.loop_good = 163;
    bad.speed = UI_SPEED_10;
    bad.pairs = 2;
    save(dir, "link_bad", bad, ui::Tab::Link);
    save(dir, "cable_bad", bad, ui::Tab::Cable);
    save(dir, "test_fail", bad, ui::Tab::Advanced);
    save(dir, "log_events", bad, ui::Tab::Log);

    ui::State state;
    state.tab = ui::Tab::Load;
    static ui_model_t load = good;
    load.now_us = 20000000;
    load.send_ready = true;
    save(dir, "load_ready", load, state);
    state.load.percent = 100;
    load_start(&load.load, &state.load, load.now_us);
    load_begin(&load.load, 100000, load.now_us);
    for (int i = 0; i < 10001; i++) {
        load_sent(&load.load, load_due(&load.load, load.now_us));
        if (i == 4000) {
            save(dir, "load_running", load, state);
        }
        load.now_us += 1000;
    }
    save(dir, "load_done", load, state);
    state.load.packet = LOAD_PING;
    load_start(&load.load, &state.load, load.now_us);
    load_begin(&load.load, 100000, load.now_us);
    for (int i = 0; i < 10001; i++) {
        const unsigned n = load_due(&load.load, load.now_us) / 2;
        load_sent(&load.load, n);
        for (unsigned k = 0; k < n; k++) {
            load_answered(&load.load, load.now_us);
        }
        load.now_us += 1000;
    }
    save(dir, "load_slow_ping", load, state);
    state.tab = ui::Tab::PickTime;
    save(dir, "load_time", load, state);
    state.tab = ui::Tab::Load;
    state.load.percent = 10;
    state.load.seconds = LOAD_UNTIL_STOPPED;
    load_start(&load.load, &state.load, load.now_us);
    load_begin(&load.load, 100000, load.now_us);
    for (int i = 0; i < 9000000; i++) {
        const unsigned n = load_due(&load.load, load.now_us);
        load_sent(&load.load, n);
        load.load.answered += n;
        load.now_us += 1000;
    }
    save(dir, "load_endless", load, state);
    load.load = {};
    load_set_target(&state.load, LOAD_TO_BROADCAST);
    save(dir, "load_broadcast", load, state);
    state.load.percent = 100;
    state.confirm = true;
    save(dir, "load_confirm", load, state);
    state.tab = ui::Tab::PickTime;
    save(dir, "load_time_broadcast", load, state);
    state.tab = ui::Tab::PickPacket;
    save(dir, "load_packet", load, state);
    state.tab = ui::Tab::PickTarget;
    save(dir, "load_target", load, state);
    state.tab = ui::Tab::PickDevice;
    save(dir, "load_no_devices", load, state);
    load.devices.count = 8;
    for (int i = 0; i < 8; i++) {
        load.devices.items[i] = { { 192, 168, 100, (uint8_t)(100 + i) }, { 0x02, 0xa4, 0xbb, 0xcc, 0xdd, (uint8_t)i }, 0 };
    }
    save(dir, "load_devices", load, state);
    state.tab = ui::Tab::EnterIp;
    snprintf(state.entry, sizeof(state.entry), "192.168.100.20");
    save(dir, "load_enter_ip", load, state);

    state.confirm = false;
    load.vlan = 4094;
    save(dir, "link_vlan", load, ui::Tab::Link);
    save(dir, "test_vlan", load, ui::Tab::Advanced);
    state.tab = ui::Tab::Custom;
    save(dir, "custom_port_vlan", load, state);
    load.vlan = 0;
    load.link_ready = true;
    save(dir, "custom_ready", load, state);
    state.custom.vlan = 20;
    state.custom.rate = 100;
    state.custom.count = 600;
    memset(state.custom.mac, 0xff, 6);
    state.custom.to_gateway = false;
    save(dir, "custom_broadcast", load, state);
    custom_start(&load.custom, &state.custom, load.now_us);
    custom_begin(&load.custom, load.now_us);
    custom_sent(&load.custom, 217, load.now_us);
    save(dir, "custom_running", load, state);
    custom_end(&load.custom, LOAD_STOPPED, load.now_us);
    custom_parse_mac("02:A4:BB:CC:DD:EE", state.custom.mac);
    state.custom.count = 60001;
    save(dir, "custom_too_long", load, state);
    state.tab = ui::Tab::CustomTo;
    save(dir, "custom_to", load, state);
    state.tab = ui::Tab::CustomFill;
    save(dir, "custom_fill", load, state);
    state.tab = ui::Tab::CustomMac;
    snprintf(state.entry, sizeof(state.entry), "02A4BBCCDDEE");
    save(dir, "custom_mac", load, state);
    state.tab = ui::Tab::CustomVlan;
    snprintf(state.entry, sizeof(state.entry), "4095");
    save(dir, "custom_vlan", load, state);
    custom_start(&load.custom, &state.custom, load.now_us);
    state.tab = ui::Tab::Check;
    save(dir, "check_busy", load, state);

    save(dir, "home", good, ui::Tab::Home);
    static ui_model_t running = good;
    running.router.on = true;
    running.router.config = { 10, 0, false, false };
    running.router.state = ROUTER_SERVING;
    save(dir, "home-router", running, ui::Tab::Home);
    static ui_model_t home_bad = down;
    save(dir, "home-bad", home_bad, ui::Tab::Home);
    static ui_model_t home_long = good;
    snprintf(home_long.neighbors.lldp.name, sizeof(home_long.neighbors.lldp.name), "%s", std::string(47, 'n').c_str());
    snprintf(home_long.neighbors.lldp.port, sizeof(home_long.neighbors.lldp.port), "%s", "GigabitEthernet1/0/24");
    save(dir, "home-long-neighbour", home_long, ui::Tab::Home);
    static ui_model_t home_test = good;
    home_test.send_ready = true;
    ping_check_start(&home_test.ping, PING_CONTINUOUS, home_test.now_us);
    save(dir, "home-test", home_test, ui::Tab::Home);

    // Traffic: the home screen and each page, empty, typical and full.
    static ui_model_t traffic_empty = good;
    traffic_empty.port = port_stats_t{};
    static ui_model_t traffic_typical = good;
    fill_traffic(traffic_typical, 12, 3, 3, 2);
    static ui_model_t traffic_full = good;
    fill_traffic(traffic_full, 32, 16, 16, 16);
    save(dir, "traffic_home_empty", traffic_empty, ui::Tab::Home);
    save(dir, "traffic_home_typical", traffic_typical, ui::Tab::Home);
    save(dir, "traffic_home_full", traffic_full, ui::Tab::Home);
    save(dir, "traffic_hosts_empty", traffic_empty, ui::Tab::Traffic);
    save(dir, "traffic_hosts_typical", traffic_typical, ui::Tab::Traffic);
    save(dir, "traffic_hosts_full", traffic_full, ui::Tab::Traffic);
    save(dir, "traffic_vlans_empty", traffic_empty, ui::Tab::TrafficVlans);
    save(dir, "traffic_vlans_typical", traffic_typical, ui::Tab::TrafficVlans);
    save(dir, "traffic_vlans_full", traffic_full, ui::Tab::TrafficVlans);
    // The widest VLAN entries: a 4-digit number, a 7-digit count, and the longest ages the screen shows.
    static ui_model_t traffic_vlans_long = good;
    traffic_vlans_long.port = port_stats_t{};
    traffic_vlans_long.now_ms = 90000000;
    traffic_vlans_long.port.vlan_count = 2;
    traffic_vlans_long.port.vlans[0] = { 4094, 1234567, traffic_vlans_long.now_ms - (12 * 60 + 5) * 1000 };
    traffic_vlans_long.port.vlans[1] = { 1, 7654321, traffic_vlans_long.now_ms - (23 * 3600 + 59 * 60) * 1000 };
    save(dir, "traffic_vlans_long", traffic_vlans_long, ui::Tab::TrafficVlans);
    save(dir, "traffic_rates_empty", traffic_empty, ui::Tab::TrafficRates);
    save(dir, "traffic_rates_typical", traffic_typical, ui::Tab::TrafficRates);
    save(dir, "traffic_rates_full", traffic_full, ui::Tab::TrafficRates);
    save(dir, "cable_router_running", running, ui::Tab::Cable);
    save(dir, "advanced_router_running", running, ui::Tab::Advanced);
    static ui_model_t router = good;
    save(dir, "test", router, ui::Tab::Advanced);
    static ui_model_t idle = good;
    idle.loop_state = UI_LOOP_IDLE;
    save(dir, "test_idle", idle, ui::Tab::Advanced);
    static ui_model_t net = good;
    net.vlan = 20;
    net.speed = UI_SPEED_100;
    ui::State nstate;
    nstate.tab = ui::Tab::NetSettings;
    save(dir, "net_settings", net, nstate);
    static ui_model_t net_run = net;
    net_run.router.on = true;
    save(dir, "net_settings_router", net_run, nstate);
    ui::State rstate;
    rstate.tab = ui::Tab::Router;
    rstate.router = { 10, 0, false, false };
    save(dir, "router_setup", router, rstate);
    rstate.router = { 0, 0, false, false };
    save(dir, "router_setup_error", router, rstate);
    rstate.tab = ui::Tab::RouterServed;
    rstate.router = { 10, 0, false, false };
    snprintf(rstate.entry, sizeof(rstate.entry), "10");
    save(dir, "router_served_keys", router, rstate);
    rstate.tab = ui::Tab::RouterUpstream;
    save(dir, "router_upstream_keys", router, rstate);

    router.router.on = true;
    router.router.config = { 10, 0, false, false };
    snprintf(router.router.served_ip, sizeof(router.router.served_ip), "192.168.50.1");
    snprintf(router.router.upstream_ip, sizeof(router.router.upstream_ip), "192.168.100.123");
    snprintf(router.router.other_server, sizeof(router.router.other_server), "192.168.10.1");
    router.router.clients = 3;
    router.router.from_upstream_kbps = 52345;
    router.router.to_upstream_kbps = 1200;
    const struct { router_state_t state; const char *name; } router_states[] = {
        { ROUTER_NO_LINK, "router_status_no_link" },
        { ROUTER_NO_UPSTREAM, "router_status_no_upstream" },
        { ROUTER_NO_SUBNET, "router_status_no_subnet" },
        { ROUTER_CHECKING, "router_status_checking" },
        { ROUTER_OTHER_SERVER, "router_status_other_server" },
        { ROUTER_SERVING, "router_status_serving" },
    };
    for (const auto &rs : router_states) {
        router.router.state = rs.state;
        save(dir, rs.name, router, ui::Tab::RouterRun);
    }

    // Wi-Fi served side. The longest name (LinkScope-FFFF), password and VLAN are the ones that must fit.
    static ui_model_t wifi = good;
    wifi.router = {};
    snprintf(wifi.router.ssid, sizeof(wifi.router.ssid), "LinkScope-1A2B");
    snprintf(wifi.router.password, sizeof(wifi.router.password), "k7m4p2qx");
    ui::State wstate;
    wstate.tab = ui::Tab::Router;
    wstate.router = { 0, 0, true, false };
    save(dir, "router_setup_wifi", wifi, wstate);
    static ui_model_t wifi_long = wifi;
    snprintf(wifi_long.router.ssid, sizeof(wifi_long.router.ssid), "LinkScope-FFFF");
    snprintf(wifi_long.router.password, sizeof(wifi_long.router.password), "mwmwmwmw");
    ui::State wlong = wstate;
    wlong.router = { 0, 4094, true, false };
    save(dir, "router_setup_wifi_long", wifi_long, wlong);
    ui::State werror = wstate;
    werror.router = { 0, 5000, true, false };
    save(dir, "router_setup_wifi_error", wifi, werror);

    static ui_model_t wifi_run = wifi;
    wifi_run.router.on = true;
    wifi_run.router.config = { 0, 0, true, false };
    wifi_run.router.state = ROUTER_SERVING;
    snprintf(wifi_run.router.upstream_ip, sizeof(wifi_run.router.upstream_ip), "192.168.100.123");
    wifi_run.router.clients = 3;
    wifi_run.router.from_upstream_kbps = 52345;
    wifi_run.router.to_upstream_kbps = 1200;
    save(dir, "router_status_wifi", wifi_run, ui::Tab::RouterRun);
    static ui_model_t wifi_long_run = wifi_long;
    wifi_long_run.router = wifi_run.router;
    wifi_long_run.router.config = { 0, 4094, true, false };
    snprintf(wifi_long_run.router.ssid, sizeof(wifi_long_run.router.ssid), "LinkScope-FFFF");
    snprintf(wifi_long_run.router.password, sizeof(wifi_long_run.router.password), "mwmwmwmw");
    snprintf(wifi_long_run.router.upstream_ip, sizeof(wifi_long_run.router.upstream_ip), "192.168.255.255");
    wifi_long_run.router.clients = 8;
    save(dir, "router_status_wifi_long", wifi_long_run, ui::Tab::RouterRun);

    static ui_model_t wifi_nocable = wifi_run;
    wifi_nocable.router.upstream_ip[0] = 0;
    save(dir, "router_status_wifi_no_upstream", wifi_nocable, ui::Tab::RouterRun);
    static ui_model_t wifi_dead = wifi_run;
    wifi_dead.router.state = ROUTER_NO_WIFI;
    save(dir, "router_status_wifi_no_module", wifi_dead, ui::Tab::RouterRun);
    static ui_model_t cable_dead = wifi_run;
    cable_dead.router.config = { 10, 0, false, false };
    cable_dead.router.state = ROUTER_NO_WIFI;
    save(dir, "router_status_no_wifi_cable", cable_dead, ui::Tab::RouterRun);

    // The code: on a serving Wi-Fi router, and back to the status when the state changes underneath.
    ui::State qstate;
    qstate.tab = ui::Tab::RouterQr;
    save(dir, "router_qr", wifi_run, qstate);
    static ui_model_t wifi_qr_closed = wifi_run;
    wifi_qr_closed.router.state = ROUTER_NO_WIFI;
    save(dir, "router_qr_closed", wifi_qr_closed, qstate);

    // The control centre: over Home with the router off, and over the running router after its first Stop tap.
    static ui_model_t centre_off = wifi_run;
    centre_off.router.on = false;
    centre_off.vlan = 20;
    ui::State centre;
    centre.tab = ui::Tab::Home;
    centre.centre = true;
    save(dir, "centre", centre_off, centre);
    ui::State centre_run;
    centre_run.tab = ui::Tab::RouterRun;
    centre_run.centre = true;
    centre_run.centre_confirm = true;
    save(dir, "centre-router", wifi_run, centre_run);

    test_taps();
    test_header_back();
    test_navigation();
    test_router_taps();
    test_wifi_taps();
    test_wifi_upstream();
    test_router_layout();
    test_centre();
    test_tiles();
    test_swipes();
    test_wifi_tile();
    test_review_fixes();
    test_traffic();
    save_wifi_upstream(dir);
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
