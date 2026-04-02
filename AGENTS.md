# AGENTS.md

## Cursor Cloud specific instructions

### Project overview

KidDeck is an ESP32 Arduino firmware for the "Cheap Yellow Display" (ESP32-2432S028) — a touchscreen gadget with 5 mini-apps (Chat, Reaction Duel, Draw Pass, Hangman, Mad Libs) using ESP-NOW for peer-to-peer communication.

The codebase is a single source file (`KidDeck`, copied to `src/main.cpp` for PlatformIO). There is no backend, no database, and no web UI.

### Build toolchain

- **PlatformIO CLI** (`pio`) is the build system. Installed via `pip3 install platformio`.
- PlatformIO binary is at `~/.local/bin/pio` — ensure `~/.local/bin` is on `PATH`.
- The ESP32 toolchain and libraries are auto-downloaded on first `pio run`.

### Key commands

| Action | Command |
|---|---|
| Build firmware | `pio run` |
| Static analysis (lint) | `pio check --skip-packages` |
| Clean build artifacts | `pio run --target clean` |

### Gotchas

- The `KidDeck` file in the repo root is the original source (no extension). `src/main.cpp` is a copy used by PlatformIO. If modifying the firmware, edit `src/main.cpp`.
- The PlatformIO registry version of `XPT2046_Touchscreen` is too old (missing `begin(SPIClass&)`). The GitHub repo is used directly in `platformio.ini`.
- `pio check` reports style warnings from third-party libraries (TFT_eSPI, XPT2046_Touchscreen); these are expected and can be ignored.
- There are no automated tests or CI. The project targets physical ESP32 CYD hardware; full E2E testing requires two paired boards.
- `TOUCH_CS` warning during build (`TFT_eSPI touch functions will not be available`) is expected — touch is handled by the separate XPT2046_Touchscreen library, not TFT_eSPI's built-in touch.
