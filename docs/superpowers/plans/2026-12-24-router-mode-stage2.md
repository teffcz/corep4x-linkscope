# Router mode stage 2 (Wi-Fi access point) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Router mode can serve its own Wi-Fi network and NAT it to a VLAN, or untagged, on the cable.

**Architecture:** The served side becomes either the existing VLAN netif or a Wi-Fi AP netif on the Stamp-AddOn C6 (`esp_hosted` + `esp_wifi_remote`). Rules that need no hardware stay in `components/router_core`; the module is wrapped in `main/wifi_ap.c`; `main/router.c` drives whichever side is configured.

**Tech Stack:** ESP-IDF 6.0.3, `esp_hosted` 3.1.0, `esp_wifi_remote` 1.6.5, lwIP NAPT, M5GFX.

**Spec:** `docs/superpowers/specs/2026-12-24-router-mode-design.md`, section "Stage 2 details"

## Global Constraints

- SDIO slot 1, 4 bit: CLK 43, CMD 44, D0 45, D1 46, D2 47, D3 48, reset 42.
- `espressif/esp_hosted: "==3.1.0"`, `espressif/esp_wifi_remote: "==1.6.5"`.
- `CONFIG_ESP_HOSTED_AUTO_CALL_INIT_BEFORE_APP_MAIN=n`: nothing talks to the module unless Wi-Fi is being served.
- GPIO 42 is driven low (module in reset) in tester mode and in VLAN router mode.
- SSID `LinkScope-XXXX` (uppercase hex of MAC bytes 4 and 5). Password of 8 characters from `abcdefghjkmnpqrstuvwxyz23456789`. Channel 6, `WIFI_AUTH_WPA2_WPA3_PSK` with protected management frames capable but not required, 8 stations.
- Settings saved by stage 1 still load, as a VLAN served side.
- Build with no warnings; `-Werror=frame-larger-than=1024` holds. All PC tests pass.
- The repository is public: no real network names, addresses outside 192.168.50.x/.60.x, device MACs or home paths.
- Never write to the Wi-Fi module's firmware.

Build: `. ~/esp/esp-idf-v6.0.3/export.sh && idf.py build`
PC tests: `cmake -S host_test -B host_test/build -G Ninja && cmake --build host_test/build -j4 && ctest --test-dir host_test/build -j5`

## Review Focus

- Module absent or silent: the screen keeps updating, Stop router works, and the board does not restart in a loop (including any restart `esp_hosted` itself does on a lost module).
- Tester mode with the new components built in: no SDIO traffic, the network is not broadcast, Ethernet tools behave as before.
- Leaving Wi-Fi router mode by Stop, crash or reset button: the network disappears.
- Cable pulled and put back, or moved to a network that uses 192.168.50.x: devices keep or regain internet without a restart of LinkScope.
- A stored password that is missing, too short or damaged: a new valid one is made, never an open network.

---

### Task 1: Wi-Fi rules in `router_core`

**Files:**
- Modify: `components/router_core/include/router_core.h`, `src/router_config.c`, `src/router_frames.c`, `src/router_serve.c`
- Test: `host_test/test_router.c`

**Interfaces — Produces:**
```c
typedef struct { uint16_t served; uint16_t upstream; bool wifi; } router_config_t; /* wifi: served is ignored */
#define ROUTER_SSID_SIZE 15
#define ROUTER_PASSWORD_SIZE 9
#define ROUTER_QR_SIZE 64
void router_ssid(const uint8_t mac[6], char out[ROUTER_SSID_SIZE]);
void router_password_make(const uint8_t random[8], char out[ROUTER_PASSWORD_SIZE]);
bool router_password_ok(const char *password);      /* exactly the generated form */
void router_wifi_qr(const char *ssid, const char *password, char out[ROUTER_QR_SIZE]);
/* router_inputs_t gains: bool own_network;   router_state_t gains, at the end: ROUTER_NO_WIFI */
#define ROUTER_RETRY_MS 5000
void router_serve_failed(router_serve_t *s, uint32_t now_ms); /* serving could not start: wait ROUTER_RETRY_MS */
```

- [ ] **Step 1: Write failing tests** in the style of `test_router.c`:
  - config: `{0,0,true}` and `{7,0,true}` allowed; `{0,0,false}` refused; `{0,4095,true}` refused.
  - `router_sort` with `{0,0,true}`: untagged frame is `ROUTER_SIDE_UPSTREAM`; with `{0,20,true}`: VLAN 20 is upstream, untagged and VLAN 10 are `ROUTER_SIDE_NONE`. `ROUTER_SIDE_SERVED` never comes out when `wifi`.
  - `router_ssid({1,2,3,4,0x1a,0x2b})` is `LinkScope-1A2B`.
  - `router_password_make` of 8 zero bytes is `aaaaaaaa`; any output passes `router_password_ok`; `""`, `aaaaaaa`, `aaaaaaa0`, `aaaaaaaaa` fail.
  - QR: `WIFI:T:WPA;S:LinkScope-1A2B;P:aaaaaaaa;;`
  - serve, `own_network`: with link and upstream address the first step returns `ROUTER_START_SERVING` (no probe); link lost while serving returns `ROUTER_DO_NOTHING` and stays `ROUTER_SERVING`; upstream moving onto 192.168.50.x returns `ROUTER_STOP_SERVING`, then `ROUTER_START_SERVING` with subnet 60; before serving, no link gives `ROUTER_NO_LINK`.
  - after `router_serve_failed(&s, t)`: `ROUTER_DO_NOTHING` until `t + ROUTER_RETRY_MS`, then serving is attempted again; also across a `uint32_t` wrap.
- [ ] **Step 2: Run the PC tests; the new ones fail.**
- [ ] **Step 3: Implement.** The VLAN side of `router_serve_step` keeps its behaviour.
- [ ] **Step 4: PC tests pass.**
- [ ] **Step 5: Commit** `Add the Wi-Fi served side to the router rules`.

### Task 2: Screens

**Files:**
- Modify: `components/ui_view/include/ui_model.h`, `ui_view.hpp` (where `State`, `Action`, `Tab` are), `src/ui_view.cpp`
- Test: `host_test/render_screens.cpp`

**Interfaces — Consumes:** Task 1. **Produces:** `ui_router_t` gains `char ssid[ROUTER_SSID_SIZE], password[ROUTER_PASSWORD_SIZE];` `ui::Action::RouterNewPassword`; `ui::State::router.wifi` carries the choice.

- [ ] **Step 1: Failing tap tests:** the setup has `Cable VLAN` and `Wi-Fi` choices; with Wi-Fi chosen, `Start router` is enabled with upstream untagged, the served row opens no keypad, and `New password` returns `Action::RouterNewPassword`; with Cable VLAN the existing checks still hold. On the running screen with `config.wifi`, `QR` shows the code and any tap returns; `Stop router` still returns `Action::RouterStop`. Without `wifi` there is no `QR` button.
- [ ] **Step 2: Implement** the layout in the spec's sketch. QR: `g.qrcode(text, x, y, width)` with `router_wifi_qr`, dark modules on a white field with a margin. Running headline: state `ROUTER_SERVING` with empty `upstream_ip` reads `Wi-Fi up, no upstream` in the warning colour; `ROUTER_NO_WIFI` reads `Wi-Fi module not answering`.
- [ ] **Step 3: Render the new screens** to PNG (`render_screens`) and look: nothing clipped, the longest password and name fit.
- [ ] **Step 4: PC tests pass. Commit** `Add the Wi-Fi router screens`.

### Task 3: Components, settings, console

**Files:**
- Modify: `main/idf_component.yml`, `main/CMakeLists.txt`, `sdkconfig.defaults`, `main/router.c`, `router.h`, `console.c`, `app_main.cpp`

**Interfaces — Consumes:** Tasks 1, 2. **Produces:** `void router_new_password(void);` `void router_module_off(void);` (GPIO 42 low); `router_snapshot` fills `ssid` and `password`; NVS keys `r_wifi` (u8, absent = 0) and `r_pass` (string).

- [ ] **Step 1: Add the dependencies and settings.** `sdkconfig.defaults` needs `CONFIG_ESP_HOSTED_CP_TARGET_ESP32C6=y`, `CONFIG_ESP_HOSTED_P4_DEV_BOARD_NONE=y`, `CONFIG_ESP_HOSTED_HOST_TRANSPORT_BUS_SDIO=y`, `CONFIG_ESP_HOSTED_SDIO_SLOT_1=y`, the `CONFIG_ESP_HOSTED_HOST_SDIO_PIN_{CLK,CMD,D0,D1,D2,D3}` and `CONFIG_ESP_HOSTED_HOST_RESET_GPIO` values above, and auto-init off. Move the old `sdkconfig` aside (do not delete it) so the defaults apply, and compare the two: report every change beyond these. Follow the repo's existing choice for `dependencies.lock`.
- [ ] **Step 2: Settings.** Load and save `wifi`; make the password on first need and whenever `router_password_ok` rejects the stored one. Random bytes need an entropy source: read ESP-IDF's RNG notes for ESP32-P4 (no radio) and use `bootloader_random_enable/disable` around `esp_fill_random` if they call for it. Say in the report what you found.
- [ ] **Step 3: Module reset.** `router_module_off()` at boot unless this boot serves Wi-Fi, and in `router_start_mode`/`router_stop_mode` before restarting.
- [ ] **Step 4: Console and action:** `router start wifi <upstream|none>`, `router password [new]` (refused while the router runs), `status` shows the network name and `served    Wi-Fi`. `RouterNewPassword` goes through the actions task.
- [ ] **Step 5: Build with no warnings, PC tests pass, commit** `Add the Wi-Fi components and settings`.

### Task 4: Serve over Wi-Fi

**Files:**
- Create: `main/wifi_ap.c`, `main/wifi_ap.h`
- Modify: `main/router.c`, `main/CMakeLists.txt`

**Interfaces — Produces:**
```c
esp_err_t wifi_ap_init(const char *ssid, const char *password, esp_netif_t **netif); /* blocks; no network yet */
esp_err_t wifi_ap_start(void);   /* returns once the netif is up, or times out after 5 s */
void wifi_ap_stop(void);
unsigned wifi_ap_clients(void);  /* joined stations */
```

- [ ] **Step 1: `wifi_ap.c`:** `esp_hosted_init`, `esp_hosted_connect_to_slave`, `esp_netif_create_default_wifi_ap`, `esp_wifi_init`, AP mode, config. Every failure returns an error; none aborts.
- [ ] **Step 2: Router.** With `wifi`, the router task (not `app_main`) calls `wifi_ap_init`; failure gives `ROUTER_NO_WIFI` and the task carries on. No VLAN netif, no probe. `serve_start`: stop the DHCP server, set address, DNS and DNS offer as for the VLAN side, `wifi_ap_start`, then start the DHCP server explicitly and enable NAPT (starting the netif leaves a stopped server stopped, see the comment on `serve_start`). `serve_stop`: `wifi_ap_stop`. Upstream stays the default netif. Failure calls `router_serve_failed`.
- [ ] **Step 3: Status:** clients from `wifi_ap_clients`; traffic from unicast frames for us received on the upstream side, and frames the upstream netif sends (a counter in `eth_port.c`'s output path).
- [ ] **Step 4: Find out what `esp_hosted` does if the module stops answering** (its options for restarting the host) and set it so the board does not restart. Report the option names.
- [ ] **Step 5: Build with no warnings, PC tests pass, commit** `Serve the router's Wi-Fi network`.

### Task 5: Board test and documentation (controller and user)

**Files:** `README.md`, the spec's status line.

- [ ] **Step 1: Console checks.** Flash. `router start wifi none` → `Running`; this computer sees the network with WPA2/WPA3. `router stop` → the network is gone. Restart into Wi-Fi mode, then reset from the computer → tester, network gone. Tester `status` and a short `load`-free check as before.
- [ ] **Step 2: With the user's phone:** join by QR and by typing; note whether the phone connected with WPA3; address 192.168.50.x; a web page loads; client count and rates move; speed test measured; cable out and in again; New password makes the old one fail.
- [ ] **Step 3: README** Router section: Wi-Fi served side, password, QR, module firmware (tested with 3.1.0; how to get there is Espressif's OTA example, not part of LinkScope), limits, and what stayed untested. Spec status.
- [ ] **Step 4: Commit** `Document the Wi-Fi router`.
