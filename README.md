# LinkScope

A handheld Ethernet link and cable checker for the [M5Stack CoreP4X](https://docs.m5stack.com/en/core/CoreP4X), written in plain ESP-IDF. It can also run as a small router.

![Home, control centre, Network, Cable check, Test tools and Router screens](docs/screens.png)

*Screens drawn on a PC by `host_test` with made-up data.*

**Status:** works on a CoreP4X (ESP32-P4 rev v3.2) with a good 100M link. The error and ping loss limits have not been tried on a faulty cable yet. See [First run](#first-run). Router mode has been tried with one phone over Wi-Fi; much of it is still untested. See [Router](#router). The home screen and control centre have not been tried by hand yet. The Traffic screens have only been checked from the console and as pictures on a PC.

## Build and flash

Needs ESP-IDF 6.0 or later; developed with 6.0.3.

```bash
idf.py build
```

Hold the power button until the green LED flashes to enter download mode, then:

```bash
idf.py flash monitor
```

## Screens

Home has seven tiles, each with a line of live status. Inside a screen, **Back** and **Home** are at the top. The bar above them shows link speed, VLAN, address, and whether the router or a test is running.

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

**Traffic** counts only what the switch sends this port: broadcasts, multicasts and traffic for LinkScope. It stores no frames and sends nothing. Everything is cleared when the link drops and when the VLAN changes.

**Limits:**

- A switch delivers only broadcasts, multicasts and traffic for LinkScope. A quiet host may not appear for minutes.
- Answers to ARP and DHCP usually go only to whoever asked, so "asked for, not heard" is a hint, not proof that the address is unused, and unanswered DHCP requests cannot be detected.
- Hosts are kept for up to 32. With more than 32 hosts, one that was pushed out of the list can show up under "asked for, not heard".

The USB-C debug port has a console with the same functions and raw PHY register access. Type `help`. The `port` command prints the Traffic screens as text.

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
- Test tools, loopback, speed, wire pairs and VLAN are not available. Network, Cable check, Neighbours and Log still work.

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

**Status.** Tried on the board: a phone joined the Wi-Fi network and it worked, with the upstream untagged.

Not tested yet:

- the home screen, control centre, swipes, brightness and screen off on the device: they have only been drawn and tapped on a PC
- with Wi-Fi upstream: a wired device on the served side, a phone hotspot, saved-network fallback and cable replug. Tried: scan, wrong password, joining a saved network, and the refusal to serve a cable that already has a DHCP server
- speed, and the client count and traffic figures with a real client
- unplugging the cable while devices are joined, and **New** password
- which of WPA2 or WPA3 a device ends up using
- a Wi-Fi module that stops answering
- the Cable VLAN served side with a client device, and its check for another DHCP server

## What it can't tell you

- **Cable length or distance to a break.** The IP101GRI documents no cable-reflection (TDR) test.
- **Anything about pins 4-5 and 7-8.** 10/100 Ethernet doesn't use them, so a cable can pass here and fail at gigabit.
- **Errors in what we send, directly.** The counters cover the receive pair only. Send judges the other direction from lost pings, so a busy gateway can affect it. The switch's error counters are more certain.
- **Whether a CDP-only device is directly connected.** Some switches pass CDP along, so it can come from further away. LLDP comes from the device at the other end of the cable.
- **Cable quality at 10M.** Symbol errors only mean something at 100M.

## First run

To check a new device:

1. **Power and PHY.** The Network screen should not say "PHY not responding".
2. **Loopback.** Run it from **Cable check > Advanced**. It should pass with no cable plugged in.
3. **Counters.** On a good 100M link, run `status` twice. Frames should rise and errors should stay at 0.

Still to do: `SYM_BAD_PER_S` and `CRC_BAD_PER_MILLE` in `link_monitor.h`, and `PING_SUSPECT_LOST` and `PING_SUSPECT_RATIO` in `ping_check.h`, are starting guesses. Adjust them using cables you know are good and bad.

## Layout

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

## PC tests

Run `idf.py build` once first, because it downloads M5GFX and the Wi-Fi components. On Ubuntu, also install `libsdl2-dev`.

```bash
cmake -S host_test -B host_test/build && cmake --build host_test/build -j && ctest --test-dir host_test/build
```

The rendered screens are saved in `host_test/build`.

## License

[MIT](LICENSE). ESP-IDF and M5GFX are downloaded separately and have their own licenses.
