# LinkScope router mode: design

Status: stage 1 built 2026-12-24, not yet tested with a client (switch VLAN filtering problem). Stage 2 built 2026-12-24 and tried with one phone; see the README for what is untested. Stage 3 built 2026-12-24; no successful join tried yet.

## What it is for

LinkScope becomes a small router that you plug in when you need one. It hands out addresses on one side and sends that traffic, through NAT, to a normal network on the other side. First the two sides are two VLANs on the cable; later either side can be Wi-Fi.

The purpose beyond that was not stated. **My assumption:** temporary use, such as a bench network or borrowing an uplink, not a router left in place for months.

## Goals

- A device on the served side gets an address by itself and reaches the internet through LinkScope.
- Set up and started on the screen, without a computer.
- The screen shows whether it works: both addresses, number of clients, traffic each way.
- It never adds a second DHCP server to a network that already has one.
- The tester works as before when router mode is off.

## Not included

- **A firewall.** NAT hides the served side, but nothing filters. Served devices can reach everything on the upstream network.
- Port forwarding, IPv6, static leases, a web page, traffic shaping.
- Running the router and the send tools at the same time.
- Wi-Fi on both sides at once.

## Approaches considered

| Approach | For | Against |
|---|---|---|
| **Restart into router mode** (chosen) | One firmware. Test tools and router can't disturb each other | Switching takes a few seconds |
| Router switched on beside the tester | No restart | A load or loopback test cuts off clients; much more to get right |
| Separate router firmware | Simplest code | Needs a computer and cable to switch |

You chose the first.

## Stages

Each stage is usable by itself and is approved as done before the next.

| Stage | Served side (LinkScope is DHCP server and gateway) | Upstream side (LinkScope is a client) |
|---|---|---|
| 1 | A VLAN on the cable | Another VLAN on the cable |
| 2 | A VLAN, or LinkScope's own Wi-Fi network | A VLAN on the cable |
| 3 | A VLAN, or Wi-Fi network | A VLAN, or an existing Wi-Fi network |

In stages 2 and 3, Wi-Fi is on one side only.

## How you use it

**Test > Router** opens the setup:

```
Router
Served side                      VLAN 10 >
Upstream                        untagged >
Addresses handed out     192.168.50.x
[   Back   ]          [  Start router   ]
```

**Start router** restarts LinkScope as a router. The **Test** tab becomes **Router**:

```
Running
Served    VLAN 10               192.168.50.1
Upstream  untagged              192.168.1.23
Clients                                    3
From upstream                    12.4 Mbit/s
To upstream                       1.1 Mbit/s
[              Stop router                  ]
Link        Cable       Peer     Router      Log
```

**Stop router** restarts back into the tester.

- Link, Cable, Peer and Log work as usual. The speed, wire pair, loopback and send tools are not available.
- Console: `router start <served vlan|none> <upstream vlan|none>`, `router stop`; `status` shows the same as the screen.
- The settings are remembered. **The mode is not: after a power cut LinkScope starts as the tester** (my call), so plugging it in somewhere else never starts handing out addresses.

## Stage 1 rules

- Served and upstream must differ. Either one, not both, may be untagged. VLANs are 1 to 4094.
- Upstream starts as the VLAN already set under Test > VLAN. That setting is otherwise unused in router mode.
- The served address is 192.168.50.1/24. If the upstream network overlaps it, LinkScope uses 192.168.60.1/24 (my call: not a setting).
- Clients get the upstream network's DNS server.
- Up to 32 clients (my call).
- **Before serving, LinkScope asks the served side for an address itself.** If any DHCP server answers within 5 seconds, it does not serve, and says which address answered.
- Serving starts only after the upstream side has an address. If upstream is lost, clients keep their leases and traffic resumes when it returns.
- **After the link drops, serving stops and the check runs again**, because the cable may now be in a different port.
- The served VLAN has no default: **Start router** stays grey until one side is set so that the two differ.
- If the upstream address changes to one that overlaps the served subnet, LinkScope moves the served side to the other subnet; clients get new addresses when they next renew.
- The screen says why it is not serving: no link, no upstream address, checking, or another DHCP server.

## What the network must provide

- Stage 1: the switch port LinkScope is plugged into carries both VLANs, at least one tagged. Served devices sit on other switch ports in the served VLAN. Upstream needs a DHCP server.
- Stage 2: any ordinary port.

## How it's built

| Part | Job |
|---|---|
| `components/router_core` (new, no ESP-IDF dependencies) | Settings and their checks, served subnet choice, recognising a DHCP offer, sorting frames by VLAN. Tested on a PC |
| `main/router.c` (new) | Two network interfaces on the one Ethernet port, DHCP server on the served one, NAT, default route upstream |
| `main/eth_port.c` | In router mode, hands each frame to the right interface by its VLAN tag, and tags what each interface sends |
| `ui_view.cpp`, `console.c` | Setup and status screens, `router` command |

- ESP-IDF's `examples/network/vlan_support` already does NAT between VLAN interfaces and is the model. LinkScope keeps its own tagging code.
- Build settings: `LWIP_IP_FORWARD` and `LWIP_IPV4_NAPT` on; DHCP server limit raised from 8.
- The mode survives the restart in RTC memory, which a power cut clears. Settings go in NVS.

## Stages 2 and 3, in outline

The board's Wi-Fi is the fitted Stamp-AddOn C6, reached over SDIO (CLK 43, CMD 44, D0-D3 45-48, reset 42) with Espressif's `esp_hosted` and `esp_wifi_remote`.

- **First step of stage 2 is a throwaway check** that the module answers with ESP-IDF 6.0.3. Neither component's page states 6.0 support, and the firmware on the module is unknown; it may need updating.
- Stage 2: WPA2 network, random password shown on the screen.
- Stage 3: choose the upstream network from a scan and type its password on an on-screen keyboard. The password is stored unencrypted on the device.

Each gets its details settled before it starts.

## Stage 2 details

Approved 2026-12-24: Wi-Fi served side, WPA2, generated password kept and shown, QR code. The rest below fills in what that left open (my calls).

### The module, as checked on the board

- Stamp-AddOn C6 on SDIO slot 1: CLK 43, CMD 44, D0-D3 45-48, reset 42.
- Host: `esp_hosted` 3.1.0 and `esp_wifi_remote` 1.6.5 on ESP-IDF 6.0.3.
- Module firmware: shipped as 2.12.1, updated to 3.1.0 over SDIO. It is the `cp` project of `esp_hosted`'s `examples/ota/coprocessor_ota`, built for `esp32c6`, sent in 1024-byte pieces (1500 is refused). The updater was a throwaway and is not part of LinkScope.
- Seen so far: a phone has joined the access point and used it.

### Settings

- Served side is either **Cable VLAN** or **Wi-Fi**. Upstream is always the cable, any VLAN or untagged.
- Network name: `LinkScope-` and the last two bytes of the board's Ethernet address, such as `LinkScope-1A2B`.
- Password: 8 random characters, such as `k7m4p2qx`, without look-alikes (no 0, 1, i, l, o). Made on first use, kept in NVS, replaced by **New password**. Short on your choice, as the network is temporary; 8 is the least WPA2 allows.
- Channel 6, 2.4 GHz, up to 8 devices.
- Security: WPA2/WPA3 mixed. Newer devices use WPA3, older ones join with WPA2; the same password and QR code serve both.

### Behaviour

- The network appears once the upstream side has an address. There is no DHCP server check: the network is LinkScope's own.
- Cable unplugged: the network stays up and joined devices keep their addresses. The screen says there is no upstream.
- A new upstream network that overlaps the served subnet: the access point restarts on the other subnet, so devices join again.
- Module not answering: the screen says so, **Stop router** works, and the cable side keeps running.
- **The module is powered off whenever Wi-Fi is not being served** (tester, or VLAN router). A restart of the main chip does not reset it, and it must not go on broadcasting by itself. GPIO42 enables the module's regulator: it is pulsed low and released.
- Clients is the number of joined devices. Traffic each way is counted on the upstream side, so it includes LinkScope's own.

### Screens

```
Router setup                          Router, running
[ Cable VLAN ] [ Wi-Fi ]              Running
Network      LinkScope-1A2B           Wi-Fi     LinkScope-1A2B
Upstream          untagged >          Password  k7m4p2qx
Password  k7m4p2qx  [New]       Upstream  untagged 192.168.x.x
[ Back ]      [ Start router ]        Clients / From / To
                                      [ Stop router ]   [ QR ]
```

Changed after the first phone test: the join code is shown beside the figures, the password in large spaced letters above it, and there is no QR button. A tap on the code fills the screen with it; another tap returns.

Console: `router start wifi <upstream|none>`, `router password [new]`.

## Stage 3 details

Upstream is an existing Wi-Fi network; the served side is the cable. You connect a laptop, a camera or a switch to LinkScope and it reaches the internet through that Wi-Fi.

### Where the network is picked

| Approach | For | Against |
|---|---|---|
| **Inside router mode** (chosen) | The tester never powers the Wi-Fi module | Seeing the list takes a restart |
| From the tester | Flows better | The tester must start and stop the module, which could disturb speed and load tests |
| Phone setup page | Easier typing | Needs a web page and a change of Wi-Fi mode |

You chose the first. Everything below that you did not say is my call.

### Settings

- Upstream is **Cable VLAN** or **Wi-Fi**. Wi-Fi stays on one side only: choosing it for one side sets the other to the cable.
- With Wi-Fi upstream the served side is untagged unless you pick a VLAN.
- Up to 5 networks are remembered (my call): names and passwords, in NVS, **unencrypted**. A network is saved only after a successful join. When the list is full, the last one on it is dropped.
- The saved list is the preference order. A newly joined network goes to the top; **Up** moves one higher and **Forget** erases it.
- Open, WPA2 and WPA3 password networks. Company logins (user name and password) are listed greyed. Hidden networks are not supported.
- **2.4 GHz only:** the module cannot see 5 GHz networks.

### Screens

```
Router setup                     Pick a network                   Password for Home
Serve on  [Cable VLAN] [Wi-Fi]   Home            strong  lock     mysecretpass_
Upstream  [Cable VLAN] [Wi-Fi]   Cafe            weak             q w e r t y u i o p
Served            untagged >     Office          weak    lock      a s d f g h j k l
Network     asked after start    ...                              ABC z x c v b n m  <-
[ Back ]      [ Start router ]   [Saved] [Rescan] [More]          123  space
                                 [ Stop router ]                  [ Back ]   [ Join ]
```

- **Start router** restarts. It joins the highest saved network that is in range; if none is, it shows the list, strongest first, and keeps looking for the saved ones every 10 seconds until you pick.
- Picking an open network or a saved one joins directly; otherwise the keyboard appears. A saved network whose password no longer works also brings up the keyboard.
- **Saved** lists the remembered networks in order, each with **Up** and **Forget**.
- The password is shown as typed. **Join** needs 8 to 63 characters.
- If joining fails, the screen says why (wrong password, or network not found) and returns to the keyboard with the text kept.
- While running, the screen shows the served VLAN and address, the Wi-Fi name and signal, the upstream address, clients and traffic each way, with **Change network** and **Stop router**.
- Characters the font cannot draw appear as `?` in network names.
- Clients are the devices holding an address, as with a served VLAN. Traffic is counted on the cable side. Signal shows as strong, fair or weak.

### Phone hotspots

An iPhone or Android hotspot is an ordinary password network, so it joins and is saved like any other. What matters on the phone:

- **It must use 2.4 GHz.** iPhone 12 and later: turn on **Maximize Compatibility**. Android: set the hotspot band to 2.4 GHz.
- An iPhone is visible to new devices mainly while its **Personal Hotspot** screen is open, so leave it open while joining.
- A hotspot that switched itself off when idle is joined again once it is back.
- Names with characters such as the apostrophe in "Anna’s iPhone" are kept byte for byte, and picked from the list rather than typed.

### Behaviour

- Serving starts after the Wi-Fi side has an address. The check for another DHCP server on the cable runs first, as in stage 1.
- Wi-Fi lost: LinkScope keeps trying to rejoin, clients keep their leases, and traffic resumes when it returns. After 30 seconds it also tries the other saved networks in order. It does not leave a working network for a higher one.
- Cable unplugged: serving stops and the check runs again when the link returns. The Wi-Fi stays joined.
- **Change network** stops serving, scans, and serves again after the new join.
- A Wi-Fi network that overlaps 192.168.50.x moves the served side to 192.168.60.x. The DNS server comes from the Wi-Fi network.
- Module not answering: the screen says so and **Stop router** works.
- A sign-in page (hotel, café): a device on the cable should be able to open and accept it itself. Not promised; untested.

Console: `router start <served|none> wifi`, `router scan`, `router join <name> [password]`, `router saved`, `router forget <name>`.

### Testing

- **On the PC:** settings checks, the list and keyboard screens and their buttons.
- **On the board:** scan; join your network, with you typing the password; a wired device gets an address and reaches the internet; an iPhone or Android hotspot; two saved networks and falling back between them; wrong password; Wi-Fi off and on; cable replug; **Forget**; Stop returns to the tester.
- **Speed** is measured, not promised.
- **First build step:** check from the board that the module can scan and join, before any screens are built.

## Testing

- **On the PC:** setting checks, subnet choice, DHCP offer parsing, frame sorting by VLAN, the new screens and buttons.
- **On the board, stage 1:** needs a tagged VLAN set up on your switch and a wired client. Client gets an address and reaches the internet; the check for an existing DHCP server refuses on a VLAN that has one; upstream unplugged and replugged; stop returns to the tester; power cycle starts the tester.
- **Speed** is measured, not promised. All traffic crosses the processor, and I expect well under 100 Mbit/s.

## Left to the builder

Wording, spacing, function names, and how the two interfaces share the driver.
