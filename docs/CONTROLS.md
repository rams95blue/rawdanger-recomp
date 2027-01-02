# Controls

The default keys, by what Raw Danger does with each button. The button meanings come from the game's own tutorial lines (game
Options, controller type A). Change any of them in the game's **Options > Controls** row, in the quick menu (F1 > Keys), or in
`keys.ini`.

| What | Keys | PS2 button |
|---|---|---|
| Move (full tilt dashes) | W A S D | left stick |
| Camera | mouse (direct mouse look) or I J K L | right stick |
| Act: talk, pick up, climb a ladder, push (hold) | E, Left Mouse | Circle |
| OK in menus; walk while held; let go when hanging | Space, Enter, Left Ctrl | Cross |
| Look first-person (hold; move to look around) | Right Mouse, V | Triangle |
| Shout | Q, Mouse 5 | L1 |
| Brace: crawl, cling to a pillar (hold) | Left Shift, C | R1 |
| Camera behind the hero | Middle Mouse, Z | L2 |
| Map | M | R3 |
| Pause | Esc | Start |
| Select | Tab, Backspace | Select |
| Square / R2 / L3 | F / R / X | |
| Quick menu, save / load state, fast forward, record, key list | F1, F5 / F8, F6, F9, F10 | |
| Picture look, game switches, achievements, map select, full screen | F2, F3, F4, F7, F11 | |
| Noclip on / off, its speed (debug, docs/DEBUG.md) | Ctrl+N, Page Up / Page Down | |

The controller keeps the PS2's layout (A is Cross, B Circle, the right stick pressed in opens the map).

## The first-person view

v0.10.33: the body is on by default. v0.10.34: the head is hidden only once the camera has reached the eye (the camera blends
there in 4 steps; the head went at once, a headless body for a moment), and comes back 2 steps after leaving first person, while
the camera pulls out (`PS2_FIRST_HEAD_DELAY`, steps, default 5).

Hold Triangle (Right Mouse, V) and the left stick or the mouse looks around. Settings > Controls has two rows for it (v0.10.32):

- **First-person view**: how wide it sees, in degrees across (keys.ini `first_person_fov = 90 deg`, the default since v0.10.37, or
  `ps2`: 58 at 16:9, the same as the follow camera's). The follow camera's own width is Settings > Camera > Field of view (also 90 degrees by default since v0.10.37; `field_of_view = ps2` for the game's).
- **Body in first person**: the hero's own arms, chest and legs when you look down (keys.ini `first_person_body = on`). The
  game hides him there; with this on his head is folded away and the eye sits a little forward over his chest. Off by default.

## Driving

The stick steers the taxi from where the car points: how far it leans to a side is how hard it turns (under some 30 degrees: not at all).
(Until v0.10.74 this page said "seen from the camera"; measured, the camera has no part in it.) On the PS2, pulling the stick
back turns the car round; its brake and reverse is Square (F): held, the car brakes, stops, then backs up.

- **Stick back reverses the car** (Settings > Controls, keys.ini `drive_back = on`, on by default, v0.10.32): while driving,
  the stick pulled back (S) is Square, so W drives and S brakes and backs up; the stick's sideways stays (steering while
  backing). `off` gives the PS2's turn-round back. The brake lights come on by themselves while braking and backing up
  (the game's own glow over the lamps), with S as with Square.
- **Rowing** (Settings > Controls, keys.ini `boat_steer = on`, on by default, v0.10.68): W keeps rowing, stroke after stroke, where the boat
  points; A / D turn it (some 45 degrees a second), S rows backwards. The game's own way (off): one press of Cross is one stroke, a held Cross
  is only one, and the stick turns the bow to where it points from the camera. Cross still gives a stroke of its own.
- **Car steering** (Settings > Controls, keys.ini `drive_steer = on`, on by default, v0.10.33; quicker since v0.10.72): W is the gas (the game's
  Cross), A / D turn from where the car points (it keeps turning while held), S brakes and reverses; neither A nor D: straight
  on. `off`: the PS2's way, Cross is the gas and the stick steers. v0.10.74: A and D turn the same whatever the camera does; before, a camera
  still swinging round could take the turn away or double it. A key leans the stick over a quarter of a second.
- **Driving view** (Settings > Camera, keys.ini `drive_view = outside | seat`, outside by default, v0.10.74): X (L3, the left stick pressed) switches
  while driving. From the seat the mouse or the right stick turns his head, and his eyes come back to the road once the car rolls. The
  field of view is the first-person one and 20 degrees more.

## The pause box and the mouse

v0.10.33: the pointer shows over the game's pause box; over a row it moves the box's cursor there, a left click chooses it
(CONTINUE, SETTINGS, CONTROLS, DEBUG, EXIT).

v0.10.36: SETTINGS, CONTROLS and DEBUG open inside the box, drawn by the game: Up / Down choose a row, Left / Right change its
value, Cross picks, Tab / L1 / R1 switch the tabs, Circle / Esc go back to the box. The mouse is not used on these pages yet
(F1's menu takes it).

## Noclip

Settings > Debug or Ctrl+N. While playing, the left stick moves the hero along the camera through anything (**Space** or R1 up,
**Left Ctrl, X** or L1 down (v0.10.37: the keyboard's own up and down keys), L2 held faster, R2 held slower, Page Up / Page Down the
speed). v0.10.37: a scene is told by its cinema bars (drawn in the last second, even when hidden), no longer by the HUD's absence:
a faded or switched-off HUD made noclip take the camera instead of the hero. v0.10.33: while a scene plays the hero is the scene's,
so noclip flies the camera instead, with the same keys, the right stick turning it; when the scene ends the camera is the
game's again.

## F1 and Esc (v0.10.40)

**F1 opens the window's quick menu, everywhere** (v0.10.37 to v0.10.39 opened the game's pause box on F1 while playing; asked:
"F1 should not prompt the in-game menu, for that only Esc"). **Esc** is the pad's Start: the game's own pause box, with its
SETTINGS, CONTROLS and DEBUG pages. The one-time tip "F1 opens the settings" and the "F1 = menu" note over the title stay gone.

In the pause box's pages the mouse works on the page's own lines (v0.10.40): pointing picks a line, a click turns a value one step
(or opens a line that is an action). Before, the pointer went to the window panel's lines, which are not drawn while the box shows
the page, so a click in the box changed an unseen line: mostly the first, the internal resolution ("why the resolution keeps going
to 4x").

## The quick menu (F1) (v0.10.34)

Seven pages, by what you change:

| Page | Rows |
|---|---|
| Display | resolution, window, frame rate and the other picture size rows |
| Picture | look, anti-aliasing, sharpening (3D and 2D), the game's blur and colour pass, ambient occlusion, fog, wet look, wet sheen, livelier animation, black bars, lens rain |
| Sound | volume, reverb, sound quality (HIGH: cubic, ORIGINAL: the PS2's linear), 3D sound (off, wide for speakers, headphones), subtitles, extra voices |
| Camera | field of view, **first-person view** (its own field of view) and **body in first person**, fixed cameras, camera orbit, head follows camera, mouse look, mouse speed and inversion |
| Controls | change keys, keys on screen, car steering, stick back reverses, key prompts |
| Game | the game's switches (voices, textures, films, HUD, live map) |
| Debug | noclip, heal, map select, the developers' menus (docs/DEBUG.md) |

The selected row's line under the list says what it does. v0.10.35: the menu looks like the game's pause box (keys.ini `menu_skin`). v0.10.34: the rows that only the game's own Options screen had (first-person
view and body, car steering, stick back reverses, fog, wet sheen, sound quality) are in F1 too, and the panel is as wide as its
longest row (values were cut off at the right, so some rows looked as if they could not be changed).

**Fixed cameras** (Camera page): ON keeps the game's fixed shots, OFF gives the follow camera everywhere. v0.10.34: switched back
ON in a place whose fixed camera OFF took away, the fixed shot comes back at once (it waited for the next place's camera).

## Older keys.ini files

v0.10.28 changed the defaults (before: Left Mouse was Square, Left Shift shouted, F braced, Q put the camera behind, C opened the
map, V pressed L3 and R3). The first start with this version changes the lines of keys.ini that were still at the old defaults
and adds `keys_version = 2`; a line you had changed stays as it is. Delete keys.ini to get every default back.
