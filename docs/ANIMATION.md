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

**Every character** (v0.10.22): the layers are no longer the player's alone. The bones of any model are read for their roles
(the hips: the first bone with three or more children; the spine: up from there; the chest: the spine bone the arms hang from; the
head: the spine's end; the legs: the hips' two longest chains; any other chain from the hips or the head: a hanging chain). The
characters within 12 m (up to 24, nearest first) get breathing, a slow shift of weight, a look at the player when he is close
(2.5 m) and in front of them while they stand, and springs on their hanging chains (skirts, coat tails; hair, when the model has
hair bones). The player gets the full set when his model has the heroes' 48-bone layout, and the reduced set above when he plays
someone else. Seen in scene 21: the heroes 48 bones (6 chains), the office women 25 and 27 bones (4 skirt chains), the guests 20
bones (no chain); 11-bone models (no head or arms found) are left alone.

**v0.10.24, more of the body**: the upper body gives a little with each footfall and landing (a spring on the chest pushed by
the hips' up and down change of speed), on the hero and on every character near; the hero's wrists (bones 19 and 26) shake finely
when cold, hurt or out of breath, and his fingers (20 and 27) fidget a little while he stands; the other characters breathe faster
after running, are hurt and cold from their own health and temperature (+0x368, +0x36C, +0x370: a hunch, the head down, a
shiver), and their arms come round a little after their body in a turn. **No model has breast bones** (the women's 48, 29 and 25
bone trees: the chest's only children are the neck and the two arms), so the chest cannot move on its own without new bones in
the models; the footfall spring moves the upper body as a whole.

**The models of the banquet hall** (v0.10.23, `PS2_ALL_BONES_LOG`): the player (48 bones, the heroes' layout: hips 4, spine 5,
chest 6, head 7, six coat-tail chains of three on the hips); a woman with 48 bones in another order (hips 3, spine 4, chest 5,
head 6, legs 7-14, arms 15-28, six skirt chains of three, 29-46, and **bone 47 on the head**, 0.11 m above it: her hair's); men with
32 bones (three single bones on the hips), 29 bones (two short chains in front), 24 bones (two or four hanging bones) and 20 bones
(none). The head is the spine's bone just above the chest; v0.10.22 took the spine's end, so on that woman it turned her hair
bone instead of her head. Her bone 47 now springs as hair.

**Hair**: Joshua's hair is part of the head's mesh, with no bones of its own, so it cannot swing without changing the model. Any
chain hung from a head bone is treated as hair (a softer spring, pushed by the head's turns): the characters that have one get it
with no further change. None of the models seen so far has one; a recording with Stephanie (playing her, or near her) will show
whether hers is made that way.

**v0.10.37: the bodies read right everywhere, and more to the cloth and the soft parts**

- **Fixed: above 10 m nobody had body language.** A model's roles were read only once its bones looked built (their heights
  spread over 0.3 to 10 m), and the bones left at the model's origin were counted: on the bridge (14.7 m up) every model looked
  unbuilt for good, so every character there lost the breathing, the skirts' and coats' springs and the soft regions. The bones at
  the origin are no longer counted.
- **Fixed: the roles from the tree, not from "up".** The spine was the hips' child highest up, the head the spine's next bone: a
  hero wading or crouched (the flooded hall) had his head taken for an arm and the partner no spine at all. Now: the hips are the
  bone with three or more children one of which leads to the chest; the chest is the first bone along it with three or more
  children; the head is the chest's child with the smallest subtree (an arm has five or more bones). Checked on the bridge, the
  flooded hall and the station: the heroes hips 4, chest 6, head 7; Stephanie hips 3, chest 5, head 6, six skirt chains and her
  hair bone.
- **The coat tails and skirts** (the hero's six chains and every character's): each chain is now moved by the acceleration of its
  own top bone, not the hips': a turn on the spot swings the tails behind the turn, a spin flares them out (the pull toward the
  middle at the chain's top), as the physics of a pendulum hung from a moving point. The thigh on the chain's side kicks a front
  tail forward as it swings forward and a back tail back (only the swing: the thighs' slow mean is taken out, so sitting or
  crouching does not hold the hem out). Soaked (the hero's wetness) the cloth swings 40 % less and settles sooner (more damping).
  Standing, a slow breath of air moves each chain a little, each at its own time.
- **The soft regions** (a bust's sides, long hair): gravity as the bone is turned from upright (the model is made upright, already
  hanging): bending over or lying, the bust sags toward the ground and hanging hair falls the way the head is tilted. A bust's three
  directions have their own springs (up and down the softest, about 2 Hz, up to 3 cm; side to side the stiffest, 2.8 Hz, 1.6 cm; in
  and out between) and the two sides are a few per cent apart, so after a few swings they move out of step instead of as one block.
  The region reaches 11 cm (was 8.5) and takes the torso's vertices on other bones too (at half): the women's models are low
  (Stephanie's side of the bust is one point; the ring round it, 7 to 9 cm away, is on the spine) and the ring now follows a
  little, so the point no longer moves alone.
- Checked with the hero running and turning on the bridge (`PS2_CLOTH_LOG=1`): the tails trail by up to 0.2 radians running,
  swing forward when he stops, and the thigh's kick shows on the tail on its side; Stephanie, sitting, keeps her skirt as the game
  poses it.

**Soft regions** (v0.10.26): a bust's sides and long hair cut into the head's mesh swing on springs, by moving their vertices in a
per-character copy of the model's data (docs/MODELS.md, "Soft regions"): adult women whose models show a bust (two lobes at
the chest) or are listed, and any model with hair hanging below and behind the head. With Body language.

## The faces (v0.10.66)

**Found: the game's heads have expressions of their own**, and the note in v0.10.65 (faces of six to eight points) was wrong: it looked at
the bodies' files. A head is its own model (`IMD\CHR\*\PARTS\PARTS_*_HEAD_*.IMD`), and the part of the face that moves is a second kind
of piece, header **0x6C** (docs/MODELS.md): each vertex holds a place and a normal for the face at rest and for up to six shapes.

| Shapes | Heads | In order |
| --- | --- | --- |
| 5 | the heroes, the partners, named people (23) | brows down, eyes shut, brows worried, mouth wide open, mouth half open |
| 4 | the chef | the same with one mouth |
| 3 | nine | eyes shut and two of: brows down, brows worried, mouth |
| 2 | one | eyes shut, mouth |
| 1 | everybody in a crowd (64) | eyes shut |
| 6 | the scenes' heads (`_H`) | the mouth's vowels; the scenes move them, left alone |

The program's names for the heroes' say the same (`..._morph_angry`, `_eye`, `_sad`, `_suprise`, `_shut`). Before a piece is drawn the game
sends VU1 eight weights (UNPACK V4-32 x2 to 0x5C), the face at rest first. It has eighteen expressions a person (record +0xBE4, a motion
each; 0x143690 and 0x1439D0 start one; +0xBD0 / +0xBDC the one shown), which events set; while playing nearly everyone has number 1, at rest
with blinks (0x143470, the wait at record +0xBE8).

**What is added** (runtime/src/faces.inc; with Body language): the weights are given values on their way to VU1, for the person whose head
bone lies where the packet's matrix puts it. The mouth follows the line spoken (half open, then wide), the breath when out of it, and
chatters in the cold; the brows come down with effort, pain and a shout, and lift with cold, worry, a start and a question; the lids narrow
with pain and cold; at rest a little of each comes and goes, each person at their own time. Where the game gives a face an expression, its
own is shown and ours fades out. A face that has not blinked for five seconds blinks.

**Found on the way: nobody was ever cold or hurt.** The health (record +0x368 of +0x36C) and the body temperature (+0x370 of +0x374) are
floats, and Body language read them as whole numbers: the shiver, the hunch, the hanging head, the chattering teeth and the partner's
worry never came. They do now.

Settings > Debug > Faces: off / on / each in turn (every shape for a second). Tests: `PS2_FACES=0|1|2`, `PS2_FACE_LOG=1`,
`PS2_FACE_WATCH=1` (the game's own weights, nothing changed), `PS2_LOOK_FACE=CHARACTER,BONE,METRES` (the camera held before a face; -1,8 the
player).

## Next

Feet on slopes, the other characters; new clips
(the animation format, retargeting to these bones).
