# Your first app

*Tally* counts things, and remembers the count. It takes about eighty lines, and it
has what every app has: a screen, a language, a file on the card and an icon.

![Tally](img/tally.png)

## 1. What you need

- **The simulator**, which runs Aether on your computer: clone the [repository](https://github.com/avelad/aether) and follow [Simulator](../../sim/README.md).
- **Python 3.**

A board, and the SDK that builds for it, can wait until [the last step](#6-put-it-on-a-board).

## 2. The files

```
tally/
    manifest.json     what the app is
    icon.png          a white drawing on transparency, up to 96 × 96 px
    src/tally.c       the code
    i18n/T/en.json    its texts, one file for each language
```

The folder's name is the app's identifier. The finished app is in
[test/apps/tally](../../test/apps/tally): copy it to start from something that works.

## 3. The manifest

It is all that Home and the Store need to show the app without opening it.

[manifest.json](../../test/apps/tally/manifest.json)

## 4. The code

[tally.c](../../test/apps/tally/src/tally.c)

- `AETHER_APP()` hands the app to the system, which calls `on_create()` with an empty screen to fill.
- The screen is made of [components](../components/README.md): a column, a label and two buttons. It works upright and sideways without more code.
- `T()` looks a text up in the language of the device. The names come from `i18n/T/en.json`; [Languages](languages.md) explains it.
- `os_appdata_write()` keeps the count on the card each time it changes.

## 5. Try it in the simulator

Build the app for your computer, into a folder that stands for the card:

```bash
mkdir -p card/apps/tally
```

```bash
cp test/apps/tally/manifest.json test/apps/tally/icon.png card/apps/tally/
```

```bash
python3 tools/apps/build-app.py sim/build card/apps/tally/app.so test/apps/tally/src/*.c --i18n test/apps/tally/i18n --api 2.0
```

```bash
AETHER_SIM_SD="$PWD/card" ./sim/build/aether_sim
```

Tally is on Home, after the built-in apps.

If the code calls something an app may not call, the build stops and names it.
[All functions](api.md) has the list.

## 6. Put it on a board

You need two more things:

- **The SDK**, `aether-sdk-<version>.tar.gz`, from the [last release](https://github.com/avelad/aether/releases).
- **The RISC-V compiler** of ESP-IDF 5.5.5 on the `PATH` (`riscv32-esp-elf-gcc`).

The same command, with the SDK in place of the simulator, builds for the board:

```bash
python3 aether-sdk-2.0/build-app.py aether-sdk-2.0 out/app.elf test/apps/tally/src/*.c --i18n test/apps/tally/i18n --api 2.0
```

Add the manifest and the icon, and send the folder over USB. Home shows the app
without a restart:

```bash
cp test/apps/tally/manifest.json test/apps/tally/icon.png out/
```

```bash
python3 tools/filesvc/filesvc.py install out/
```

## What next

- Look at a real app: [2048](../../apps/2048/src/app2048.c) is a game, and [Walkie](../../apps/walkie/src/walkie.c) uses a radio and the sound.
- Read [Structure of an app](structure.md).
- [Publish it](publish.md).
