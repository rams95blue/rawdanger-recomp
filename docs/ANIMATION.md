# The hero's animation (v0.9.7)

How Raw Danger animates its characters, and what the PC version adds. Addresses are the US program's.

## The game's animation

- The whole game steps 20 times a second: every third frame the animation (0x324ED0) writes each bone's angles (+0x90),
  0x323B64 makes its local matrix (+0x50..+0x80), and 0x323E40 builds the world matrices, bone by bone in the model's list,
  with 0x323FB0 (world = parent's world x local). The picture is drawn from them the same step.
- The bones (both heroes): 4 the hips, 5 the spine, 6 the chest, 7 the head, 8-11 and 12-15 the legs (hip, knee, ankle, toe),
  16-22 and 23-29 the arms (collar, shoulder, elbow, wrist, hand...), 30-47 hanging parts (the coat's tails, the skirt), in
  threes. y points down.

## What the PC version adds

The call to 0x323FB0 goes through the engine (host call 202, `[Head follows camera]`), which for the player's bones:

| Layer | Where | How much |
|---|---|---|
| Smoothing | Every bone, before its build | A local turn that jumps more than 23 degrees in one step goes half the way each step |
| Breathing | The chest | About 1 degree, every 4.2 s standing still (every 2.6 s when cold), smaller when moving |
| Wet hunch | The spine and the chest | Up to 3 and 3.5 degrees forward as the clothes soak (eased over a few seconds) |
| Shiver | The chest | About 0.7 degree, quick, as the body temperature falls below 24000 (of 30000) |
| Lean into turns | The spine | Up to 8 degrees toward the inside of a turn, by turn rate x speed |
| Weight shift (v0.10.0) | The spine | About 1.4 degrees side to side every 7 s, standing still |
| Coat and skirt sway (v0.10.0) | The first bone of each hanging chain (30, 33 ... 45) | A spring each (about a second, settling): the hem trails behind when moving off and swings forward when stopping, out in turns |
| Out of breath (v0.10.21) | The chest, the spine, the head | Running over 2.5 m/s builds it (full in about 8 s), standing or walking lets it go (about 12 s): breaths come faster (down to every 1.3 s) and deeper, the head and the spine lower a little |
| Shoulders (v0.10.21) | The collarbones (16, 23) | They rise with each breath (more out of breath) and are drawn up when cold |
| Hurt (v0.10.21) | The spine, the chest, the head | Health under half its most: a hunch (up to 3 and 3.5 degrees) and the head down (up to 7 degrees), breathing heavier |
| Carried on (v0.10.21) | The spine | A spring pushed by the change of speed: a stop tips the upper body forward (up to 5 degrees), a start back, then it settles |
| A glance (v0.10.21) | The head | Standing a moment, the head turns toward the nearest character within 3.5 m in front of him (three quarters of the way, up to 57 degrees), and back as he moves on |
| The head's wandering (v0.10.21) | The head | Standing a while, a slow drift of about 2 degrees |
| Coat and skirt, follow-through (v0.10.21) | The two lower bones of each hanging chain | Each a spring after the joint above, later and looser: the hem whips, then settles |
| Head follows camera | The head | docs/CAMERA.md |

The chest and the spine are turned in the world after they are built, about their own joint, so the head and the arms built
after them follow. Only while playing with the follow camera; cutscenes and the first-person view are as the game makes them.
Settings > Controls > **Body language** (v0.10.21, before: Livelier hero; keys.ini `anim_layers`); Settings > Debug > the layers' size (x4, to see them).

**Hair**: the heroes' hair is part of the head's mesh, with no bones of its own (the 48 bones above: no chain in the hair), so it
cannot swing without changing the model; the hanging chains' springs move whatever hangs on bones 30-47 (a character whose hair
were made on them would get it).

## Next

Feet on slopes, the other characters; new clips
(the animation format, retargeting to these bones).
