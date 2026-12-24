# Port Overview Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development to implement this plan task-by-task.

**Goal:** A seventh home tile, Traffic, showing the hosts, VLANs and broadcast activity heard on the port.

**Architecture:** A plain C module counts every received frame into fixed-size tables. `eth_port.c` feeds it under
its receive lock and copies it into `ui_model_t`; `ui_view` and the console only read the copy.

**Tech Stack:** ESP-IDF 6.0.3, M5GFX, host tests with CMake and ASan/UBSan.

**Spec:** docs/superpowers/specs/2026-12-24-port-overview-design.md

## Global Constraints

- Listen only: no frame is stored or sent.
- 32 hosts, 16 VLANs, 16 broadcast senders, 16 asked-for addresses. A full table drops the entry heard longest ago.
- `port_stats` has no ESP-IDF dependencies. 1 KB stack frame limit per function, no warnings.
- Everything is cleared when the link drops and when LinkScope's VLAN changes. Counted in all modes, router included.
- No real addresses, network names or local paths in the repository.
- Tests: `cmake -S host_test -B host_test/build && cmake --build host_test/build -j4 && ctest --test-dir host_test/build -j5`
- Firmware: `idf.py build`

## Review Focus

- Short or cut-off frames, tagged and untagged: nothing is read past `len`.
- A flood of new source addresses: tables stay within size, the busiest senders survive the list turning over.
- Priority-tagged frames (VLAN 0): counted as traffic, not listed as a VLAN.
- An address asked for and later heard: it leaves "asked for, not heard". An ARP probe or an announcement
  (target equals sender) is not an ask.
- The millisecond clock wrapping: "last heard" ages stay correct.

## Task 1: The counting module

**Files:** create `components/packet_gen/include/port_stats.h`, `components/packet_gen/src/port_stats.c`,
`host_test/test_port.c`; modify `components/packet_gen/CMakeLists.txt`, `host_test/CMakeLists.txt` (test name `port`).

**Interfaces** (uses `device_list_t` and `vlan_tag.h`):

```c
#define PORT_VLANS_MAX 16
#define PORT_SENDERS_MAX 16
#define PORT_ASKED_MAX 16
#define PORT_ASKED_TIMES 3
#define PORT_TOP 3
typedef struct { uint16_t vlan; uint32_t frames, seen_ms; } port_vlan_t;
typedef struct { uint8_t mac[6]; uint32_t frames, seen_ms; } port_sender_t;
typedef struct { uint8_t ip[4]; uint8_t times; uint32_t seen_ms; } port_asked_t;
typedef struct {
    device_list_t hosts;                       /* from ARP */
    port_vlan_t vlans[PORT_VLANS_MAX];         /* sorted by number */
    port_sender_t senders[PORT_SENDERS_MAX];   /* of broadcasts */
    port_asked_t asked[PORT_ASKED_MAX];        /* ARP targets */
    uint8_t vlan_count, sender_count, asked_count;
    uint8_t dhcp_server[4];                    /* all zero until one is heard */
    uint32_t broadcast, multicast, arp, dhcp_requests;
    uint32_t broadcast_per_s, multicast_per_s, arp_per_s;
    uint32_t last_broadcast, last_multicast, last_arp, last_ms; /* for the rates */
} port_stats_t;

void port_stats_clear(port_stats_t *p);
void port_stats_frame(port_stats_t *p, const uint8_t *frame, size_t len, uint32_t now_ms); /* as received, tag and all */
void port_stats_tick(port_stats_t *p, uint32_t now_ms); /* updates the rates when 1000 ms or more have passed */
size_t port_stats_top(const port_stats_t *p, port_sender_t out[PORT_TOP]); /* most frames first */
size_t port_stats_unheard(const port_stats_t *p, port_asked_t *out, size_t max); /* asked >= 3 times, not in hosts */
```

- [ ] Write `test_port.c` first and see it fail: one test per Review Focus line, plus ARP (tagged and untagged)
  adds a host; a DHCP offer or ack (UDP source port 67) sets `dhcp_server`; a discover or request (to port 67)
  counts `dhcp_requests`; rates after a 2000 ms tick; each table at capacity + 1.
- [ ] Implement. `device_list_learn` expects untagged ARP, so hand it an untagged copy of the first 42 bytes.
- [ ] All tests and `idf.py build` pass. Commit "Count what is heard on the port".

## Task 2: The tile and its screen

**Files:** modify `components/ui_view/include/ui_model.h` (`port_stats_t port; uint32_t now_ms;` add only what is
missing), `ui_view.hpp` (`Tab::Traffic`, `Tab::TrafficVlans`, `Tab::TrafficRates`), `ui_view.cpp`,
`host_test/render_screens.cpp`.

**Consumes:** Task 1's types and functions.

- [ ] Tests first. Home: seven tiles, three rows, 125 px high, Traffic in the first column of the third row;
  every tile opens its screen; the tile line reads "12 hosts", "1 host" or "listening". Traffic: buttons Hosts,
  VLANs, Traffic switch pages and Hosts opens first; header Back goes Home from each; more than one page of hosts
  gives a More button that cycles. Control centre and swipes still work over the new screens.
- [ ] Draw. Hosts: IP, MAC, age; the gateway marked "gateway", the DHCP server "DHCP". VLANs: number, frames, age;
  with none, "No tagged frames. An access port shows none." Traffic: the three rates, DHCP requests, three top
  senders (IP if known, else MAC, with frame count), and up to three "Asked for, not heard" addresses.
- [ ] Render the home screen, each page empty, typical and full; check nothing overlaps or is cut.
- [ ] All tests and `idf.py build` pass. Commit "Add the Traffic tile".

## Task 3: Firmware, console and README

**Files:** modify `main/eth_port.c`, `main/console.c`, `README.md`.

**Consumes:** Task 1's functions, Task 2's `ui_model_t.port`.

- [ ] `on_frame` calls `port_stats_frame` on the raw frame, before the router branch and VLAN stripping, under
  `s_rx_mux`. The sample task calls `port_stats_tick`; link loss and `eth_port_set_vlan` call `port_stats_clear`.
  `eth_port_snapshot` copies it. Check the receive task and console task stacks against the new data.
- [ ] Console command `port` prints hosts, VLANs and traffic.
- [ ] README: the tile, the command, and both "Limits" lines from the spec.
- [ ] All tests and `idf.py build` pass. Commit "Show what is on the port from the live link".

## After the tasks

Final whole-branch review, then flash and check `port` on the board's console against what `status` reports.
