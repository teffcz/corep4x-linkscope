# LinkScope interface rework: design

Status: approved and built 2026-12-24. Not tried by hand on the board.

## Why

The interface grew one feature at a time and became convoluted: five bottom tabs, one of which (Test) hides speed, wire pairs, VLAN, loopback, sending and the router, with about thirty screens behind them. You asked for a full rework, Android or iOS style, with a control centre.

## Goals

- From the home screen, every function is one tap away and you can see what it is.
- The most used switches are reachable from anywhere, without leaving the screen you are on.
- Every screen looks and behaves the same way: same header, same way back, same kind of rows and buttons.
- Nothing you can do today is lost.

## Not included

New network functions, themes, animations beyond the control centre sliding, a settings app.

## Approaches considered

| Approach | For | Against |
|---|---|---|
| Dashboard first | Cable result at a glance | Everything else is behind "All tools" |
| **Tile launcher** (chosen) | Everything visible and named | The result is one tap away |
| Three tabs | Smallest change | Least improvement |

The tiles carry a live line of status, so the launcher still answers "is it fine?" without a tap.

## Home

```
 100M full    VLAN -    192.0.2.23       v      <- status bar
+--------------+--------------+--------------+
| Cable check  | Network      | Neighbours   |
| good         | 192.0.2.23   | switch, p 7  |
+--------------+--------------+--------------+
| Test tools   | Router       | Log          |
| idle         | off          | 2 new        |
+--------------+--------------+--------------+
```

Six large tiles, each with an icon, a name and one live line. A tile turns green, amber or red with its result.

| Tile | Holds (from today's screens) |
|---|---|
| Cable check | Cable tab, loopback test, wire pairs (under "Advanced") |
| Network | Link tab: speed, duplex, address, gateway, counters and reset |
| Neighbours | Peer tab |
| Test tools | Ping (quick, continuous), Load, Custom packets |
| Router | Setup, running screen, Wi-Fi networks, saved networks |
| Log | Log tab |

## Common layout

- **Status bar**, always: link speed, VLAN, address, and marks for router and running tests. Tap or swipe down on it for the control centre.
- **Header inside an app:** Back (top left), the title, Home (top right). The bottom tab bar is gone.
- **Content:** rows of "label, value, >" for settings; one large primary button at the bottom (Start, Stop).
- Settings with a few choices are picked in place; numbers and text use the keypad or keyboard, with the same Back and OK.

## Control centre

Slides down over any screen. Tap outside it, or swipe up, to close.

```
+-------------+-------------+-------------+
| Router      | Wi-Fi       | VLAN        |
| off         | -           | none        |
+-------------+-------------+-------------+
| Speed       | Ping        | Screen off  |
| auto        | stopped     |             |
+-------------+-------------+-------------+
  Brightness  ----------o------
```

| Tile | A tap |
|---|---|
| Router | Running: asks "Stop?" and a second tap stops. Off: opens Router setup |
| Wi-Fi | Opens the network list when the router uses Wi-Fi upstream; otherwise shows the network name or "-" |
| VLAN | Opens the keypad |
| Speed | Cycles auto, 100, 10 (drops the link for a moment) |
| Ping | Starts or stops continuous ping |
| Screen off | Blacks the screen; any touch wakes it |

Brightness and Screen off are new. Brightness is remembered.

While the router runs, tiles for things it forbids (speed, VLAN, ping) are grey and say "router on". The Test tools tile on Home does the same.

## Behaviour

- Starts on Home. After a restart into router mode it opens the Router app.
- Swipes are a shortcut only: everything also works by tapping, as touch gestures on this panel are untried.
- A running test keeps running when you leave its screen; its tile and the status bar show it.
- The console commands do not change.

## Order of work

1. Finish router stage 3 in the present style, so it can be tested.
2. **Shell:** status bar, Home, header and navigation, with today's screens moved under the tiles. Usable on its own.
3. **Control centre,** swipes and brightness.
4. **Screens:** redo each app in the common layout, one app at a time, Router last.

## Testing

On the PC: every screen is drawn to a picture and every tap is tested, as now. On the board, by you: touch targets, swipes, readability.

## Left to the builder

Icons (drawn from simple shapes; no icon font), spacing, colours (keep the present dark palette), how swipes are recognised.
