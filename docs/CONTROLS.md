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

## Older keys.ini files

v0.10.28 changed the defaults (before: Left Mouse was Square, Left Shift shouted, F braced, Q put the camera behind, C opened the
map, V pressed L3 and R3). The first start with this version changes the lines of keys.ini that were still at the old defaults
and adds `keys_version = 2`; a line you had changed stays as it is. Delete keys.ini to get every default back.
