# The camera (US program, SLUS-21501)

What is known of Raw Danger's camera, from the work on the orbit camera and the fixed cameras (v0.9.0). Addresses are the US
program's; the Japanese one has the same code elsewhere.

## Camera blocks and modes

- One block of 0x490 bytes per camera mode: `0x5FD7D0 + mode * 0x490`. The active block's address is in the word at
  `0x48F4E0` (gp - 0x4990); its mode at block + 0x3EC.
- `0x17F610` switches the mode (a0 the mode, f12 the blend time): it copies the old camera's place and axes into the new block
  and makes it the active one. `0x17FF30` sets every block up at the start of a map (it calls 0x17F610 for modes 0 to 21).
- `0x17C250` runs the active camera once a frame (a jump table at 0x457660 on the mode); it is called from `0x17C9B0`.
- Modes with a parameter block (0x3A8D40 + mode * 80): 0 (the follow camera), 1 (the first-person view), 16, 17, 19 (wider
  follow cameras). Mode 10 is a camera whose place the map's data or a cutscene sets: the cutscenes' shots (0x17A340, called from
  0x17A4EC) and, the user reports, the fixed views of some places. Mode 9 and 13 are set by 0x158640 (a map's start).

## The follow camera (mode 0)

- `0x177410` -> `0x176F70`: the right stick. a1 = 1 / 0 axes read with 0x2DAB80; the turn (f22) is -stick x times
  (camera + 0x2C) degrees per step, plus the mouse's turn at 0x7F10 ([Direct mouse look]), turned round the pivot (+0x310) with
  sin / cos (0x2D7B70, 0x2D7D00). The up / down step is f20 = stick y * 0.2 when +0x3C4 is set.
- The height step (0x177270 to 0x177348): +0x35C (the "height", limited by +0x14 and +0x18: 2.5 and 6.5), the nearest and the
  farthest distance along the ground (+0x360, +0x364: 5 and 6) all grow by the step, the camera slides back along the ground by
  it, and the look-at offset (+0x3B8) grows by 1.2 times it. So up / down is a zoom as much as a tilt.
- `0x177440` the follow itself: the camera is put `BASE + LOOK` over the pivot (y points down: camera y = pivot y - (+0x354 +
  +0x3B8) + +0x358), with +0x354 = +0x10 (0.4) times +0x370; that height is stopped at -0.4 under the pivot (0x17754C, moved to
  -12 by [Free camera tilt]); +0x358 keeps it under ceilings. Along the ground it stays between +0x360 and +0x364 (times +0x368).
- Places: +0x160 the camera (the one the picture is drawn from, also at +0x90 in the view matrix), +0x310 the pivot (the follow
  point, 1.5 over the hero's feet), +0x260 to +0x2A0 the camera at the last mode switch, +0x450 the zoom factor (the field of
  view: the screen distance is 768 times it), +0x448 non-zero while the game animates a zoom.

## The first-person view (mode 1)

Triangle switches to mode 1 (block 0x5FDC60) while held; it looks round with the LEFT stick (right turns right, up looks up),
not the right one. The mouse pushes the left stick there (PS2_MOUSE_LOOK_FIRST="48F4E0=5FDC60", v0.9.1).

The step (v0.10.24, `0x176860`): f22 = +0x2C (degrees a step) in radians; the stick's axes 3 (up / down) and 2 (left / right) are
read with 0x2DAB80 into sp+0xB0 / sp+0xB4, multiplied by f22 and a sensitivity row (0x3A8490 + (gp-0x49A8 & 3) * 16) with VU0
and stored back (`sqc2` at 0x176948): this step's pitch and yaw in radians (full tilt: 2 degrees a step; right and up are
positive). The pitch is stopped so the view stays between +0x30 and +0x34 degrees (the present pitch from +0x1B4), the view
direction (+0x190 / +0x1A0 / +0x1B0) is turned with 0x32A990 (axis and angle) and 0x32A490, the yaw is made again with atan2 from
+0x1B0 / +0x1B8 into +0xE4 (and +0x3DC), and the player's facing (character +0x94) takes it. Nothing eases the turn: the step's
angle is the stick's, so the view starts and stops at full rate. [First-person look] (v0.10.24) makes the load at 0x17694C a host
call (205) that eases the pad's angles over about a tenth of a second and adds the mouse's turn there, as far as it moved.

The hero in this view (v0.10.32): the first-person state 0x1548B0 writes 0 to his fade (character +0x10C, 1.0 drawn) every step
(`sw zero,0x10C(v0)` at 0x1548D8, in the slot of the call to 0x15EE70), just before its camera step 0x176620; leaving the view
(0x154658) puts 1.0 back. Mode 1's block has the follow camera's zoom factor at +0x450 (1.0: 58 degrees across at 16:9).

## What the PC version adds

- Orbit camera (v0.9.0, `[Orbit camera]`, engine host call 200 at 0x177270, `PS2_CAMERA_ORBIT`): the step turns the camera round
  the pivot by writing the follow's own words (height over the pivot through +0x3B8, both ground distances), keeping the distance.
- Fixed cameras off (v0.9.0, `[Free camera everywhere]`, host call 201 at 0x17C9B0, `PS2_FREE_CAMERA`): with the setting on, mode
  10 while playing (scene word 0x48F488 = 21) and with no cutscene bars drawn for a second goes back to mode 0 through 0x17F610.
  Checked: the tutorial's cutscenes keep their shots. Not checked yet: a place with a fixed camera while playing (none was at hand
  in the saved states).
- Head follows camera (v0.9.4, `[Head follows camera]`, host call 202 at 0x323EA4, `PS2_HEAD_FOLLOW`): see below.
- Looking up (v0.10.4, `[Orbit camera]`, host call 203 at 0x17DC88, `PS2_CAMERA_FRAME`): during play the camera is made once a
  step in 0x17DC80; its first call (0x17DC88) is the camera's step 0x17D210, which leaves the direction looked in at +0x1B0 (a
  unit vector, y down), and the view matrix is then built from that direction (0x32A890 / 0x32A490). The host runs the step and,
  while the orbit is at its lowest and up is still held, tilts +0x1B0 up (to about 85 degrees over the horizon) by a lift that
  grows while up is held and goes back first when the stick turns down. Only the follow camera (mode 0) with no cutscene bars
  for a second. (v0.10.0 raised the point looked at, +0x310, after the step: too late, the direction was already made.)
- Field of view (+0x450), free tilt (the -0.4 stops), direct mouse look (0x7F10): v0.8.x. v0.10.4: the setting is in degrees
  across the picture (the PS2's: 58 at 16:9, 45 at 4:3), 45 to 110.

## The hero's head

- A model is a list of bones: the character's model at +0xF0 (a header whose +4 is the first bone), each bone 0xF0 bytes: +0 the
  parent, +4 the next bone, +8 a "built" flag, +0x10..+0x40 the world matrix (rows: the axes, then the place; y points down),
  +0x50..+0x80 the local matrix, +0x90 the animation's angles, +0xA0 the place, +0xB0 the scale.
- The animation (0x324ED0, about every third frame) writes the angles; 0x323B64 makes the local matrix; `0x323E40` clears the
  flags and builds each bone's world matrix in list order with `0x323FB0` (parent first, then parent x local).
- Both heroes: bone 7 is the head (4 the hips, 5 the spine, 6 the chest, 7 the head with no children; 16 and 23 the arms). Its
  world axes face -Z when the hero faces -Z.
- The PC version's call (202 at 0x323EA4) builds the bone as the game does, then turns the player's head about the world's up
  axis by the difference between the camera's heading (+0x160 to +0x310) and the head's (its -Z axis), clamped to 60 degrees and
  faded out when the camera is in front of the hero, and about its own side axis by half the camera's pitch (at most 20 degrees),
  eased by 12 % a build. Only with mode 0 while playing and no cutscene bars.
