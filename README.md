# warmswitch

![WarmSwitch config UI — The Starry Night with Night Light temperature preview](docs/ui_preview_main.png)

**WarmSwitch** is an implementation of Android's "night light" feature (aka "Night Mode" in SteamOS, "Night Shift" in MacOS) for Nintendo Switch 2. It applies a configurable red tint to the screen while gaming to limit blue light exposure, which may help to reduce eye strain or post-concussive symptoms, or some people just prefer it. For technical reasons, the color filter isn't exactly the same as Android's but a best-effort approximation.

WarmSwitch is an **Ultrahand overlay** (a `.ovl`). It runs inside Ultrahand Overlay, so Ultrahand must be installed and running.

## Install

Requires the **Switch 2 build of [Ultrahand Overlay](https://github.com/ppkantorski/Ultrahand-Overlay#switch-2)** — its `sdout-ounce.zip` includes the overlay loader (`nx-ovlloader`).

Copy the overlay into your SD card (FTP works):

```
sdmc:/switch/.overlays/warmswitch.ovl
```

Then open **WarmSwitch** from the Ultrahand overlay menu.

## Use

1. Open **WarmSwitch** in Ultrahand.
2. **Config mode** (the Starry Night screen): adjust **warmth** with `←/→` (16 Night Light presets, 4082 K coolest → 1000 K warmest).
3. Press **X** for **Advanced** (Alpha / Red Floor sliders, matching the old ctl app): `↑/↓` = alpha, `←/→` = red floor.
4. Press **A** to **apply & tint** your game.
5. **Pure tint mode**: just the translucent warm layer over the running game — every button is forwarded to the game, so it stays fully playable.
6. Press your **Ultrahand open combo** (default `ZL + ZR + D-pad Down`) to return to the config screen; press **B** there to go back to the Ultrahand menu.

Config is written to a single canonical file (older daemon-based paths are migrated automatically on the first save):

```
sdmc:/config/warmswitch/config.ini
```

Default `config.ini`: `enabled=1`, `a=18`, `f=11` (2850 K preset), `autostop_sec=0`.

## Build & test

The overlay builds in the `ounce-devkit` Docker container, using libultrahand for the Switch 2 backend. libultrahand is provided at `warmswitch/lib/libultrahand` (a checkout of [ppkantorski/libultrahand](https://github.com/ppkantorski/libultrahand)).

```sh
docker run --rm -v "$PWD":/work -w /work -e DEVKITPRO=/opt/devkitpro \
  ounce-devkit:latest make -C warmswitch ounce
```

Output: `warmswitch/warmswitch.ovl` (Switch 2, `ULTR2` marker).

Host unit tests (no console or devkit needed):

```sh
./tests/run_tests.sh
```

## License / attribution

Code: **AGPL-3.0-only**, see [`LICENSE`](LICENSE).
