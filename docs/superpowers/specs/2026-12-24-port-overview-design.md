# Port overview

Status: waiting for approval. Not built.

## Intent

See what is on the port LinkScope is plugged into: hosts, VLANs, broadcast and ARP activity. It is an overview,
not a packet capture.

**Not wanted:** storing or decoding packets, filters, files on a card, sending anything to find hosts.

## Approaches

- **Pages inside Neighbours.** Keeps six large tiles, but puts two subjects under one name.
- **A seventh tile (chosen).** Neighbours stays as it is. The home screen gets a third row and shorter tiles.

## Home screen

Three columns, three rows, tiles 125 px high (now 188). The new tile is **Traffic**, alone in the third row,
with "12 hosts" as its live line. Icons shrink to fit; labels and live lines keep their fonts.

## The Traffic screen

Three pages, chosen by buttons at the top, opening on Hosts.

| Page | Shows |
|---|---|
| Hosts | IP, MAC and time since last heard, from ARP. The gateway and a DHCP server are marked. Up to 32, paged; when full, the one heard longest ago goes |
| VLANs | Each VLAN number on tagged frames: frame count and time since last seen. Up to 16. With none: "No tagged frames. An access port shows none." |
| Traffic | Broadcast, multicast and ARP frames per second; DHCP requests seen; the three biggest broadcast senders; addresses asked for by ARP at least 3 times and never heard from |

- Everything is cleared when the link drops and when LinkScope's VLAN changes.
- Counting happens for every received frame, in all modes, the router included.
- The console command `port` prints the same three pages.

## Limits, said in the README

- A switch delivers only broadcasts, multicasts and traffic for LinkScope. A quiet host may not appear for minutes.
- Answers to ARP and DHCP usually go only to whoever asked, so "asked for, not heard" is a hint, not proof that
  the address is unused, and unanswered DHCP requests cannot be detected.

## Constraints

As for the rest of LinkScope: the parsing and tables in a module with no ESP-IDF dependencies and its own PC test,
fixed-size tables, screens rendered and checked on the PC, 1 KB stack limit per function.
