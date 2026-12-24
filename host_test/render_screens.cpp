// Draws every screen in several states and saves PNGs. Fails if a button can't be tapped.
#include <cstdio>
#include <cstdlib>
#include <string>
#include "ui_view.hpp"

static int s_failed;

static void save(const std::string &dir, const char *name, const ui_model_t &m, ui::Tab tab)
{
    M5Canvas c;
    c.setColorDepth(16);
    c.createSprite(ui::kSize, ui::kSize);
    ui::draw(c, m, tab);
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

static ui_model_t s_hit;

static void expect_hit(ui::Tab tab, int x, int y, ui::Action want)
{
    if (ui::hit(s_hit, tab, x, y) != want) {
        printf("FAIL: tap at %d,%d on tab %d\n", x, y, (int)tab);
        s_failed++;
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
    save(dir, "test_pass", good, ui::Tab::Test);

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
    save(dir, "send_no_ip", send, ui::Tab::Send);
    send.ping_ready = true;
    save(dir, "send_ready", send, ui::Tab::Send);
    ping_check_start(&send.ping, PING_QUICK, send.now_us);
    ping(send, 4000, 0);
    save(dir, "send_quick_running", send, ui::Tab::Send);
    ping(send, 6100, 0);
    save(dir, "send_quick_good", send, ui::Tab::Send);
    ping_check_start(&send.ping, PING_QUICK, send.now_us);
    ping(send, 11200, 9);
    save(dir, "send_quick_bad", send, ui::Tab::Send);
    send.ping_mode = PING_CONTINUOUS;
    save(dir, "send_continuous_ready", send, ui::Tab::Send);
    ping_check_start(&send.ping, PING_CONTINUOUS, send.now_us);
    ping(send, 95000, 0);
    save(dir, "send_continuous_early", send, ui::Tab::Send);
    ping_check_end(&send.ping, PING_STOPPED, send.now_us);
    ping_check_start(&send.ping, PING_CONTINUOUS, send.now_us);
    ping(send, 3 * 3600 * 1000 + 720000, 0);
    ping(send, 1500, 1);
    ping(send, 250000, 0);
    ping_check_offline(&send.ping, send.now_us);
    ping_check_resume(&send.ping, send.now_us);
    ping(send, 300, 0);
    save(dir, "send_continuous", send, ui::Tab::Send);
    ping_check_offline(&send.ping, send.now_us);
    save(dir, "send_paused", send, ui::Tab::Send);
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
    save(dir, "test_fail", bad, ui::Tab::Test);
    save(dir, "log_events", bad, ui::Tab::Log);

    expect_hit(ui::Tab::Link, 5, 470, ui::Action::ShowLink);
    expect_hit(ui::Tab::Link, 475, 470, ui::Action::ShowLog);
    expect_hit(ui::Tab::Link, 240, 280, ui::Action::None);
    expect_hit(ui::Tab::Cable, 400, 365, ui::Action::ResetCounters);
    expect_hit(ui::Tab::Test, 80, 70, ui::Action::SpeedAuto);
    expect_hit(ui::Tab::Test, 400, 70, ui::Action::Speed10);
    expect_hit(ui::Tab::Test, 240, 180, ui::Action::PairsMdi);
    expect_hit(ui::Tab::Test, 100, 290, ui::Action::Loopback);
    expect_hit(ui::Tab::Test, 400, 290, ui::Action::OpenSend);
    expect_hit(ui::Tab::Send, 240, 450, ui::Action::ShowPeer);
    expect_hit(ui::Tab::Send, 240, 370, ui::Action::PingContinuous);
    expect_hit(ui::Tab::Send, 400, 370, ui::Action::None); // no address yet
    s_hit.ping_ready = true;
    expect_hit(ui::Tab::Send, 400, 370, ui::Action::PingStart);
    ping_check_start(&s_hit.ping, PING_QUICK, 1);
    expect_hit(ui::Tab::Send, 400, 370, ui::Action::PingStop);
    expect_hit(ui::Tab::Send, 240, 370, ui::Action::None); // the mode is fixed during a run
    expect_hit(ui::Tab::Test, -1, 70, ui::Action::None);
    puts(s_failed ? "FAILED" : "all passed");
    return s_failed != 0;
}
