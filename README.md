# EasyFishing (GTA VI / ViceHook)

A lightweight `.asi` plugin for Grand Theft Auto VI (Xbox Series build `v1.0.2.1`, timestamp `1794606036`, running on `VODKA` / `larp` with `ViceHook`) that prevents fish from breaking the line or escaping and speeds up reeling.

## What it changes

- Stops line snaps by blocking `m_bLineBroken` from being set in `SET_FISHING_ROD_FLAGS`.
- Keeps rod line tension at `0.0` in `SET_FISHING_LINE_TENSION` and prevents script tension buildup during hooked-fish reeling (`CTaskFishing` State 9) while leaving lure reeling (State 8) intact.
- Disables snag/obstacle escapes in State 9, angle escapes, and max-distance escapes.
- Prevents hooked fish from pulling line back out (`FishPullMultiplier=0.0` by default).
- Multiplies player reel speed (`2.2x` by default) while preserving normal casting, lure jigging, and catch completion.
- Verifies the game build version and exact original bytes before patching, and restores all original code bytes and tunables cleanly when toggled off or unloaded.

## Requirements

- GTA VI Xbox Series `v1.0.2.1` (`game_scarlett_master.exe`, PE timestamp `1794606036`)
- `VODKA` / `larp` with [ViceHook](https://github.com/0x000NULL/vicehook) installed (`ViceHook.dll` in your `mods` folder)

## Installation

1. Download `EasyFishing.asi` and `EasyFishing.ini` from the [Releases](../../releases) page (or build from source).
2. Place both files inside your `mods` folder next to `ViceHook.dll` (for example, `VODKA\mods\`).
3. Launch the game, or press `Insert` in-game if ViceHook is already loaded.

You should see an on-screen notification (`EasyFishing: ON (F6 toggle)`) and `[EasyFishing] verified 5/5 code patches` in `ViceHook.log`.

## Controls

- `F6` toggles the mod on and off in-game. Toggling off restores original memory and tunables immediately. Toggling back on reloads `EasyFishing.ini`.
- `Insert` reloads ViceHook `.asi` plugins if you update the files while the game is running.

Tip for gamepad players: in GTA VI's in-game **Settings > Gameplay > Fishing**, enable **Hold to Reel** to reel by holding a button instead of rotating the stick.

## Configuration (`EasyFishing.ini`)

| Key | Default | Description |
| --- | --- | --- |
| `EnabledByDefault` | `1` | `1` enables the mod automatically on startup, `0` starts in vanilla mode until `F6` is pressed. |
| `ToggleKey` | `0x75` | Windows Virtual-Key code for the toggle hotkey (`0x75` = `F6`, `0x76` = `F7`, `0x77` = `F8`). |
| `NoLineSnap` | `1` | `1` disables line snapping, tension buildup, and snag, angle, and distance escapes. |
| `ReelSpeedMultiplier` | `2.2` | Multiplier applied to the game's base reel speed (`0.2` to `10.0`, `1.0` = vanilla). |
| `FishPullMultiplier` | `0.0` | Multiplier applied to fish line pull-out (`0.0` = fish cannot yank line out, `1.0` = vanilla, max `2.0`). |

## Building from source

Requires Visual Studio (or Build Tools) with the C++ x64 desktop workload.

```bat
build.cmd
```

This produces a standalone `EasyFishing.asi` statically linked against the CRT (`/MT`) with imports from `KERNEL32.dll` only (`ViceHook.dll` exports are resolved dynamically at runtime).

## Uninstall

Delete `EasyFishing.asi` and `EasyFishing.ini` from your `mods` folder. No game files on disk are modified.

## License

MIT. See [LICENSE](LICENSE).
