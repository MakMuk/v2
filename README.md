# Line Art Importer (Geode, GD 2.2091)

## Build it
**Easiest (no tools needed):** push this folder to a new GitHub repository, open the
*Actions* tab, wait for *Build Geode Mod*, and download *Build Output*. It contains one
`.geode` file for Windows, macOS, Android and iOS.

**Locally:** install the [Geode CLI and SDK](https://docs.geode-sdk.org), then:

    geode sdk install
    geode sdk install-binaries
    geode build

Copy the `.geode` file into your `geode/mods` folder. Change `id` and `developer` in
`mod.json` to your own name first.

## Use it
Editor → **Art** button (with the edit buttons on the right) → *Choose File* → *Place*.

## Color fill
- Flat areas are filled with their own color. Each color takes a free channel, counting down
  from 999 (black and white use 1010 and 1011). Change a channel to recolor all its areas.
- Big areas go down first and run underneath smaller ones, which keeps object counts low.
- Layers: white card on B3, fills on B2, lines on B1.
- Undo removes the objects. The channel colors stay, and a re-import reuses them.

## GIF notes
- **Spread out GIF frames** (on by default): each stored frame has its own spot in a 5-wide grid
  about 60 blocks above the art, in play order (left to right, top to bottom). A spot holds what
  changes in that frame; the unchanging part stays with the art. The last spot is empty because
  that frame starts on screen.
- With it off, the frames are stacked in one place 200 blocks up.
- Stored frames are moved by exact amounts. If you move one by hand, move its move triggers'
  values to match, or move everything together.
- Keep the trigger at the very start of the level: it starts the loop.
- Right after placing, everything except that trigger is selected, so you can move the art,
  hidden frames included, as one piece.
- Playtest to see the animation.

## Publishing
This code was written by an AI. Geode's Index rejects mods that are mostly AI-generated, so
treat it as a personal, local mod.

## Tuning
| Problem | Setting |
|---|---|
| Too many objects | lower *Detail*, *Object limit* or *Max fill colors*, raise *Simplify* |
| Photo GIF looks blocky | turn off *Color fill* or raise *Object limit* |
| Only want line art | turn off *Color fill* |
| Lost small features | raise *Detail* |
| Photo too black | lower *Dark fill* |
| Photo missing edges | raise *Edge sensitivity* |
