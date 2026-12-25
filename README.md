# LinkScope

A pocket Ethernet tester for the [M5Stack CoreP4X](https://docs.m5stack.com/en/core/CoreP4X). Plug a network cable into it and it tells you, on its touch screen, whether the link is good and what is on the other end.

![Home screen, control centre, Traffic, Cable check, Test tools and Router screens](docs/screens.png)

*Screens drawn on a PC with made-up data.*

## What it does

- **Is the cable good?** Link speed and duplex, receive errors while you wiggle the plugs, a ping test for the sending direction, and a self-test of the device.
- **What am I plugged into?** Switch name, port and VLAN (LLDP and CDP), your IP address and gateway.
- **What is on this port?** Hosts, VLANs, broadcasts and a DHCP server, by listening only.
- **Can the network take it?** Send load or hand-built packets at a chosen rate.
- **Need a small router?** Hand out addresses on Wi-Fi or a VLAN and share an uplink.

It is a troubleshooting aid, not a certified cable tester: see [What it can't tell you](#what-it-cant-tell-you). Send load and custom packets only on networks you are allowed to test.

## What you need

| | |
|---|---|
| [M5Stack CoreP4X](https://docs.m5stack.com/en/core/CoreP4X) | Has the screen and the Ethernet port (10/100). Developed on ESP32-P4 rev v3.2 |
| USB-C cable | Power, flashing and the console, on the board's debug port |
| [Stamp-AddOn C6 For P4](https://docs.m5stack.com/en/stamp/Stamp-AddOn_C6_For_P4) | Optional. Only for the Wi-Fi functions of the router |
| [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/stable/esp32p4/get-started/index.html) 6.0 or later | To build it; developed with 6.0.3 |

## Install

There are no ready-made binaries; you build it yourself. In a shell where ESP-IDF is set up:

```bash
git clone https://github.com/teffcz/corep4x-linkscope.git
```

```bash
cd corep4x-linkscope
```

```bash
idf.py build
```

The first build needs an internet connection, to download the display and Wi-Fi libraries.

**This replaces the firmware the board came with.** To be able to go back, save a copy of the whole flash first (replace `PORT` with your serial port, such as `/dev/cu.usbmodem1101`, `/dev/ttyACM0` or `COM3`):

```bash
esptool --chip esp32p4 -p PORT read-flash 0 0x1000000 corep4x-factory.bin
```

Then flash:

```bash
idf.py -p PORT flash
```

If it cannot connect, hold the power button until the green LED flashes (download mode) and try again. To restore the saved copy later: `esptool --chip esp32p4 -p PORT write-flash 0 corep4x-factory.bin`.

## Using it

Plug in the network cable. The bar at the top shows link speed, VLAN and address. Home has seven tiles, each with a line of live status; inside a screen, **Back** and **Home** are at the top.

| Tile | Use it to |
|---|---|
| Cable check | Wiggle each plug and watch for symbol errors. Log scale; red marks along the top are CRC errors. **Advanced** fixes the wire pairs and checks this device with a loopback test |
| Network | Get a diagnosis, plus speed, duplex, wire pairs, address and recent errors. **Speed and VLAN** limits the speed offered and chooses the VLAN this device sends in (kept over a restart) |
| Neighbours | See the switch name, port and VLAN from LLDP, any switch behind it from CDP, and our IP address |
| Test tools | **Check** pings the gateway to check the pair we send on: Quick takes 10 seconds, Continuous runs until stopped, for faults that come and go. **Load** and **Custom** are below |
| Traffic | See what is heard on the port: hosts from ARP with their gateway and DHCP marks, VLANs, broadcast, multicast and ARP rates, DHCP requests, the biggest broadcast senders, and addresses asked for by ARP but not heard. Three tabs: Hosts, VLANs and Traffic. Listens only |
| Router | Set up and start a router, or see the one that is running. See [Router](#router) |
| Log | See when the link dropped or pings went unanswered |

**Load** sends traffic to the gateway, one device, a multicast group or everyone, at 1% to 100% of link speed, and shows what was achieved. 64-byte frames top out near 20 Mbit/s. **Custom** sends a packet you set field by field: address, VLAN, type, size, rate, count and fill. The console command `send` also takes exact bytes.

**Control centre:** tap the top of the screen or swipe down from it. It holds the router (tap twice to stop it), the Wi-Fi network, VLAN, speed, continuous ping, screen off (any touch wakes) and brightness, which is remembered. Tap below it or swipe up to close it.

### Reading the Traffic screens

LinkScope sees only what the switch sends its port: broadcasts, multicasts and traffic for itself. It stores no frames, and everything is cleared when the link drops or the VLAN changes.

- A quiet host may not appear for minutes.
- Answers to ARP and DHCP usually go only to whoever asked, so **Asked for, not heard** is a hint, not proof that the address is unused, and unanswered DHCP requests cannot be detected.
- Up to 32 hosts are kept. With more, one that was pushed out of the list can show up under **Asked for, not heard**.
- VLANs are listed only from tagged frames, so an ordinary access port shows none.

## Console

The USB-C debug port is also a serial console, at any baud rate. Open it with `idf.py -p PORT monitor` (leave with Ctrl+]) and type `help`.

| Command | Does |
|---|---|
| `status` | Diagnosis, link state, neighbours and error counts |
| `port` | The Traffic screens as text |
| `log` | Link drops and unanswered pings, newest first |
| `speed auto\|100\|10` | Limit the speed offered |
| `pairs auto\|mdi\|mdix` | Fix the wire pairs |
| `vlan 1-4094\|none` | Send everything tagged with this VLAN; kept over a restart |
| `loopback` | Test the device without the cable (drops the link) |
| `sendtest quick\|continuous` | Ping the gateway to check the sending direction |
| `load`, `send` | Load and custom packets; run without arguments for usage |
| `stop` | Stop whatever is sending |
| `router` | Router mode, see below |
| `reset` | Clear error counts and history |
| `reg` | Read or write PHY registers |

## Router

Router mode turns LinkScope into a small router for a short job, such as a bench network or borrowing an uplink. It hands out addresses on the served side and sends that traffic through NAT to the upstream side. The served side is its own Wi-Fi network or a VLAN on the cable; the upstream side is a VLAN on the cable or an existing Wi-Fi network. Wi-Fi is on one side only.

To start it, tap the **Router** tile, choose **Cable VLAN** or **Wi-Fi** for **Serve on** and **Upstream**, and tap **Start router**. With the cable on both sides, the two VLANs must differ. With Wi-Fi upstream the served side is untagged unless you choose a VLAN. The upstream side starts at the VLAN set under **Network**. LinkScope restarts into router mode. To go back, tap **Stop router** on the Router screen. From the console:

```
router start wifi <upstream|none>
router start <served|none> <upstream|none>
router start <served|none> wifi
router scan
router join <name> [password]
router saved
router forget <name>
router password [new]
router stop
```

For example, `router start wifi none` serves Wi-Fi and uses the untagged cable as the upstream, and `router start 10 20` serves VLAN 10 and uses VLAN 20.

**Restarts:** a software restart stays in router mode. A power cut, a crash or a reset from the computer starts LinkScope as the tester, so it never starts handing out addresses by accident. The settings are kept.

**While it runs:**

- Clients get addresses from 192.168.50.0/24, with LinkScope at 192.168.50.1. If the upstream network already uses 192.168.50.x, it uses 192.168.60.x instead. Up to 32 clients.
- Clients get the upstream network's DNS server, if it has one.
- Before it serves, LinkScope asks the served side for an address itself for 5 seconds. If another DHCP server answers, LinkScope does not serve and shows that server's address.
- It serves only after the upstream side has an address. If the link drops, serving stops and the check runs again when the link returns.
- Test tools, loopback, speed, wire pairs and VLAN are not available. Network, Cable check, Neighbours, Traffic and Log still work.

**Not a firewall.** NAT hides the served devices from the upstream network, but nothing filters traffic. Served devices can reach everything on the upstream network.

**Wi-Fi:**

- Needs the [Stamp-AddOn C6 For P4](https://docs.m5stack.com/en/stamp/Stamp-AddOn_C6_For_P4) module, which is not included with the CoreP4X. Upstream can then be any ordinary switch port.
- The network is `LinkScope-XXXX` (from the board's address), WPA2/WPA3, 2.4 GHz channel 6, up to 8 devices.
- The password is 8 random characters, made once and kept. **New** on the setup screen makes another. It is short because the network is meant to be temporary.
- While it runs, the screen shows the password and a QR code to join with. Tap the code to enlarge it.
- The network appears once the upstream side has an address. If the cable is unplugged, the network stays up without internet.
- Clients is the number of joined devices. Traffic is counted on the cable side, so it includes LinkScope's own.
- Whenever Wi-Fi is not being served, the module is powered off.

**Wi-Fi as the upstream:**

- After **Start router**, LinkScope joins the highest saved network in range. If there is none, pick one from the list and type its password.
- Up to 5 networks are saved, each after a successful join. Their order is the preference; **Saved** moves one up or forgets it.
- **Saved passwords are not encrypted** on the device, and a forgotten one can stay in flash until that part is erased.
- Open, WPA2 and WPA3 password networks, 2.4 GHz only. No company logins, hidden networks or WPA-only networks.
- If the network is lost, LinkScope keeps trying, then tries the other saved ones. Wired devices keep their addresses. After a change of network the link drops briefly so that they renew.
- Names with characters outside plain English letters show as `?`, but join correctly.
- Phone hotspots: use 2.4 GHz (iPhone 12 and later: **Maximize Compatibility**; Android: the hotspot band setting). Keep the iPhone's **Personal Hotspot** screen open while first joining.
- The console command shows the password as you type it.

**Wi-Fi module firmware:** LinkScope is built with `esp_hosted` 3.1.0 and was tried with the same version on the module. The module we had shipped with 2.12.1, which the library warns about. Updating it is not part of LinkScope; Espressif's `coprocessor_ota` example in [esp-hosted-mcu](https://github.com/espressif/esp-hosted-mcu) does it over the board's own wiring (we had to send it in 1024-byte pieces). A failed update can leave the module unusable.

**Switch setup for the Cable VLAN served side:**

- The switch port LinkScope is plugged into carries both VLANs, with at least one of them tagged.
- Served devices sit on other switch ports in the served VLAN.
- The upstream network needs a DHCP server, which LinkScope uses to get its own address.

**Limits:**

- After the router stops and starts serving again (for example after a link drop), it has forgotten which client holds which address. Two devices can briefly get the same address, until one renews or reconnects.
- A change of upstream DNS from or to "none" applies only when serving restarts. Other DNS changes apply at once.
- Fragmented packets and some ICMP error messages are not translated.
- Protocols other than TCP, UDP and ICMP echo are not translated.

## What it can't tell you

- **Cable length or distance to a break.** The IP101GRI documents no cable-reflection (TDR) test.
- **Anything about pins 4-5 and 7-8.** 10/100 Ethernet doesn't use them, so a cable can pass here and fail at gigabit.
- **Errors in what we send, directly.** The counters cover the receive pair only. The ping check judges the other direction from lost pings, so a busy gateway can affect it. The switch's error counters are more certain.
- **Whether a CDP-only device is directly connected.** Some switches pass CDP along, so it can come from further away. LLDP comes from the device at the other end of the cable.
- **Cable quality at 10M.** Symbol errors only mean something at 100M.

## Troubleshooting

| You see | Try |
|---|---|
| "no link" | Another cable or switch port. Check that the port is enabled |
| "no address" | Wait: some switches hold a newly connected port for a minute. Check for a DHCP server, and that the VLAN setting fits the port |
| No switch name under Neighbours | Wait a minute: announcements come every 30 to 60 seconds. Unmanaged switches never send them |
| "PHY not responding" | Restart the device. If it stays, run the loopback test; the board may be faulty |
| Cannot flash | Check the cable carries data, then use download mode as above |

To check a new device: run the loopback test (**Cable check > Advanced**) with no cable plugged in, which should pass; then, on a good 100M link, run `status` twice. Frames should rise and errors should stay at 0.

## How well it has been tested

**Tried on a real CoreP4X** with a good 100M link: diagnosis, neighbours, ping, load and custom packets, the VLAN setting, loopback, the Traffic data through the console, a phone joining the router's Wi-Fi, and joining an existing Wi-Fi network as upstream.

**Not tested yet:**

- the error and ping loss limits on a faulty cable. `SYM_BAD_PER_S` and `CRC_BAD_PER_MILLE` in `link_monitor.h`, and `PING_SUSPECT_LOST` and `PING_SUSPECT_RATIO` in `ping_check.h`, are starting guesses
- tagged VLANs against a real trunk port, including the VLANs page
- by touch: the control centre, swipes, brightness, screen off and the Traffic screens
- with Wi-Fi upstream: a wired device on the served side, a phone hotspot, saved-network fallback and cable replug. Tried: scan, wrong password, joining a saved network, and the refusal to serve a cable that already has a DHCP server
- speed, and the client count and traffic figures with a real client
- unplugging the cable while devices are joined, and **New** password
- which of WPA2 or WPA3 a device ends up using
- a Wi-Fi module that stops answering
- the Cable VLAN served side with a client device, and its check for another DHCP server

Reports from other hardware and networks are welcome as GitHub issues.

## For developers

| Path | Contents |
|---|---|
| `components/ip101_diag` | PHY driver with diagnostics |
| `components/link_analysis` | Error rates, diagnosis, LLDP and CDP parsing. No ESP-IDF dependencies |
| `components/packet_gen` | Ping, load and custom frames, pacing, loss tracking and the send verdict. No ESP-IDF dependencies |
| `components/router_core` | Router settings and checks, address choice, DHCP offer recognition and VLAN sorting. No ESP-IDF dependencies |
| `components/ui_view` | Screen drawing and touch areas |
| `main` | Ethernet setup, packet sender, router, UI loop and console |
| `host_test` | PC tests and screen rendering |

Two things to know before changing the code:

- **Start the display before Ethernet.** M5GFX's start-up switches on the power rail that feeds the PHY (`PYB_L3B_EN`, I/O expander pin 12).
- **Access the PHY only through `ip101_diag`.** IP101 registers 16-31 are paged, and link polling changes the page in the background. Using `ETH_CMD_READ_PHY_REG` directly can read the wrong register.

### PC tests

The logic and the screens also build on a computer. Run `idf.py build` once first, because it downloads the libraries. You need CMake and SDL2 (`libsdl2-dev` on Ubuntu, `brew install sdl2` on macOS).

```bash
cmake -S host_test -B host_test/build && cmake --build host_test/build -j && ctest --test-dir host_test/build
```

The rendered screens are saved in `host_test/build`.

## License

[MIT](LICENSE). ESP-IDF and the downloaded libraries have their own licenses.
