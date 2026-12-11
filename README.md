# Echo PS1 Emulator

A lightweight PlayStation 1 (PSX) emulator for Mac written in C++ using SDL3 for rendering and input handling.

Echo is built around your game library: every game shows up as a tile with its own box art and background, and everything that belongs to a game lives in that game's folder.

- [Setting up Echo](#setting-up-echo): how to organize your game library, and getting started with Echo
- [For developers](#for-developers): how Echo works, what it uses and additional tools made for the emulator experience

---

## Your Game Library

The first time you start Echo, it asks you to point it at your games folder. How that folder is organised matters, so it's worth setting it up before you do.

### One folder per game

Every game must sit in a folder, whether it's a `.chd` or a `.cue`/`.bin`. You can group those game folders inside other folders however you like: by genre, year of release, and so on.

```
Games/
├── Action/
│   └── Crash Bandicoot/
│       ├── Crash Bandicoot.chd
│       ├── boxart.png
│       ├── background.png
│       ├── background.txt
│       ├── memoryCard2.mcr
│       └── controls.json
└── Racing/
    └── Crash Team Racing/
        ├── Crash Team Racing.cue
        ├── Crash Team Racing.bin
        ├── boxart.png
        └── background.png
```

### Optional files

Next to the game, each folder can hold extra files for that game. They must be named exactly as shown:

| File              | Recommended size | What it does                                                          |
| ----------------- | ---------------- | --------------------------------------------------------------------- |
| `boxart.png`      | 500x500          | The game's tile                                                       |
| `background.png`  | 1920x1080        | The background shown when the game's tile is selected                 |
| `background.txt`  |                  | Credits the artist who made the background image                      |
| `memoryCard2.mcr` |                  | Imports saves made outside of Echo. Echo only accepts one `.mcr` file |
| `controls.json`   |                  | Controller button information, used while playing the game            |

Every one of these is optional, and Echo works without any of them. At a minimum, though, Echo recommends adding `boxart.png` and `background.png`.

### Disc formats

Echo strongly recommends `.chd` files for your games, which keep each disc as a single compressed file. It also supports `.cue`/`.bin`.

### Multi-disc games

Echo works whether you keep a multi-disc game's discs together or apart.

**Together in one folder.** This is recommended for `.chd` files, since each disc is just one file.

```
Games/
└── Final Fantasy VII/
    ├── Final Fantasy VII (Disc 1).chd
    ├── Final Fantasy VII (Disc 2).chd
    ├── Final Fantasy VII (Disc 3).chd
    ├── boxart.png
    └── background.png
```

**Apart, one folder per disc.** This is recommended for `.cue`/`.bin` files, because every disc comes with several files and separate folders are easier to read.

```
Games/
└── Final Fantasy VII/
    ├── Disc 1/
    │   ├── Final Fantasy VII (Disc 1).cue
    │   ├── Final Fantasy VII (Disc 1).bin
    │   ├── boxart.png
    │   └── background.png
    ├── Disc 2/
    │   ├── Final Fantasy VII (Disc 2).cue
    │   └── Final Fantasy VII (Disc 2).bin
    └── Disc 3/
        ├── Final Fantasy VII (Disc 3).cue
        └── Final Fantasy VII (Disc 3).bin
```

If the discs are in separate folders, the optional files (`boxart.png`, `background.png` and the rest) must sit in the folder of **disc 1**.

**Name your discs with the disc number.** Echo joins the discs of a game by their file names, so each one must end with `(Disc 1)`, `(Disc 2)` and so on, for example `Final Fantasy VII (Disc 2).cue`. The folder names don't matter for this. Without the tag, `.cue` discs show up as separate games, or only one disc is kept if their file names are identical. The one exception is `.chd` files sharing a folder: if their names differ, Echo treats the folder as the game and numbers the discs alphabetically.

### Everything lives with the game

Echo does all of this per game, not in one shared place. That's deliberate: Echo is designed so it can become a home console on an old PC or a Raspberry Pi in the future. A game's art, saves and controls travel together in its folder, so you can put together individual games on flash storage, or burn a game and all its extras onto a CD and have it work with Echo; so we can preserve the physical side of owning a console.

---

## For developers

This section is for people working on Echo's code.

### Built-in unit testing

Echo comes with a unit test suite in [`ps1-unit-tester/`](ps1-unit-tester/). It runs real PS1 test programs on the emulator core (no window needed) and checks the results against what the programs print and, where the test authors provide them, captures from real hardware.

Run it from the project root:

```
python3 ps1-unit-tester/run_tests.py
```

It rebuilds the headless runner, runs every test in parallel, and prints only the tests that **failed** and why, or `ALL N TESTS PASSED`. You need your own BIOS at `assets/SCPH1001.BIN` and the test programs downloaded first; see [`ps1-unit-tester/README.md`](ps1-unit-tester/README.md) for setup and options.

**Run the tests before you change any code**, so you know what the baseline is, and again afterwards. Some tests still fail while the emulator is a work in progress, so what matters is that the list of failures doesn't get longer.

Passing tests are not proof that the emulator is accurate. A test suite can't cover every nuance of the hardware, so treat this one as a check that nothing has **regressed**, not as a measure of progress.

#### Where the tests come from

- [JaCzekanski/ps1-tests](https://github.com/JaCzekanski/ps1-tests) (MIT licence), including the real-hardware reference captures
- [PCSX-Redux nugget tests](https://github.com/pcsx-redux/nugget) (MIT licence)
- Amidog's `psxtest_cpu` and `psxtest_gte`, from [psx.amidog.se](https://psx.amidog.se)
- Echo's own tests in [`ps1-unit-tester/echo-tests/`](ps1-unit-tester/echo-tests/)

The third-party tests are downloaded on your machine and are not stored in this repository. See [`ps1-unit-tester/PROVENANCE.md`](ps1-unit-tester/PROVENANCE.md) for exact versions.
