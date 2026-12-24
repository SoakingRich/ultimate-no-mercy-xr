# Ultimate No Mercy XR

**[Ultimate No Mercy](https://github.com/shadynightinteractive/ultimate-no-mercy) in mixed reality, for Meta Quest 3 and Quest 2.**

Put the ring on your coffee table, stand at ringside at life size, or climb in and fight in first person with your own two hands.

> [!IMPORTANT]
> ## You must bring your own ROM
> **There is no game in this download, and it won't run without one.** You need your own copy of this exact version:
>
> ### WWF No Mercy (USA) (Rev 1), Nintendo 64
>
> - The file can be a `.z64`, `.n64` or `.v64`, or a `.zip` with one of those inside.
> - The game was sold in more than one version. Only the one called **Rev 1** works. Older, European and modified ROMs **will not work**. The app checks your file and tells you if it's the wrong one.

## What you can do

- **Tabletop or life-size:** the ring stands in your real room, and you can walk around it.
- **Fight in first person:** throw real punches, grab with one hand or both, raise your forearms to block, and throw your arms out to taunt.
- **Use weapons:** pick them up, swing them and throw them.
- **Hulk up:** shake both fists to charge up, then pick a wrestler up and throw them.
- **Be the guest referee:** slap the mat to count the pin.
- **Royal Rumble:** get thrown out, and come back as the next entrant.
- **Or just use the controllers:** everything can be played with buttons too.

# Installation

Never installed anything outside the Meta store before? That's fine, just follow these in order. It takes about 20 minutes, and Parts 1 and 2 only have to be done once.

**You need:**

- A Meta Quest 3, 3S or Quest 2
- A Windows PC, Mac or Linux computer
- A USB-C cable that carries **data** (some cables only charge)
- Your phone, with the **Meta Horizon** app you set the headset up with
- Your **WWF No Mercy (USA) (Rev 1)** ROM

## Part 1: Turn on developer mode on your Quest

The Quest only accepts apps from outside the store when this is on. It's free.

1. On your computer, go to [Meta's developer page](https://developers.meta.com/horizon/manage/organizations/create/) and sign in with **the same Meta account as your headset**.
2. It asks you to create an organization (or team). Type any name you like and accept.
3. If it asks you to verify your account, add a phone number or a payment card. You aren't charged.
4. Turn your headset on. On your phone, open the **Meta Horizon** app, go to **Devices**, choose your headset, then open **Headset settings > Developer mode** and switch it **on**.
5. Restart the headset: hold its power button and choose **Restart**.

*Can't see Developer mode? Close the phone app completely and open it again. If it still isn't there, check that you used the same account in step 1.*

## Part 2: Set up SideQuest on your computer

SideQuest is a free program that installs apps on your Quest.

1. Download the **Advanced Installer** from [sidequestvr.com/download](https://sidequestvr.com/download), install it and open it.
2. Plug the headset into the computer with the USB cable.
3. **Put the headset on.** A message asks **Allow USB debugging?** Tick **Always allow from this computer**, then choose **Allow**.
4. Look at the top left of SideQuest. A **green dot** means you're connected.

*No green dot? Try another cable or USB port, then put the headset on again and look for the message.*

## Part 3: Install the game

1. On your computer, open the [**Releases** page](https://github.com/SoakingRich/ultimate-no-mercy-xr/releases) and download the file ending in **`.apk`**.
2. In SideQuest, click the **Install APK file from folder** icon in the bar at the top (a box with an arrow pointing down).
3. Choose the `.apk` you downloaded, and wait for the message that says it's finished.

## Part 4: Copy your ROM to the headset

1. Keep the headset plugged in. If it shows a message about **access to data** or **files**, choose **Allow**.
2. **On Windows:** open **File Explorer > This PC > Quest > Internal shared storage > Download**.
   **On Mac or Linux:** use the folder icon in SideQuest's top bar, and open **Download**.
3. Drag your ROM file into that **Download** folder.
4. When it has finished copying, unplug the cable.

## Part 5: Play

1. In the headset, open your app **Library**. Use the filter or search box at the top to find **Unknown Sources**.
2. Open **Ultimate No Mercy XR**.
3. The first time, it says **Choose your game file**. Press **Choose a file** and pick your ROM.
4. When it says the ROM is ready, press **Play**. The first start takes a little longer.

That's it. From now on it goes straight into the game.

### Extra wrestlers (optional)

If you also own **WCW/nWo Revenge (USA)** or **WWF WrestleMania 2000 (USA)**, copy those ROMs over too. Choose them on the same **Choose your game file** screen **before** you press Play, and their wrestlers and arenas are added.

### Good to know

- The game keeps its own copy of your ROM, so you can delete the one in **Download** afterwards.
- **Uninstalling the game deletes your saves.**

# Controls

![What each button on the Quest controllers does](docs/images/controls.svg)

**Click the left stick in** to open the VR menu. That's where you choose how you see the ring, switch on first person, and change everything else. Click it again, or press **B**, to close it.

## Fighting with your own hands

In the VR menu, set **View > View mode** to **First person**, then **First person > Fighting** to **Fists**. Now your hands do the work:

| Do this | To |
|---|---|
| Punch gently and touch him | Hit him with a weak strike |
| Punch hard | Hit him with your strong strike (it's a different one for each hand) |
| Punch while running | Do a running attack |
| Squeeze **one grip** on his head or chest | Start a weak grapple |
| Squeeze **both grips** on him together | Start a strong grapple |
| Swing a hand while you're holding him | Do a move. Each direction is a different one |
| Raise both forearms in front of your face | Block and reverse |
| Put both hands in the air, or both arms out wide | Taunt |
| Squeeze a grip next to a weapon | Pick it up. Swing to hit, let go to drop or throw it |
| Shake both closed fists for about 3 seconds | Hulk up |
| Slap the mat next to a pin, as guest referee | Count |

Your hands change colour to show what's going on: **red** means a punch won't count right now, **blue** means you're blocking, and **gold** means you're in a grapple.

**Hulked up?** You have 10 seconds. Squeeze a grip on him, lift him, and let go as you swing to throw him. You get one throw.

The buttons in the picture still work in first person, so use those to walk, run and pin.

**[The full guide](exe/WWFNoMercyRecomp/README-XR.md)** covers every view and setting.

---

*An unofficial fan project. Not affiliated with or endorsed by Nintendo, THQ, WWE or AKI Corporation.*
