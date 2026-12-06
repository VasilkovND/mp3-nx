# mp3-nx: Max Payne 3 on the Nintendo Switch (homebrew)

Max Payne 3 (Xbox 360, Title Update 6) statically recompiled to ARM with ReXGlue and drawn with deko3d, on the stack of
gta4-nx (GTA IV, the same RAGE engine), ds2-nx, ds3-nx, gears2-nx and dantes-inferno-nx.

> [!WARNING]
> **The port is still in development.** It is playable at 540p with a mild overclock. Frame rates still drop
> below the 30 fps target in demanding fights, especially in Chapter 2. CPU and GPU optimization is ongoing.

Nothing derived from the game is in this repository: the code, the shaders and the NRO are made on your computer from
your own copy (`mp3/tools/build_mac.sh`, [mp3/BUILD.md](mp3/BUILD.md)).

## Status

| Area | State |
| --- | --- |
| Boot, menus | Main menu, in-game HUD and pause menu work |
| Gameplay | Playable, fights included |
| Rendering | deko3d renders the scene with the game’s translated shaders. Gameplay colors and lighting have been corrected. |
| Fixed lately | Ghost silhouettes next to the player and objects (lamp shadows inverted by a dropped shader instruction), the lights' x4 exposure bias (the menu now matches the original), half-float overflow in scaled copies |
| Audio | Works. Native DSP (reverb, limiter, filters, resampler) bit-identical to the original code |
| Resolution | 720p or 540p, chosen in the ZL + ZR + Minus menu; the stretched frame is sharpened (FSR 1 RCAS) |

Open **ZL + ZR + Minus** during play to tune the graphics. Up and Down move between rows and pages.
Left and Right change the selected option immediately. A saves that row for the next launch and B closes the menu.
Save and restart to apply a resolution change.

The first page controls resolution, exposure, shaders, crowd LOD and shadow filtering. The second page controls
character LOD distance, particles, cloth simulation and facial animation. Lower LOD distances switch characters
to simpler models closer to the camera. Turning particles off hides effects including smoke, sparks and blood.

## Performance

Earlier handheld measurements are shown below. The game targets 30 fps. “Typical” is the median 10-second window
of a session, including menus and cutscenes. “Fights” summarizes the slowest quarter of those windows.

| Resolution | Clocks (CPU / GPU MHz) | Typical fps | Fights fps |
| --- | --- | --- | --- |
| 540p | 1785 / 614 (overclock) | 30 | 25-29 |
| 540p | 1020 / 460.8 (stock) | 26-30 | 13-20 |
| 720p | 1020 / 460.8 (stock) | 21 | not measured |

In a later Chapter 2 run at 540p and 1785 / 614 MHz, two demanding ten-second windows averaged 16.1 and 18.0 fps.
Both CPU frame preparation and GPU rendering are being optimized. See [CPU optimization notes](mp3/CPU_OPTIMIZATION.md).

## Legal

Unofficial fan port with no affiliation to Rockstar Games or Take-Two Interactive. "Max Payne" is a trademark of
Take-Two Interactive Software. You provide your own legally obtained copy of the game. No prebuilt files are
distributed: the NRO contains code recompiled from the game and the shader library the game's own shaders, so both are
made on your own computer from your copy ([mp3/BUILD.md](mp3/BUILD.md)). Running homebrew requires custom firmware,
which violates Nintendo's terms and can get a console banned.

**Official source.** The only official source of this project is this repository: its source code and its releases. I
do not publish ready-made NRO or NSP files, and never anything with game data. Builds, NSP/XCI packages or archives
offered on other sites (ROM sites, file hosts, forums, chats) are not made, endorsed or checked by me, may be modified,
and are not covered by this project; distributing the game's files that way infringes its rights holders' copyright and
is solely the responsibility of whoever does it.

Source code is under the GPL-3.0 license (see [LICENSE](LICENSE)). The SDK changes are under the SDK's BSD-3-Clause
license, and the shader translator changes under MIT. Credits in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
