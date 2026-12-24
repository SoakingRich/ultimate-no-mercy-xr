# Ultimate No Mercy in mixed reality (Quest 3, Quest 2, or PC OpenXR)

In a match the ring stands in your room, about a metre across with its barricades, and you can walk round it. Menus, entrances and
everything else are on a floating screen. The health bars and the pause menu float across the ring from wherever you stand.

## Playing on a Quest 3 or Quest 2

You need your own **WWF No Mercy (USA) (Rev 1)** ROM (`.z64`, `.n64`, `.v64`, or a `.zip` with one inside; SHA-1 of the
`.z64`: `91CEE3D096F4A76644D8B35B9AEAD6448909ABD1`). There is no ROM in the app.

1. Turn on [developer mode](https://developers.meta.com/horizon/documentation/native/android/mobile-device-setup/) for your headset.
2. Install the `.apk` with SideQuest or Meta Quest Developer Hub, or with `adb install -r <the file>.apk`.
3. Connect the headset to a PC by USB, allow file access in the headset, and copy your ROM into its `Download` folder.
4. Start **Ultimate No Mercy XR** (library, Unknown Sources). The first time, it asks for your game file: press
   **Choose a file** (it opens in `Download`), pick the ROM, then **Play**. The app keeps its own copy, so you can delete the one in `Download`.

Optional, on the same panel: WCW/nWo Revenge (USA) and WWF WrestleMania 2000 (USA) add their wrestlers and arenas.
They have been tried in the simulator only. The panel shows only while there is no No Mercy ROM, so choose them before you press Play.

**Updating:** install the new `.apk` over the old one. Your saves and ROM stay. Uninstalling the app deletes both.

**Reporting a problem:** say which headset and version you have, and attach the log if you can. Never attach a ROM.

    adb pull /sdcard/Android/data/com.ultimatenomercy.xr/files/game.log

ROMs can also be put in place over adb; the `chmod` lets the app read a folder that adb made:

    adb shell mkdir -p /sdcard/Android/data/com.ultimatenomercy.xr/files/roms
    adb push nomercy.z64 /sdcard/Android/data/com.ultimatenomercy.xr/files/roms/
    adb shell chmod -R 777 /sdcard/Android/data/com.ultimatenomercy.xr/files/roms

## Controls (Touch controllers)

| Touch | Game |
|---|---|
| Left stick | walk (as you see the ring, from any side); move in menus |
| X + left stick | the N64's analog stick (taunts) |
| A / B | A / B |
| Right stick | the C buttons |
| Left / right trigger | L / R |
| Left grip | Z |
| Y | SPECIAL |
| Menu | Start |
| Right grip | pick the ring up and put it down elsewhere |
| Both grips | turn it, and make it bigger or smaller |
| Left stick held in | the VR menu |

## The VR menu

Hold the left stick in for a moment. The match waits while the menu is up. Left stick: choose and change; triggers: other pages; B: close.
Pages (0.26): View, First person (with the ragdoll's settings), Match, Sound & feel, Controls (two pictures: Buttons, and Fists with the gestures). A dimmed
setting does nothing just now, and the line below says why; it can be changed all the same. `b/menupic.cpp` draws every page without the game.

- **View:** on the table, life-size at ringside, or life-size in the ring. Life-size, the right grip pulls the arena along (three
  times as far as your hand) and both grips turn it about you; it isn't resized.
- **First person** (a fourth View): you stand in the ring as your own wrestler, who isn't drawn. The left stick walks him where you
  look, and a real step of more than about 25 cm makes him walk after you. Your view moves only when you walk or run him. When he's hit, thrown or
  climbing it stays where it is; once he's on his feet elsewhere, a fade of about a quarter of a second takes you there. While he's
  thrown about away from you, you can see him. Right grip held + right stick turns you by 45 degrees; both grips turn you freely.
- **Auto-facing** (First person page): turns the arena about you to bring your opponent back in front. Quick turns: a short fade, once
  he's been out of your sight, more than about 43 degrees to a side, for half a second while you look ahead. Smooth: little by little. Off. Never during a
  move or a run, and never because you look away: then it waits till you look ahead again. "Ahead" is learned while you look at him, so following him with your
  own body turns nothing.
- **Fighting** (First person page; Buttons to begin with). Buttons: as before, B strikes and no hands are shown. Fists: your wrestler's own hands and
  forearms are where the controllers are, and reach up to 32 cm further than yours.
  - A soft punch (1.1 m/s or more) counts when the fist touches a man's head, chest or belly as he's drawn: the game gives him its light
    strike's hit at that moment (damage, reeling, staggering, guard, reversal and sound are all the game's own).
  - A hard punch sets off your wrestler's strong strike, whether or not the fist touches. **Hard punch** sets how fast: 3.8, 4.6 or 5.6 m/s.
  - While your wrestler runs, any punch (1.8 m/s forward, or a touch), soft or hard, near him or not, is the running attack: B is held till it starts. Thrown back by the ropes, it comes as he runs on. With the power too.
  - At a man lying on the mat a punch is the game's light ground attack.
  - Red hands: a punch does nothing now (you're held, down, getting up or in the middle of a move, or he can't be hit).
  - Squeezing both grips makes fists and doesn't turn the arena. B still strikes. game.log has a line for each punch and each hit.
- **Guard** (Fists only): both forearms up in front of the face hold the game's block (R). The hands turn blue. Lowering them, or pushing the stick, ends it.
- **Moves done to you** (First person page). Stay put; Diorama (a small ring in front of you while it lasts); Extreme: the view goes
  where your wrestler's head goes till he's on his feet again; Extreme + spin: it turns with his head too. An Irish whip counts as a move for
  both: in Extreme the way he runs is ahead of you, and you're turned round as the ropes throw him back; it lasts till he's on his feet.
- **Target** (First person page, several men): your wrestler goes for the man you look at; of several about as straight ahead, the nearest. The man
  picked flashes. Someone elsewhere (on the floor while you're in the ring) has to be stared at for a second. With "Right stick", pushing it right (C-right) changes him.
- **Left and right** (Fists): a hard left is the strong strike the game has for B with the stick held (slot 0xBC), a hard right the plain one (0xBA).
- **Grapple** (Fists): close a hand (grip) on his head or chest. One hand is the light grapple (A tapped), both the strong one (A held). Strong needs both grips pressed at least 80% in within 0.2 s; a hand only resting on its grip doesn't count (0.26). game.log has how far each was pressed. While you have
  hold of him, swing a hand up, down, left, right or straight to do a move: the right hand is A, the left B, with that direction.
- **Hulking up and the ragdoll** (menu > First person > Ragdoll power; all of it needs Fighting: Fists, from 0.26). Everything above stays as it is; the power adds grabbing men yourself.
  - *Hulk up* (the default; needs Fighting: Fists): close both fists, no weapon in hand, and shake them quickly, strokes under about 35 cm. About 3 seconds fills it, faster if you shake harder. Rings start to glow round your arms, the controllers rumble more and more and a hum climbs. Stop and it drains; a hit costs 30% of it. While you shake, nothing counts as a punch, a grab, a guard or a taunt.
  - Full: bright gold rings, a choir, and ten seconds of power. The time stops while you hold a man or can't act; the rings flicker for the last 3 seconds. One throw uses it up. Putting him down gently, or punching, doesn't.
  - Grab: close a grip on any part of a man (a tick says it's in reach; a hand that holds him is gold). Only that part goes loose and his legs hold him up. Led gently he comes along; yanked, or pulled too far off balance, he falls.
  - Lift: raise the hand about 25 cm, to above your sternum (about 42 cm under your eyes). An arm has to be pulled straight first. His legs hang stiff unless you hold one. Pulling one leg up about 35 cm tips him over.
  - Throw: let go while the hand is moving. *Throws* sets how far he flies, *Getting up* how he's pulled back onto his feet. The ropes throw him back, or he goes over them.
  - Punches with the power: soft ones are the game's own, as always. A hard one (the **Hard punch** speed) has to touch him, with fist or forearm, and drops him limp. Running, a punch is the running attack instead, but an arm held out to the side drops him (a clothesline) and reaches 15 cm further.
  - Blows hurt you but don't stagger you (`arcade_xr_hulked`: states 45, 51 and 53 end as they begin). Grapples still work on you. Only by hulking up, not in *Always*.
  - Damage is real stamina: 9 for a punch that drops him, up to 14 for a landing.
  - Pin: with him down, stand beside him and press the left trigger, with or without the power. The more he's hurt, the longer he lies there and the harder it is for him to kick out.
  - With the power the grips don't take hold of the game's grapple (A still does), and the right stick sideways turns you without the grip.
  - Out of the ring: he gets up on the floor and climbs back in. In a Royal Rumble, lying on the floor outside puts him out, and the next man takes his place. All six men in the ring can be handled (only the first four up to 0.21). Nobody else can touch a man you're holding.
  - *Always*: the power without shaking. *Practice (nobody fights)*: and nobody fights back, for practice; it goes back to *Hulk up* after the match. *Off*: none of it.
  - He still goes through posts, steps, other men and himself.
  - The game leaves the mark of an Irish whip (+0x86 & 0x20) on a man after it, till he next runs: it only means something in states 3 and 4 (up to 0.22 it switched the power off for good).
  - In the code: `hulk_step` (the shaking, the charge, the time), `play_power`, `find_halos` / `draw_halos` with `arcade_view_halo.vk.hlsl` (the rings), `arcade_xr_hum` (the sound, made in `arcade_xr_sound.cpp`). `NM_XR_HULK=5` gives the power every 5 seconds, for tests.
- **How the ragdoll works:** a man being handled is taken from the computer and given a controller that isn't there (`play_men`, `play_deaf`: the match reads 0x80189D10, and 0 there is all the controllers at once, so he'd copy you), so he stands. His number in the match's set-up (0x8054B7A0) must be left alone: a Royal Rumble sends its next man only to a place that says the computer's there, so up to 0.21 each man you threw out closed his place for good. Taken hold of, a man is 15 stiff parts with joints (`arcade_xr_doll.h`, its own physics; `b/dolltest.cpp` tries it without the game), and what the game draws him from is moved to where they are (`find_puppets`, `play_draw`). Held or hit on his feet he's BRACED: muscles pull each part to the game's pose, weaker near what's held or hit (`strength`), his place follows when he's pulled off balance (`play_place`), and past a limit he goes limp. Only a hard punch, with the power, is a ragdoll's blow, and always drops him; the game takes the damage and plays the sounds in `arcade_xr_doll_hurt` (lifted.cpp). Lying still he's pulled back into the game's pose. The game is told what to do with him through `doll_order` / `arcade_xr_doll_wants` (lifted.cpp, on the game's thread): held or getting up he stands (state 1) where nobody can touch him; lying still he lies there for the game too (state 49), in the ring or out, and once it does something to him there (a pin) he's the game's again. Off, the match goes on.
- **Guest referee** (first person, Fists): by a pin, a slap of the mat counts a beat. `ref_step` finds the slap (the hand comes down at 1.1 m/s or more and reaches the mat, or stops or turns back below 0.55 m over it, then has to be lifted 7 cm); `try_c_left_action` sends him down to it, and `wrestler_state_166_partner_save_166` counts at once instead of on the animation's 5th picture. The pin is his target meanwhile (`look_step`). Sent down by a slap (`xr_sent_by_slap`) he skips getting down (phases 0 and 1), so the first slap counts at once too, and slaps count a pin on the ropes; C-left calls the rope break. How near the pin is goes by the bodies (+0x120), since the men's places in their records (+0xFC) can be 2 m off during a pin.
- **Taunts** (first person): both hands in the air over your head, still or waving, or both arms straight out to the sides. X held + left stick still does all four.
  A closed hand never punches softly: it takes hold when it gets to him. A touch slower than 2.6 m/s is a punch only when the hand comes back: one that stays there is reaching for him. A fist faster than the hard punch speed still punches hard.
- **Weapons** (Fists): stand beside one, arm hanging, and close the hand (a tick says it's in reach); it stays in that hand while the grip is held. Let go to drop it, or throw it. It hits by touch: above 2.2 m/s at its far end the game's weapon swing, above 1.7 x the hard punch the one that knocks him down. Swung down at a man on the mat: B. Outside, a hand closed at the crowd's wall pulls one out (always, where the game rolls for it). No guard and no hard punches while armed (R or L would drop it). Menu > Match > Weapons > In the ring: three on the mat at the start, and no disqualification for them.
- **Return as next RR Entrant** (menu > Match, any view): the first controller lets go of a man thrown out, before the game asks whether the match is over, and takes the next one to walk in. Off, or no one left to come: as the mod's RUMBLE CONTINUE (F2) says. A Team Battle Rumble and a REMATCH are set up as any other (`arcade_xr_rumble_set_up`, lifted.cpp).
- **Forearms up** (Fists) blocks and reverses at once: R held with L pressed afresh 5 times a second (not beside a man on the mat). While a man within 2.2 m goes for a hold, L alone: the stance that shoves grabs off.
- **Gold hands** (Fists): your grapple is on, from the grab through the hold to the end of the move. When your wrestler is drawn, his own hands are gold.
- **Your own grapple is always drawn** (first person), whatever "See your wrestler" says: from inside him all but his head. Both controllers buzz as he gets hold.
  A grab by hand is light or strong as soon as the hands say so (the second hand within 0.2 s), not by how long A is held.
- **Several opponents**: with Target on "Who you look at" the arena never turns by itself while you're on your feet. After a fade it turns only if your man would be out of sight.
- **See your wrestler** (First person page): how far your head must be from his before his body is drawn (Near 35 cm, to begin with, Medium 55, Far 80; further while he walks or runs).
- **Auto resolution** (View page): lowers the sharpness (to 60% at least) only while the graphics can't keep up, and raises it again.
  Picture quality is the most it goes back to. game.log has the graphics' time for a picture and the width drawn.
  A Quest 2 (its graphics are an Adreno 650) starts at 75% (0.24, not yet tried on a real one). game.log names the headset. To try it on a PC: `NM_XR_QUEST2=1`, with
  `NM_XR_SLOW=85` to count the graphics' time that many times over.
- **Wrestler Entrances** (Match page): 3D, the set and ramp stand in the room (on the table, or life-size with you by the end of the
  ramp in every other View), or on the screen as before.
- **Arena** (View page): how much of the arena is drawn. Its edge fades softly, and is square.
- **Picture quality:** lower is faster.
- **3D sound:** the game's finished sound is placed at the ring (all of it together: the game doesn't give out each hit on its own).
- **Vibration:** the game's own Rumble Pak signals, at the strength you choose.
- **Keep Gameplay during RR Entrances** (Match page): the match goes on while a new man runs in, or stops as in the original.
- **Controls:** a picture of what each button does.

The choices and the ring's place are kept in `xr_settings.txt` in the game's folder. The place is kept against the headset's play
area: if that is drawn anew, or the ring would be over 3 m away, it starts in front of you.

A match for one player: in Multi Play, PLAYER tab, choose "1P vs CPU" (the game starts at "1P vs 2P").

## Building

The options are in `CMakeLists.txt`: `ARCADE_XR=ON` for the OpenXR build, `ARCADE_SDL2_SOURCE`, `ARCADE_OPENXR_SDK` and
`ARCADE_VULKAN_HEADERS` for those sources, `ARCADE_FFMPEG_NONE=ON` where there is no FFmpeg (Quest). `RecompiledFuncs/` must be
made from the six-man engine's ROM, as for the desktop build. The shaders need a `dxc` that can write SPIR-V.
For the Quest, configure with the NDK's toolchain file (`arm64-v8a`, `android-29`), build `NoMercyRecompiled`, then:

    quest\build_apk.ps1 -Build <cmake folder> -GameFiles <unpacked Windows release> -Out UltimateNoMercyXR.apk

It signs with a debug key it makes, and stops if a ROM is among the files. An app to publish is then signed with your own key:

    quest\sign_release.ps1 -Apk UltimateNoMercyXR.apk -Out UltimateNoMercyXR-release.apk -Key <a .keystore outside this repository>

Built with SDL 2.30.6, OpenXR-SDK 1.1.65, the Vulkan headers 1.3.275 and NDK 28.2.13676358. `tools/xr_icon.py` draws the icon.

## Settings (environment variables, for a PC)

`NM_XR_X/Y/Z` (metres), `NM_XR_SCALE` (metres per game unit, 0.00075), `NM_XR_YAW`: where the ring starts (instead of where it was left). `NM_XR_RES`: resolution scale. `NM_XR_PROBE=1`: measurements in the log.

## Not done

- The Titantron's own sign shapes aren't drawn, and HD texture packs aren't used.
- The Quest build plays no videos (no FFmpeg).
- The crowd are flat pictures facing the game's own camera, so from some sides you see them edge-on.
- In Life-size the crowd and textures are the N64's own, seen close up.
