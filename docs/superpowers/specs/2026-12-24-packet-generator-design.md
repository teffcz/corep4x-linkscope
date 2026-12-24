# Packet generator: design

Status: approved. All three stages are built.

## Why

LinkScope's error counters cover only what it receives, so a fault in the pair it sends on can go unnoticed. A packet generator closes that gap, and the same sending code can also load a network and send custom packets.

## Goals

1. **Send test:** one tap gives a verdict on the send direction, using only the gateway.
2. **Load:** send unicast, multicast or broadcast traffic at a chosen packet type, size and rate for a set time, and show the rate achieved.
3. **Custom packets:** send frames with chosen destination, VLAN, type and size, from the screen or the console.

Each stage is usable on its own, and is tested on the board before the next one starts.

## Not included

- Faking the sender: the source address is always the board's own.
- Replaying captures, TCP, or scanning for devices.
- Counting load traffic on a second LinkScope. Possible later: load frames are numbered so that a receiver could count them.
- Full speed with tiny frames (148,800 per second). We measure and report what we get.

## Approaches considered

| Approach | Trade-off |
|---|---|
| **One engine on the existing driver (chosen)** | Smallest change, and IP, Peer and the counters should keep working. Limited by the driver's queue |
| Our own send path | Best chance of full speed, but bypasses Espressif's driver and is harder to maintain |
| Three separate tools | Repeats rate control, stopping and safety limits |

## Stage 1: send test

Two run lengths: **Quick** (default) and **Continuous**.

Quick sends 1000 pings to the gateway at 100 per second, alternating small (64-byte) and large (1518-byte) frames. It takes about 10 seconds, then waits 1 second for late replies.

Alternating sizes is what makes the result useful. A damaged pair corrupts large frames more often, because each has more bits to hit. A busy gateway drops replies regardless of size.

First matching row wins (Quick):

| Result | Title | Meaning shown |
|---|---|---|
| Link dropped during the test | Link dropped | The test stopped. See the Log tab |
| No replies | No answer | The gateway may ignore pings. This is not a cable verdict |
| All answered | Send side looks good | |
| Any lost, and receive errors rose or the board itself missed frames | Can't tell | Replies may have been lost on the way in. See the Link tab |
| Large frames lost at least 3 times as often as small, and at least 5 lost | Send side suspect | Try another cable, then test again |
| Any other loss | Some replies lost | The gateway may be busy. Test again |

The "3 times" and "5" limits are starting guesses, like the existing error limits.

### Screen

The Test tab's full-width loopback button becomes two half-width buttons, **Loopback** and **Send**. Send opens its own screen with a mode bar along the top; tapping the Test tab goes back. Leaving the screen doesn't stop a running test. Each mode appears in the bar once its stage is built.

```
Send side looks good
Average        Slowest        Slow replies
3.1 ms         11 ms          2
+-------------------------------------------+
|  reply times, last 15 seconds             |
+-------------------------------------------+
15s ago             ran 10s               end
Small frames lost                    0 of 500
Large frames lost                    0 of 500
[  Quick  ] [ Continuous ] [     Start      ]
```

The graph is the same as in Continuous, below, with one bar per 0.25 seconds. If the result isn't good, the line under the graph says what to do next.

Start becomes **Stop** while running. Without an IP address, it is disabled and the screen says why. Console: `sendtest [quick|continuous]`, `stop`, and progress in `status`.

### Continuous mode

For long debugging sessions, such as hunting a fault that appears once an hour. It runs until you stop it.

```
Some replies lost
Average        Slowest        Slow replies
4.1 ms         324 ms         10
+-------------------------------------------+
|  reply times, last 10 minutes             |
+-------------------------------------------+
10m ago         running 3h 16m            now
Lost           15 of 117720, last 4m 10s ago
Outages       1, longest 1.5 s, 1 link drop
[  Quick  ] [ Continuous ] [      Stop      ]
```

- **Graph:** one bar per 10 seconds, from the fastest to the slowest reply, with the average marked. The scale is logarithmic, 0.1 ms to 1 s. Bars with slow replies are yellow, and losses are red marks along the top.
- **Slow reply:** takes over 3 times the usual, and at least 5 ms more. "Usual" is a moving average that outliers can't pull up quickly. Slow replies don't change the verdict. These limits are starting guesses.
- Sends 10 pings per second, still alternating sizes. That is about 0.06 Mbit/s, gentle enough to leave running, and spots outages of about 0.3 seconds or longer.
- **Keeps going through link drops.** It pauses while the link or IP address is gone, then carries on with the gateway it finds, and counts the drop. Pings are not counted as lost while paused.
- **An outage** is 3 or more lost pings in a row. Each goes in the Log tab with its start and length, next to the link events, so the two can be compared.
- **The verdict** covers the last 10 minutes, using the same table, so an old problem doesn't hide the current state. If that is clean but there were losses earlier, it reads "Clean now, losses earlier". Totals cover the whole run.
- Link drops never end the run or decide the verdict here; they have their own row.
- Other tabs stay usable. Changing speed or wire pairs, or running loopback, still stops the run.
- Results are kept in memory: a restart or power loss clears them. Use USB power for long sessions.

## Stage 2: load

```
[  Check  ]  [  Load  ]  [ Custom ]
To                       Gateway 192.168.1.1 >
Packet                            Test frame >
Size                              1518 bytes >
Rate                                     10% >
Time                              10 seconds >
This can slow down your network
[                  Start                    ]
Asked 10.0 Mbit/s          Sending 10.0 Mbit/s
Sent 8127                            6 s left
```

Tapping a row opens its choices.

**To**

| Choice | Goes to |
|---|---|
| Gateway (default) | The gateway only |
| A device | One picked from the devices heard on the network, or an IP address typed on the keypad |
| Multicast | Group 239.255.0.1, from the range for private use. Switches may flood it or pass it only to members |
| Broadcast | Every device on this network or VLAN |

The device list is filled from the ARP messages LinkScope hears, up to 32 devices, dropping the one heard longest ago. It sends no scan.

**Packet**

| Choice | What it is | Allowed to |
|---|---|---|
| Test frame (default) | EtherType 0x88B5, reserved for local experiments. Devices should discard it | All |
| UDP | IPv4 UDP to port 9, the "discard" port. Crosses IP filtering and QoS like ordinary traffic | All |
| Ping | IPv4 echo request. The target answers, so it loads both directions, and we count the answers | Gateway or a device |

Ping is not offered for multicast or broadcast, because every device could answer at once.

**Size:** 64, 512 or 1518 bytes. **Rate:** 1%, 10%, 50% or 100% of link speed.

Every frame carries a run ID and a number, so that a receiver could count them.

**Time:** 10 or 30 seconds, 5, 10 or 30 minutes, or until stopped, for every target.

- A run ends if the link drops.
- To one device: every 30 seconds it asks for the target's hardware address again, and it ends if the target has been silent for 5 minutes. Otherwise the switch would forget where the target is and flood the traffic to every port.
- Console, where 0 seconds means until stopped: `load <gateway|IP|multicast|broadcast> [frame|udp|ping] <size> <percent> <seconds>`.
- Shows what was **actually sent**, next to what was asked for. Measured at 100M: 1518-byte frames reach 99.7 Mbit/s, 64-byte frames 20 Mbit/s, because the sender queues at most 30 frames per millisecond.
- Gives no cable verdict: read the receiving switch's counters for that.
- **Multicast and broadcast** drop the rate to 1% when selected. Above 1%, Start asks for a second tap: "Every device on this network will get this".

Before building it, measure the driver's top speed in loopback, which puts nothing on the network. If 1518-byte frames can't reach 95% of link speed, bring the numbers back before going on.

## Stage 3: custom packets

```
[  Check  ]  [  Load  ]  [ Custom ]
To                       Gateway 192.168.1.1 >
VLAN                                    none >
Type                                  0x88B5 >
Size                                64 bytes >
Rate                            1 per second >
Count                                      1 >
Fill                          Number pattern >
[                  Start                    ]
Sent 1 of 1
```

Tapping a row opens a full-screen keypad with the digits that row needs, or a list. **To** starts at the gateway, and also offers heard devices and broadcast, so an address rarely has to be typed. A MAC address needs only a link, not an IP address. An invalid value can't be confirmed, and the keypad says what is allowed. Values stay until the board restarts.

```
VLAN: 1-4094, or empty for none
20_
[   1   ]  [   2   ]  [   3   ]
[   4   ]  [   5   ]  [   6   ]
[   7   ]  [   8   ]  [   9   ]
           [   0   ]
[  Back  ] [ Delete ]  [   OK   ]
```

**Fill** is a number pattern, all zeros or all ones. Setting exact bytes is the one thing only the console does:

```
send to <mac|gateway|broadcast> [vlan <1-4094>] [type <hex>] [size <64-1518>] [rate <per second>] [count <n>] [data <hex>]
```

Defaults on both: type 0x88B5, size 64, rate 1, count 1. `size` is the size on the wire including the checksum; a VLAN tag adds 4 bytes. `data` fills the start of the payload, with zeros after it. It holds up to 64 bytes, so that a pasted command fits the console's 256-byte input buffer.

Rate goes up to 1000 per second and count up to 600000, as long as the run takes 10 minutes or less.

Custom packets to broadcast or multicast are capped at 100 per second; use Load for more.

## VLAN of the port

**Test > VLAN**, or `vlan <1-4094>|none`, is for ports that expect tagged traffic. LinkScope then tags everything it sends, including DHCP, checks and load, and takes only frames tagged with that VLAN as its own. LLDP and CDP come untagged and still work. A custom packet with its own VLAN keeps that one. The tag adds 4 bytes to every frame.

Changing it drops the link briefly, so the address of the old network is forgotten. It is kept over a restart, unlike the speed and wire pairs. It doesn't change the switch.

## Safety limits, all stages

- Load runs for 30 minutes at most, unless "Until stopped" is chosen. Custom runs end after 600 seconds at most. All of them stop on link loss and never resume by themselves.
- Only the continuous send test has no time limit and resumes after a link drop. It is slow and goes to the gateway only.
- Stop and `stop` end any run.
- The defaults reach one device only. Multicast and broadcast must be chosen each time, and are not kept after leaving the screen.
- Only one run at a time. Changing speed or wire pairs, or starting loopback, stops it first.

## How it's built

| Part | Job |
|---|---|
| `components/packet_gen` (new, no ESP-IDF dependencies) | Builds frames, paces sending, matches replies, keeps the device list and decides the verdict. Tested on a PC |
| `main/packet_sender.c` (new) | The sending task: takes frames from `packet_gen`, sends them through `esp_eth_transmit`, handles start and stop |
| `main/eth_port.c` | Passes ping replies to the sender, and shares its control lock so modes can't overlap |
| `ui_model.h`, `ui_view.cpp`, `console.c` | The screen and commands |

Details that matter:

- **Pings are built as raw frames**, so all three stages use the same path. A target's hardware address comes from the network stack's ARP table; request it and wait up to 2 seconds if it's missing. Outside our own subnet, use the gateway's.
- **Long runs:** totals are 64-bit. Ping sequence numbers wrap after about 1.8 hours at 10 per second, so a reply only matches a ping sent in the last second.
- **Replies are matched** in `on_frame` by a random per-run ID and sequence number. Duplicates count once.
- **A full queue is not a lost frame.** The sender retries, so "sent" means accepted by the driver.
- **Pacing** uses elapsed time, not a fixed count per tick, and never bursts more than one queue to catch up.
- **The sending task** runs below the receive task's priority (15) and the sampling task's (10), and yields every tick so the screen stays responsive.
- **Queue size:** raise `CONFIG_ETH_DMA_TX_BUFFER_NUM` from 10 to 30, the driver's maximum. That holds 10 large frames, and full speed needs about 8 per 1 ms tick. It costs about 10 KB of the 552 KB of internal memory left after static use. If that isn't enough, larger buffers are the next step.
- **Tiny frames** use one buffer each, so topping up once per tick limits them to about 30,000 per second.

## Testing

- **On the PC:** frame bytes and checksums, pacing across clock wrap-around, duplicate and late replies, sequence wrap-around, outages, pausing, every row of the verdict table, the multicast and broadcast addresses, the device list, keypad limits, command parsing, the caps, and the new screens and buttons.
- **On the board, stage 1:** a clean run on a good cable, unplugging mid-run, no IP address, and Stop. For Continuous: unplug and replug, then leave it running for at least 2 hours so the sequence numbers wrap. Confirm the IP address and Peer tab survive a run.
- **On the board, stage 2:** loopback speed first, then short runs to the gateway, multicast and broadcast at 1%. Higher broadcast rates only when you say the network can take it.
- **On the board, stage 3:** a tagged and an untagged frame, checked in a capture on another computer.
- **Still needs a faulty cable:** showing that "Send side suspect" appears when it should.

## Left to the builder

Exact wording within the screen's 42-character lines, spacing, and function names.
