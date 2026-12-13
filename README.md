# GrassCollisionNG (v0.1, untested in game)

Makes grass bend away from the player and NPCs, with no ENB and no Community Shaders.
Written for Skyrim SE/AE (built for 1.6.1170), as an SKSE plugin.

## Needs
- SKSE64 for your game version
- Address Library for SKSE Plugins (the one for 1.6.1170)

## Build it (no Visual Studio needed)
1. Create a new empty GitHub repo and push this whole folder to it.
2. Open the repo's **Actions** tab, wait for the "Build" run to finish (the first run takes a while).
3. Open the finished run, download the **GrassCollisionNG** artifact, unzip it.
4. Drop the `Data` folder's contents into your mod manager as a new mod (or into the game's Data folder).

## Test it
Walk through tall grass in an exterior. Then look at
`Documents\My Games\Skyrim Special Edition\SKSE\GrassCollisionNG.log`.

A working run contains lines like:
- `hooks installed`
- `camera matrix convention detected`
- `preparing a geometry shader for a grass vertex shader` followed by `ok`
- `grass collision is active`

If the grass doesn't react, or the game crashes, send me that log file.

## Tuning
Edit `Data\SKSE\Plugins\GrassCollisionNG.ini` (radius, push, flatten, which actors count).

## How it works
The game's grass vertex shader is left alone. After it, the plugin inserts a small geometry shader
generated at runtime to match that vertex shader's outputs. For every grass vertex it converts the
position back to world space, pushes it away from nearby actors (roots stay planted, tips move most),
and converts it back.

## Known limits
- Grass shadows and reflections don't bend, only the main view.
- Costs some GPU time in dense grass. Lower `iMaxActors` or `fRadius` if it hurts.
- Grass roots are assumed to be near the actor's foot height, so steep slopes can look slightly off.
- Skyrim VR is not supported.
