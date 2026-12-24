# Router mode, stage 1 (VLAN to VLAN) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** LinkScope restarts into a router that serves DHCP on one VLAN and NATs it into another VLAN on the same cable.

**Architecture:** All decisions (settings, subnet, DHCP check, frame sorting, when to serve) live in a new pure-C component `router_core`, tested on a PC. `main/router.c` carries them out: the existing Ethernet netif stays the upstream (DHCP client, port VLAN = upstream VLAN), a second netif on the same driver is the served side. Screens and console only read a snapshot and call start/stop.

**Tech Stack:** ESP-IDF 6.0.3 (lwIP IP forwarding and NAPT, esp_netif DHCP server), C / C++17, M5GFX, host tests with CMake + ASan/UBSan.

**Spec:** `docs/superpowers/specs/2026-12-24-router-mode-design.md`

## Global Constraints

- Served and upstream must differ. Either one, not both, may be untagged. VLANs are 1 to 4094.
- Upstream defaults to the Test > VLAN setting until router settings have been saved.
- Served address 192.168.50.1/24; 192.168.60.1/24 if upstream overlaps it.
- Clients get the upstream network's DNS server. Up to 32 clients.
- A DHCP server answering on the served side within 5 seconds means: do not serve, show its address.
- Serve only after upstream has an address. Upstream lost: leases stay. Link drop: stop and check again.
- The mode survives a software restart only. Power cut or crash: tester. Settings stay in NVS.
- In router mode the speed, wire pair, VLAN, loopback and send tools are refused. Link, Cable, Peer and Log work.
- Build: `. ~/esp/esp-idf-v6.0.3/export.sh >/dev/null 2>&1; idf.py build`. Components keep `-Werror=frame-larger-than=1024`.
- PC tests: `cmake -S host_test -B host_test/build -G Ninja && cmake --build host_test/build -j4 && ctest --test-dir host_test/build -j5`
- Commits are local. Push only when asked. The repo is public: no private addresses, device names, MACs or user paths in commits.

## Review Focus

1. Upstream is a wide network such as 192.168.0.0/16 that covers both served subnets: do not serve, say why (Task 1, 3).
2. A switch port still blocking after link-up would hide an existing DHCP server: the 5-second check must only start once upstream has an address (Task 3).
3. DHCP traffic that is not an answer to our question (other transaction, client requests, truncated frames) must not block serving or crash (Task 2).
4. Priority-tagged frames (VLAN 0) belong to the untagged side (Task 2).
5. Full-size packets (1500-byte IP) must pass on the tagged side, where the frame is 4 bytes longer (Task 6).

---

### Task 1: Settings, served subnet, boot mode

**Files:**
- Create: `components/router_core/{CMakeLists.txt, include/router_core.h, src/router_config.c}`, `host_test/test_router.c`
- Modify: `host_test/CMakeLists.txt`

**Interfaces — Produces** (`router_core.h`, with `extern "C"` guards):

```c
typedef struct { uint16_t served, upstream; } router_config_t;   /* VLANs; 0: untagged */
const char *router_config_error(const router_config_t *c);       /* NULL if allowed */
uint8_t router_pick_subnet(uint32_t up_ip, uint32_t up_mask);    /* 50, 60 or 0; addresses in host byte order */
#define ROUTER_BOOT_MARKER 0x524f5554u
bool router_boot_wanted(bool software_reset, uint32_t marker);
#define ROUTER_IP(a, b, c, d) ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))
```

- [ ] **Step 1: Write the failing test** `test_router.c`, with the `CHECK` macro style of `test_load.c`, and add `add_library(router_core ...)`, `test_router` and `add_test(NAME router ...)` like `packet_gen` in `host_test/CMakeLists.txt`.

```c
CHECK(!router_config_error(&(router_config_t){ 10, 0 }));
CHECK(!router_config_error(&(router_config_t){ 0, 20 }));
CHECK(!strcmp(router_config_error(&(router_config_t){ 0, 0 }), "Served and upstream must differ"));
CHECK(!strcmp(router_config_error(&(router_config_t){ 7, 7 }), "Served and upstream must differ"));
CHECK(!strcmp(router_config_error(&(router_config_t){ 4095, 0 }), "VLANs are 1 to 4094"));
CHECK(router_pick_subnet(ROUTER_IP(10,0,0,5), 0xffffff00) == 50);
CHECK(router_pick_subnet(ROUTER_IP(192,168,50,7), 0xffffff00) == 60);
CHECK(router_pick_subnet(ROUTER_IP(192,168,60,7), 0xffffff00) == 50);
CHECK(router_pick_subnet(ROUTER_IP(192,168,1,7), 0xffffc000) == 0);    /* 192.168.0-63 covers both */
CHECK(router_pick_subnet(ROUTER_IP(192,168,3,7), 0xffff0000) == 0);
```

```c
CHECK(router_boot_wanted(true, ROUTER_BOOT_MARKER));
CHECK(!router_boot_wanted(false, ROUTER_BOOT_MARKER));   /* power cut or crash */
CHECK(!router_boot_wanted(true, 0));
```

- [ ] **Step 2:** Run the PC tests. Expected: build fails, `router_core.h` missing.
- [ ] **Step 3:** Implement the three functions in `router_config.c`. Overlap means the two networks share an address under the shorter of the two masks.
- [ ] **Step 4:** Run the PC tests. Expected: all pass, `router` among them.
- [ ] **Step 5:** Commit the component, test, spec and this plan: `Add router mode design, settings and subnet choice`.

### Task 2: DHCP check frames and VLAN sorting

**Files:**
- Create: `components/router_core/src/router_frames.c`
- Modify: `router_core.h`, `components/router_core/CMakeLists.txt` (`PRIV_INCLUDE_DIRS` or `REQUIRES packet_gen` for `vlan_tag.h`, `net_bytes.h`), `host_test/test_router.c`

**Interfaces — Produces:**

```c
#define ROUTER_PROBE_LEN 342
void router_probe_write(uint8_t frame[ROUTER_PROBE_LEN], const uint8_t mac[6], uint32_t xid); /* untagged DHCPDISCOVER, broadcast flag set */
/* The server's address (host order) if the untagged frame is a DHCP offer to our question, else 0. */
uint32_t router_probe_reply(const uint8_t *frame, size_t len, const uint8_t mac[6], uint32_t xid);
typedef enum { ROUTER_SIDE_NONE, ROUTER_SIDE_SERVED, ROUTER_SIDE_UPSTREAM } router_side_t;
router_side_t router_sort(uint8_t *frame, size_t *len, const router_config_t *c); /* strips the tag */
```

- [ ] **Step 1: Failing tests.** A test helper `make_offer(buf, xid, mac, server)` turns a written probe into an offer (op 2, UDP 67→68, option 53 = 2, option 54 = server) and returns its length.
  - Probe: destination all `ff`, ethertype 0x0800, UDP 68→67, IPv4 header checksum sums to 0xffff, option 53 = 1, `chaddr` = our MAC.
  - `router_probe_reply` returns `ROUTER_IP(10,0,0,1)` for the offer; 0 for: wrong xid, wrong `chaddr`, the probe itself, option 53 = 6 (NAK), every length from 0 to len-1 of an offer cut short, an option length running past the end.
  - An offer without option 54 returns the IPv4 source address.
  - `router_sort` with `{10, 0}`: VLAN 10 → SERVED, length shrinks by 4, bytes equal the untagged original; untagged → UPSTREAM; VLAN 0 tag → UPSTREAM, stripped; VLAN 30 → NONE, unchanged. With `{0, 20}`: untagged → SERVED, VLAN 20 → UPSTREAM.
- [ ] **Step 2:** Run the PC tests. Expected: link errors for the three functions.
- [ ] **Step 3:** Implement them.
- [ ] **Step 4:** Run the PC tests. Expected: all pass under ASan.
- [ ] **Step 5:** Commit: `Add the DHCP server check and VLAN sorting`.

### Task 3: When to serve

**Files:**
- Create: `components/router_core/src/router_serve.c`
- Modify: `router_core.h`, `host_test/test_router.c`

**Interfaces — Produces:**

```c
typedef enum { ROUTER_NO_LINK, ROUTER_NO_UPSTREAM, ROUTER_NO_SUBNET, ROUTER_CHECKING,
               ROUTER_OTHER_SERVER, ROUTER_SERVING } router_state_t;
typedef enum { ROUTER_DO_NOTHING, ROUTER_SEND_PROBE, ROUTER_START_SERVING, ROUTER_STOP_SERVING } router_action_t;
typedef struct { bool link; uint32_t up_ip, up_mask; uint32_t offer_from; /* 0: none */ } router_inputs_t;
typedef struct { router_state_t state; uint8_t subnet; uint32_t check_start_ms, last_probe_ms, other_server; } router_serve_t;
#define ROUTER_CHECK_MS 5000
#define ROUTER_PROBE_EVERY_MS 1500
router_action_t router_serve_step(router_serve_t *s, const router_inputs_t *in, uint32_t now_ms); /* a zeroed s is the start */
```

- [ ] **Step 1: Failing tests**, stepping every 100 ms:
  - No link: `ROUTER_NO_LINK`, no action. Link without `up_ip`: `ROUTER_NO_UPSTREAM`, no probe for 60 s.
  - Upstream address at t: probes at t, t+1500, t+3000 (and t+4500), `ROUTER_START_SERVING` once at t+5000, `subnet == 50`, state `ROUTER_SERVING`.
  - `offer_from` during checking: `ROUTER_OTHER_SERVER`, `other_server` kept, never starts; link down then up with upstream again: checks anew.
  - While serving, `up_ip = 0` with link: stays `ROUTER_SERVING`, no action.
  - While serving, link down: `ROUTER_STOP_SERVING` once, then `ROUTER_NO_LINK`.
  - While serving, upstream becomes 192.168.50.x/24: `ROUTER_STOP_SERVING`, then checking, then start with `subnet == 60`.
  - Upstream /16 in 192.168: `ROUTER_NO_SUBNET`, no probe.
  - Times crossing the `uint32_t` wrap still give 5000 ms.
- [ ] **Step 2:** Run the PC tests. Expected: link error for `router_serve_step`.
- [ ] **Step 3:** Implement. One action per call; offers count only in `ROUTER_CHECKING`.
- [ ] **Step 4:** Run the PC tests. Expected: all pass.
- [ ] **Step 5:** Commit: `Decide when the router may serve`.

### Task 4: Screens

**Files:**
- Modify: `components/ui_view/{CMakeLists.txt (REQUIRES router_core), include/ui_model.h, include/ui_view.hpp, src/ui_view.cpp}`, `host_test/{CMakeLists.txt, render_screens.cpp}`

**Interfaces — Consumes:** `router_config_t`, `router_config_error`, `router_state_t`.
**Produces:**

```c
/* ui_model.h */
typedef struct {
    bool on;                 /* started as a router */
    router_config_t config;  /* in use, or the one to offer in the setup */
    router_state_t state;
    char served_ip[16], upstream_ip[16], other_server[16];
    unsigned clients;
    uint32_t from_upstream_kbps, to_upstream_kbps;
} ui_router_t;               /* ui_model_t gets: ui_router_t router; */
```

`ui::Tab`: add `Router, RouterServed, RouterUpstream` **between `PortVlan` and `Load`** (`in_load` and `in_custom` compare ranges). `ui::Action`: `ShowRouter` (handled inside), `RouterStart`, `RouterStop` (for the caller). `ui::State`: `router_config_t router`.

- [ ] **Step 1: Failing tap tests** in `render_screens.cpp`:
  - Test tab, tap `(400, 364)`: `Tab::Router`, `s.router` copied from `m.router.config`.
  - With `{0,0}`, tap Start `(320, 370)`: `Action::None`. Tap served row `(240, 76)`, type `10`, OK: `s.router.served == 10`, start now returns `Action::RouterStart`. `4095` is not accepted; empty means untagged. Upstream row is `(240, 120)`. Back `(80, 370)` returns to Test.
  - With `m.router.on`: Test tab `(240, 370)` returns `Action::RouterStop`; taps at `(400, 70)` and `(100, 290)` return `None`.
  - Save PNGs: `test` (with the Router button), `router_setup`, and the status screen in every `router_state_t`.
- [ ] **Step 2:** Run the PC tests. Expected: compile errors for the new names.
- [ ] **Step 3:** Implement.
  - Test tab: button "Router" at `{col(2), 334, kThird, 60}`; the line beside it becomes "All but Send drop the link."
  - Setup: title "Router", `setting_row`s "Served side" and "Upstream" (value "VLAN n" or "untagged"), row "Addresses handed out" = "192.168.50.x", "Back" and "Start router".
  - Status (Test tab when `router.on`, tab bar label "Router"): headline by state: "Running", "No link", "Waiting for an upstream address", "Checking the served side", "Upstream uses 192.168.50 and .60", "Not serving: <ip> has DHCP"; rows Served, Upstream, Clients, From upstream, To upstream (Mbit/s, one decimal); wide "Stop router".
- [ ] **Step 4:** Run the PC tests, then look at every new PNG: nothing clipped or overlapping.
- [ ] **Step 5:** Commit: `Add the router screens`.

### Task 5: The router on the board

**Files:**
- Create: `main/router.h`, `main/router.c`
- Modify: `main/{CMakeLists.txt, eth_port.c, eth_port.h, app_main.cpp, console.c, packet_sender.c}`, `sdkconfig.defaults`

**Interfaces — Consumes:** Tasks 1–4.
**Produces:**

```c
void router_boot(void);        /* after NVS init, before eth_port_start: reads and clears the RTC marker, loads settings */
bool router_mode(void);
router_config_t router_config(void);
esp_err_t router_start_mode(const router_config_t *c);  /* check, save, set marker, esp_restart */
void router_stop_mode(void);                            /* clear marker, esp_restart */
esp_err_t router_init(esp_netif_t *upstream, const uint8_t mac[6]);  /* router mode only */
void router_on_frame(uint8_t *buf, size_t len);         /* takes ownership of buf */
void router_snapshot(ui_router_t *out);
/* eth_port.h */
esp_err_t eth_port_transmit_vlan(uint16_t vlan, void *frame, size_t len);  /* 0: untagged, whatever the port VLAN */
```

- [ ] **Step 1:** `sdkconfig.defaults`: `CONFIG_LWIP_IP_FORWARD=y`, `CONFIG_LWIP_IPV4_NAPT=y`, `CONFIG_LWIP_DHCPS_MAX_STATION_NUM=32`. Move the ignored `sdkconfig` to the scratchpad so it is regenerated, build, and diff the two: only these and their dependents change.
- [ ] **Step 2:** `router.c` mode and settings: `RTC_NOINIT_ATTR` marker, `esp_reset_reason() == ESP_RST_SW`, NVS namespace `linkscope`, keys `r_served`, `r_up` (u16); stored values that fail `router_config_error` count as not saved; default `{0, tester VLAN}`.
- [ ] **Step 3:** `eth_port.c`: in router mode the port VLAN is `router_config().upstream`; `on_frame` keeps its statistics and LLDP/CDP parsing, then hands `buf` to `router_on_frame` instead of stripping and passing it on; `set_speed`, `set_pairs`, `set_vlan`, `loopback_test` return `ESP_ERR_INVALID_STATE`, as do the three `packet_sender_start_*`. `eth_port_snapshot` fills `out->router`.
- [ ] **Step 4:** `router.c` networking:
  - Served netif: own `esp_netif_inherent_config_t` (`ESP_NETIF_DHCP_SERVER | ESP_NETIF_FLAG_AUTOUP`, key `LAN`, our MAC, `ESP_NETIF_NETSTACK_DEFAULT_ETH`), driver config whose transmit calls `eth_port_transmit_vlan(served, ...)`; DHCP DNS offer option (`OFFER_DNS`) set once.
  - `esp_netif_set_default_netif(upstream)`.
  - `on_frame` side: `router_sort`; served frames go to `router_probe_reply`, then to the served netif only while serving, under a mutex also held around start and stop; keep the "for us" filter (broadcast, multicast, our MAC).
  - A task (stack 4096, every 100 ms) feeds `router_serve_step`. Start: `esp_netif_set_ip_info` (192.168.`subnet`.1/24, gateway the same), upstream DNS via `esp_netif_get/set_dns_info`, `esp_netif_action_start`, `esp_netif_napt_enable(served)`; if any fails, log it and stop again. Stop: `esp_netif_action_stop`.
  - Clients: MACs from `IP_EVENT_ASSIGNED_IP_TO_CLIENT` (up to 32), counted when `esp_netif_dhcps_get_clients_by_mac` still returns an address. Rates: bytes through the served netif per second.
- [ ] **Step 5:** `app_main.cpp`: call `router_boot()`, carry `router_config_t` in `Command`, handle `RouterStart`/`RouterStop`. `console.c`: `router start <1-4094|none> <1-4094|none>` and `router stop`; `status` prints state, both sides, clients and rates.
- [ ] **Step 6:** Build, run the PC tests, flash (`cd build; esptool --chip esp32p4 --port /dev/cu.usbmodem101 -b 921600 write-flash @flash_args`, three "Hash of data verified").
- [ ] **Step 7: Board checks needing no switch change**, on the console: `router start none none` refused; `router start 10 none` restarts, `status` shows an upstream address and after 5 s "Running" on 192.168.50.1 (VLAN 10 reaches nobody yet); `load`, `vlan 5`, `loopback` refused; `router stop` returns to the tester and `vlan` still shows the old value; after `router start 10 none`, unplug and replug power: tester.
- [ ] **Step 8:** Commit: `Add router mode: DHCP server and NAT between two VLANs`.

### Task 6: Test through the switch, document

**Files:**
- Modify: `README.md`, `docs/superpowers/specs/2026-12-24-router-mode-design.md` (status, measured speed)

- [ ] **Step 1:** Ask the user to set up: a tagged VLAN for LinkScope's switch port, another port untagged in that VLAN, a wired client on it.
- [ ] **Step 2: With the client, check each:** gets 192.168.50.x, gateway and DNS; reaches the internet; `ping -D -s 1472` to the upstream gateway succeeds (1500-byte packets); client count 1 and both rates move; upstream cable unplugged and replugged: serving stops, checks, resumes; with served and upstream swapped, so the served side already has a DHCP server (the other side then needs one too): "Not serving: <ip> has DHCP"; `Stop router` on screen returns to the tester.
- [ ] **Step 3:** Measure throughput both ways with a speed test from the client, and note it in README and spec.
- [ ] **Step 4:** README section "Router": what it does, that it is not a firewall, what the switch must provide, console commands.
- [ ] **Step 5:** Commit: `Document router mode`.
