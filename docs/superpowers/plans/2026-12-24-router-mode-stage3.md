# Router mode stage 3, Wi-Fi upstream: implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development to implement this plan task by task. Steps use checkbox (`- [ ]`) syntax.

**Goal:** LinkScope joins an existing Wi-Fi network and shares it, through NAT, with devices on the cable.

**Architecture:** The rules (settings, saved list, which network to join and when) are pure code in `router_core`. A new station module drives the ESP32-C6. The router task takes its upstream from the station netif instead of the port netif; the served side is the VLAN netif of stage 1.

**Tech stack:** ESP-IDF 6.0.3, esp_hosted 3.1.0, esp_wifi_remote 1.6.5, lwIP NAPT, M5GFX.

**Spec:** `docs/superpowers/specs/2026-12-24-router-mode-design.md`, "Stage 3 details".

## Global constraints

- Wi-Fi is on one side only. With Wi-Fi upstream the served side is untagged unless a VLAN is chosen.
- Up to 5 saved networks, order is preference; saved only after a successful join; stored unencrypted in NVS.
- Open, WPA2 and WPA3 password networks. Passwords are 8 to 63 characters. Company logins are listed, not joinable. No hidden networks. 2.4 GHz.
- Retry: rescan every 10 s while nothing is joined; after a lost network, reconnect to it every 5 s, and after 30 s try the saved ones in order. Never leave a working network.
- The tester never powers the module; it is held in reset whenever Wi-Fi is not in use. `init_cfg.nvs_enable = 0`.
- Passwords are never logged, and never copied into `ui_router_t`.
- Build: no warnings from our code. PC tests: `cmake -S host_test -B host_test/build && cmake --build host_test/build -j4 && ctest --test-dir host_test/build`.
- Public repo: no IP addresses of real networks, network names, MAC addresses or local paths.

## Review focus

1. A wrong or changed password on a saved network: the list or keyboard appears; no endless retry of that one network.
2. A network name with UTF-8 characters or 32 bytes: joins, saves and draws without overflow.
3. With Wi-Fi upstream, nothing but the served side goes out on the cable: no DHCP client requests from the port netif.
4. A hotspot that sleeps and returns: rejoined by itself; wired devices keep their addresses.
5. A damaged or short saved blob in NVS: treated as an empty list, no crash.

---

### Task 1: Rules in `router_core`

**Files:** modify `components/router_core/include/router_core.h`, `src/router_config.c`, `src/router_frames.c`; create `src/router_wifi.c` (add it to the component and to `host_test/CMakeLists.txt`); test `host_test/test_router.c`.

**Produces:**

```c
/* router_config_t gains: bool up_wifi;  -- upstream is a Wi-Fi network, upstream VLAN is ignored */
#define ROUTER_NET_SSID 33
#define ROUTER_NET_PASSWORD 64
#define ROUTER_SAVED_MAX 5
#define ROUTER_SEEN_MAX 20
typedef struct { char ssid[ROUTER_NET_SSID]; char password[ROUTER_NET_PASSWORD]; } router_saved_net_t;
typedef struct { uint8_t count; router_saved_net_t net[ROUTER_SAVED_MAX]; } router_saved_t;
typedef enum { ROUTER_NET_OPEN, ROUTER_NET_PASSWORD_NEEDED, ROUTER_NET_UNSUPPORTED } router_security_t;
typedef struct { char ssid[ROUTER_NET_SSID]; int8_t rssi; uint8_t security; } router_net_t;
int  router_saved_find(const router_saved_t *s, const char *ssid);              /* index or -1 */
void router_saved_add(router_saved_t *s, const char *ssid, const char *password); /* to the top */
void router_saved_up(router_saved_t *s, unsigned i);
void router_saved_forget(router_saved_t *s, unsigned i);
void router_saved_clean(router_saved_t *s);   /* after loading: invalid content gives an empty list */
const char *router_signal(int8_t rssi);       /* "strong" >= -60, "fair" >= -72, else "weak" */

typedef enum { ROUTER_WIFI_SEARCHING, ROUTER_WIFI_PICK, ROUTER_WIFI_JOINING, ROUTER_WIFI_JOINED,
               ROUTER_WIFI_REJOINING, ROUTER_WIFI_WRONG_PASSWORD, ROUTER_WIFI_NOT_FOUND } router_wifi_state_t;
typedef enum { ROUTER_JOIN_NOTHING, ROUTER_JOIN_SCAN, ROUTER_JOIN_CONNECT, ROUTER_JOIN_SAVE } router_join_action_t;
typedef enum { ROUTER_FAIL_NONE, ROUTER_FAIL_PASSWORD, ROUTER_FAIL_NOT_FOUND } router_join_fail_t;
typedef struct {
    const router_saved_t *saved;
    const router_net_t *seen; unsigned seen_count; bool scan_done; /* a scan finished since the last call */
    bool joined;                    /* associated and with an address */
    router_join_fail_t fail;        /* a connect attempt failed since the last call */
} router_join_in_t;
typedef struct { router_wifi_state_t state; router_saved_net_t target; bool by_user; uint8_t tried;
                 uint32_t since_ms, next_ms; } router_join_t; /* zeroed is the start */
router_join_action_t router_join_step(router_join_t *j, const router_join_in_t *in, uint32_t now_ms);
void router_join_user(router_join_t *j, const char *ssid, const char *password, uint32_t now_ms);
void router_join_rescan(router_join_t *j);  /* Change network: drop the target, go to PICK after a scan */
```

`ROUTER_JOIN_CONNECT` connects to `j->target`; `ROUTER_JOIN_SAVE` saves `j->target`. `tried` is a bit per saved index that has failed since the last successful join.

Behaviour of `router_join_step`:
- zeroed: returns `SCAN` once, state `SEARCHING`.
- scan done while searching or picking: first saved network present in `seen` and not in `tried` becomes the target (`JOINING`, `CONNECT`); else `PICK`, and `SCAN` again 10 s later.
- `router_join_user`: target set, `by_user`, `JOINING`; the next step returns `CONNECT`.
- joined while joining: `JOINED`, returns `SAVE` if `by_user`, else nothing; clears `tried`.
- fail while joining, `by_user`: `WRONG_PASSWORD` or `NOT_FOUND`; stays there, no retry. 20 s without joined or fail counts as not found.
- fail while joining a saved one: its bit goes into `tried`; `SCAN`, state `SEARCHING`.
- joined lost: `REJOINING`; `CONNECT` at once and every 5 s; after 30 s: `tried` cleared, `SCAN`, `SEARCHING`. `PICK` reached this way still rescans every 10 s.

- [ ] **Step 1: Write the failing tests** in `test_router.c`:
  - `config_up_wifi`: `{.up_wifi=true}` is allowed; `{.wifi=true,.up_wifi=true}` gives `"Wi-Fi can be on one side only"`; `{.served=4095,.up_wifi=true}` gives the VLAN error.
  - `sort_up_wifi`: with `served=0`, an untagged frame is `ROUTER_SIDE_SERVED`; a tagged one is `ROUTER_SIDE_NONE`. With `served=10`, a VLAN 10 frame is served and stripped, untagged is none. Nothing is ever `ROUTER_SIDE_UPSTREAM`.
  - `saved_list`: six adds keep the newest five, newest first; adding an existing name moves it to the top with the new password; `up(2)` swaps 2 and 1; `up(0)` and an index past `count` do nothing; `forget` closes the gap.
  - `saved_clean`: `count = 9`, or a name with no terminator, gives `count == 0`.
  - `join_prefers_order`: two saved, both seen, the weaker is first saved: it is chosen.
  - `join_none_in_range`: `PICK`; `SCAN` again at 10 s, not at 9.9 s.
  - `join_user_wrong_password`: state `WRONG_PASSWORD`, then 60 s of steps return no `CONNECT`.
  - `join_user_success_saves`: returns `SAVE` once.
  - `join_saved_bad_falls_back`: first saved fails, second is tried; both fail: `PICK`, no further `CONNECT` on rescans.
  - `join_lost_then_others`: `CONNECT` at 0 s, 5 s, ... 25 s; `SCAN` at 30 s.
- [ ] **Step 2: Run the PC tests.** Expected: fails to compile (new names missing).
- [ ] **Step 3: Implement.** NVS flag and use come in Task 2.
- [ ] **Step 4: Run the PC tests.** Expected: all pass.
- [ ] **Step 5: Commit** "Add the Wi-Fi upstream rules to the router".

### Task 2: Station module and router

**Files:** create `main/wifi_host.c/.h`, `main/wifi_sta.c/.h`; modify `main/wifi_ap.c`, `main/router.c/.h`, `main/eth_port.c`, `main/console.c`, `main/CMakeLists.txt`, `components/ui_view/include/ui_model.h`.

**Produces:**

```c
/* wifi_host.h: moved out of wifi_ap_init, unchanged */
esp_err_t wifi_host_start(void);   /* esp_hosted_init + connect_to_slave */

/* wifi_sta.h. Router task only, except as noted. */
esp_err_t wifi_sta_init(esp_netif_t **netif);      /* module up, station mode, started */
esp_err_t wifi_sta_scan(router_net_t *out, unsigned max, unsigned *count); /* blocks; one entry per name, strongest first, unnamed left out */
esp_err_t wifi_sta_connect(const char *ssid, const char *password); /* "" for open; disconnects first */
void      wifi_sta_disconnect(void);
router_join_fail_t wifi_sta_take_failure(void);    /* since the last call; set by the event task */
esp_err_t wifi_sta_signal(int8_t *rssi);

/* router.h: callable from any task; queued for the router task */
void router_wifi_change(void);
void router_wifi_join(const char *ssid, const char *password);  /* NULL password: use the saved one */
void router_wifi_forget(const char *ssid);
void router_wifi_up(const char *ssid);

/* ui_router_t gains (no passwords): */
router_wifi_state_t wifi_state;
char joined_ssid[ROUTER_NET_SSID];             /* joined, joining or last failed */
int8_t rssi;
uint8_t net_count, saved_count;
router_net_t nets[ROUTER_SEEN_MAX];
char saved[ROUTER_SAVED_MAX][ROUTER_NET_SSID]; /* filled in router mode */
```

Points that are decided:
- Station netif: `esp_netif_new` / `esp_netif_attach_wifi_station` / `esp_wifi_set_default_wifi_sta_handlers`, unregistering the `esp_wifi_stop` shutdown handler as the access point does. It is the default netif.
- Disconnect reasons: `AUTH_FAIL`, `AUTH_EXPIRE`, `4WAY_HANDSHAKE_TIMEOUT`, `HANDSHAKE_TIMEOUT`, `MIC_FAILURE` are `ROUTER_FAIL_PASSWORD`; `NO_AP_FOUND*` is `ROUTER_FAIL_NOT_FOUND`; our own disconnect is nothing.
- Security from the scan: open is open; personal WPA/WPA2/WPA3 modes need a password; enterprise, OWE and WEP are unsupported.
- With `up_wifi`, the port netif is not used: `esp_netif_dhcpc_stop` on it in `router_init`, and `netif_transmit` in `eth_port.c` drops its frames. The served netif is made as in stage 1. `s_upstream` becomes the station netif once the module is up; until then the router step sees no upstream address.
- Traffic: `from_upstream` counts bytes sent by the served netif, `to_upstream` unicast bytes received from it. Clients use `count_clients()`.
- The DHCP check, link rules, subnet choice and `track_dns` are stage 1's. Joining a different network stops serving and zeroes the serve state.
- Module lost or bring-up failed: as in stage 2 (`s_wifi_down`, `ROUTER_NO_WIFI`).
- NVS: `r_upwifi` (u8, absent means 0); saved list as blob `r_nets`, wrong size or `router_saved_clean` gives empty.
- Console: `router start <served|none> wifi`, `router scan` (change network and print the list), `router join <name> [password]`, `router saved`, `router forget <name>`; `status` shows the Wi-Fi state, name, signal. `router scan|join` answer "Not in router mode." in the tester.

- [ ] **Step 1: Implement** the interfaces above.
- [ ] **Step 2: Build** (`idf.py build`). Expected: no warnings from our code. **Run the PC tests.** Expected: all pass.
- [ ] **Step 3: Commit** "Join a Wi-Fi network and route the cable to it".
- [ ] **Step 4 (controller, on the board):** flash; `router start none wifi`; `router scan` lists networks; the Wi-Fi access point of stage 2 (`router start wifi none`) still runs; `router stop` returns to the tester. Then ask the user to type `router join <name> <password>` in the Terminal panel; expect `status` joined with an upstream address. Do not build the screens before the scan and join work.

### Task 3: Screens

**Files:** modify `components/ui_view/src/ui_view.cpp`, its header, `main/app_main.cpp`; test `host_test/render_screens.cpp`.

**Consumes:** `ui_router_t` fields and `router_wifi_*` from Task 2.
**Produces:** `ui::Action::RouterWifiChange, RouterWifiJoin, RouterWifiForget, RouterWifiUp`; `ui::State` gains `char wifi_ssid[33], wifi_password[64]`, `bool wifi_use_saved`; tabs `RouterNets`, `RouterKeys`, `RouterSaved`. `app_main`'s `Command` carries the two strings.

Screens (spec, "Screens"):
- **Setup:** rows `Serve on` and `Upstream`, each `[Cable VLAN] [Wi-Fi]`; choosing Wi-Fi on one side sets the other to the cable. With Wi-Fi upstream: the served VLAN row and `Network  asked after start`. No password row then.
- **Running, Wi-Fi upstream, joined:** state headline, served VLAN and address, Wi-Fi name and `router_signal`, upstream address, clients, both rates, `Change network` and `Stop router`.
- **List** (shown when the state is `PICK`, `SEARCHING`, or after Change network): 5 networks a page with signal and `lock`/`saved`; unsupported ones grey and not tappable; `Saved`, `Rescan`, `More`, `Stop router`. Bytes the font cannot draw show as `?`.
- **Keyboard:** 10 keys across; lower case, upper case and `123` symbol pages (all printable ASCII is reachable), `space`, delete, `Back`, `Join` (grey under 8 characters). Text shown as typed, up to 63. Appears for a new password network and, with the text kept, when the state becomes `WRONG_PASSWORD` or `NOT_FOUND`, under that reason.
- **Saved:** one row per network with `Up` and `Forget`, and `Back`.

- [ ] **Step 1: Write the failing tests** in `render_screens.cpp`: taps for both choice rows (never both Wi-Fi); picking an open or saved network returns `RouterWifiJoin` without the keyboard; picking a new one opens `RouterKeys`; `Join` returns nothing at 7 characters and `RouterWifiJoin` with the typed text at 8; every printable ASCII character can be typed; `WRONG_PASSWORD` shows the keyboard with the text kept; `Up`/`Forget` return their action with the right name; an unsupported network ignores taps. Save PNGs of each screen, one with a 32-byte UTF-8 name.
- [ ] **Step 2: Run the PC tests.** Expected: fail.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run the PC tests and `idf.py build`.** Expected: all pass, no warnings. The controller looks at the PNGs for clipped text.
- [ ] **Step 5: Commit** "Add the Wi-Fi upstream screens".

### Task 4: Board tests and README

**Files:** modify `README.md`, the spec status line.

- [ ] **Step 1 (controller and user):** flash. With the user: join from the screen; a wired device gets an address and reaches the internet; iPhone or Android hotspot; two saved networks and falling back; wrong password; Wi-Fi off and on; cable replug; Forget; Stop. Check `status` and the log after each.
- [ ] **Step 2:** README Router section: Wi-Fi upstream, saved networks, hotspot settings, unencrypted passwords, what was and was not tested.
- [ ] **Step 3: Commit** "Document the Wi-Fi upstream".
