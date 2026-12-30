# Testing

## In the simulator

It runs the same code as the board, with both screens, and with made-up radios,
satellites and networks.

```bash
AETHER_SIM_SD="$PWD/card" ./sim/build/aether_sim
```

A picture of the app, upright and sideways, on each screen:

```bash
AETHER_SIM_SD="$PWD/card" ./sim/build/aether_sim --shot tally tally.bmp
```

```bash
AETHER_SIM_SD="$PWD/card" ./sim/build/aether_sim --panel tft --landscape --shot tally tally.bmp
```

`--click "Add one"` taps a button before the picture. The
[simulator's page](../../sim/README.md) has every option.

## What the computer checks

| Command | Finds |
| --- | --- |
| `aether_sim --smoke` | Screens that crash, or hold more than can be scrolled to |
| `aether_sim --audit-fonts` | Texts that do not fit or cannot be drawn, in six languages |
| `aether_sim --audit-touch` | Things too small to tap |
| `npm run lint:ui` | Components made by hand, colours and figures outside the guide |

`lint:ui` looks at the apps in `apps/`. When a line has a good reason to break a rule,
it says so:

```c
/* ui-ok(palette): the ink of a printed ticket */
```

## On a board

Send the folder with `app.elf`, `manifest.json` and `icon.png` over USB:

```bash
python3 tools/filesvc/filesvc.py install out/
```

An app that is being written needs no signature when it is a folder.

## Before you call it finished

- [ ] It works upright and sideways, on both screens.
- [ ] Every screen reads well in German.
- [ ] With no card, no connection or no radio, it says so.
- [ ] It closes and opens again in the middle of what it was doing.
- [ ] An empty list [says why](../design/states.md).
- [ ] What it needs is in the manifest, and nothing else.
