# LinkScope

A handheld Ethernet link and cable checker for the [M5Stack CoreP4X](https://docs.m5stack.com/en/core/CoreP4X), written in plain ESP-IDF.

![Link, Cable, Peer, Test and Log screens](docs/screens.png)

*Screens drawn on a PC by `host_test` with made-up data.*

**Status:** works on a CoreP4X (ESP32-P4 rev v3.2) with a good 100M link. The error and ping loss limits have not been tried on a faulty cable yet. See [First run](#first-run).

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

| Tab | Use it to |
|---|---|
| Link | Get a diagnosis, plus speed, duplex, wire pairs and recent errors |
| Cable | Wiggle each plug and watch for symbol errors. Log scale; red marks along the top are CRC errors |
| Peer | See the switch name, port and VLAN from LLDP, any switch behind it from CDP, and our IP address |
| Test | Limit the speed offered, fix the wire pairs, choose the VLAN this device sends in (kept over a restart), check this device with a loopback test, or open Send |
| Test > Send | Ping the gateway to check the pair we send on. Quick takes 10 seconds; Continuous runs until stopped, for faults that come and go |
| Test > Send > Load | Send traffic to the gateway, one device, a multicast group or everyone, at 1% to 100% of link speed, and see what was achieved. 64-byte frames top out near 20 Mbit/s |
| Test > Send > Custom | Send a packet you set field by field: address, VLAN, type, size, rate, count and fill. The console command `send` also takes exact bytes |
| Log | See when the link dropped or pings went unanswered |

The USB-C debug port has a console with the same functions and raw PHY register access. Type `help`.

## What it can't tell you

- **Cable length or distance to a break.** The IP101GRI documents no cable-reflection (TDR) test.
- **Anything about pins 4-5 and 7-8.** 10/100 Ethernet doesn't use them, so a cable can pass here and fail at gigabit.
- **Errors in what we send, directly.** The counters cover the receive pair only. Send judges the other direction from lost pings, so a busy gateway can affect it. The switch's error counters are more certain.
- **Whether a CDP-only device is directly connected.** Some switches pass CDP along, so it can come from further away. LLDP comes from the device at the other end of the cable.
- **Cable quality at 10M.** Symbol errors only mean something at 100M.

## First run

To check a new device:

1. **Power and PHY.** The Link tab should not say "PHY not responding".
2. **Loopback.** Run it from the Test tab. It should pass with no cable plugged in.
3. **Counters.** On a good 100M link, run `status` twice. Frames should rise and errors should stay at 0.

Still to do: `SYM_BAD_PER_S` and `CRC_BAD_PER_MILLE` in `link_monitor.h`, and `PING_SUSPECT_LOST` and `PING_SUSPECT_RATIO` in `ping_check.h`, are starting guesses. Adjust them using cables you know are good and bad.

## Layout

| Path | Contents |
|---|---|
| `components/ip101_diag` | PHY driver with diagnostics |
| `components/link_analysis` | Error rates, diagnosis, LLDP and CDP parsing. No ESP-IDF dependencies |
| `components/packet_gen` | Ping, load and custom frames, pacing, loss tracking and the send verdict. No ESP-IDF dependencies |
| `components/ui_view` | Screen drawing and touch areas |
| `main` | Ethernet setup, packet sender, UI loop and console |
| `host_test` | PC tests and screen rendering |

Two things to know before changing the code:

- **Start the display before Ethernet.** M5GFX's start-up switches on the power rail that feeds the PHY (`PYB_L3B_EN`, I/O expander pin 12).
- **Access the PHY only through `ip101_diag`.** IP101 registers 16-31 are paged, and link polling changes the page in the background. Using `ETH_CMD_READ_PHY_REG` directly can read the wrong register.

## PC tests

Run `idf.py build` once first, because it downloads M5GFX. On Ubuntu, also install `libsdl2-dev`.

```bash
cmake -S host_test -B host_test/build && cmake --build host_test/build -j && ctest --test-dir host_test/build
```

The rendered screens are saved in `host_test/build`.

## License

[MIT](LICENSE). ESP-IDF and M5GFX are downloaded separately and have their own licenses.
