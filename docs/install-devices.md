# Installing on the iPad, iPhone and Apple TV

## iPad

After the Mac install (the iPad build uses the game's code it translated),
with the iPad connected:

```bash
./install-ios.sh YOUR_TEAM_ID
```

`install-ios.sh` builds the iPad's libraries (SDL3, FFmpeg, glslang,
SPIRV-Cross), makes a signing profile with those capabilities, builds the app
with its icon and installs it, then copies the game's files (15 GB) into it
over the cable, and your mods if you have any on the Mac.
The first run takes about 40 minutes.

Then open **Liberty Pro Max** on the iPad, check the settings, press
**Play**. The defaults are 1792×1344 with SMAA at 60 fps; the game's own
graphics menu decides the rest: lower its view and detail distance if busy
streets drop below 60. **Frame limit** is 60, 40, 30 or Off; Off leaves the
pace to the screen, up to 120 fps on a 120 Hz one. The game's log is
`log.txt` in the app's Documents (Files › On My iPad, or `devicectl`).

## iPhone (experimental)

The same, with the iPhone connected instead (with both connected,
`--iphone` picks the phone):

```bash
./install-ios.sh --iphone YOUR_TEAM_ID
```

The launcher's resolutions are the phone's own screen at half, two
thirds (the default), five sixths and full size: 1912×880 of 2868×1320,
say. Play it with a controller or a keyboard: the touch controls are laid out
for the iPad's screen and come out small on a phone.

## Apple TV (experimental)

After the Mac install, with the Apple TV paired:

```bash
./install-ios.sh --tv YOUR_TEAM_ID
```

The same steps as for the iPad, built for tvOS. Before gameplay, a native
launcher offers Game, Graphics, Fixes and Extras tabs, with a shared Play
button. Defaults remain 1920×1080 with SMAA and no software frame limit;
Graphics also offers 1280×720 and 1600×900. The episodes are on by default
and can be changed in Extras. Their folders are copied with the game's.
The A15 cannot sample the game's DXT textures, so they are decoded on upload
and take several times their size: keep texture quality at its default,
or the Apple TV's 2.1 GB per app runs out. The log is `log.txt` in the
app's Library/Caches (`devicectl`).

If a copy is interrupted, run the uploader again with the same state file
to resume it. Play warns when the transfer marker is not ready. After the
transfer has stopped, **Try Existing Files** can start an existing install
without removing the marker; incomplete game files may still fail to load.
The recovery action is unavailable when `GTAIV.exe` is missing or empty.

The app's icon is made on your Mac from the logo in your own game files,
as on the iPad.

## Rebuilding with your mods, a custom icon, the .ipa

After the first `./install.sh` and `./install-ios.sh`, one command rebuilds
what you changed (a manifest, `VIMinimap.asi`, the pinned x86recomp, the
mods) for the Mac, the iPad or iPhone, or both:

```bash
./rebuild.sh --mac                      # the Mac app, into /Applications
./rebuild.sh --ipad --no-game           # the iPad, without re-checking the 15 GB
./rebuild.sh --iphone --mac             # the iPhone and the Mac
./rebuild.sh --ipad --icon ~/Pictures/icon.png
```

- The game's code is translated again only when what it is made from
  changed (`out/lift.stamp`); `--lift` forces it.
- `--icon FILE` uses your own picture as the app's icon (a square 1024×1024
  PNG is best; it is centred and cropped square, and transparency becomes
  black on iOS). It is remembered as `APP_ICON` in `tools/local.env`; the
  game's own logo is the icon without it.
- Every iOS build leaves the signed app as an `.ipa`:
  `out/apple/out/LibertyProMax.ipa` (the Apple TV's in `out-tvos`). It
  installs only on the devices in its signing profile.
- The cable can be Lightning or USB-C: `devicectl` does not care. `--device
  ID` picks one when several are connected.
- The mods folder goes to the device with each run; the minimap plugin
  (`VIMinimap.asi` and `VIMinimap/`) goes with the game's files, or alone
  with `--no-game`.

The **Liberty Pro Max Builder** app does the same without a terminal: its
icon card, mods card and the iPad / iPhone card (the source folder, your team
ID, the connected device, Build). Its Mac build does not include the minimap
plugin yet; tick **Also rebuild the Mac app with the same mods** in the iPad /
iPhone card to build the Mac app with it.

The Builder also has a **Terminal** card at the bottom: the commands above
(first-time install for the Mac or Mac and iPad/iPhone, rebuilds, the log)
with your game folder and team ID filled in, each with Copy, Run here (output
in the card) and In Terminal.app (for anything that asks a question).

## With a free Apple ID (a "Personal Team")

A free account cannot put iCloud or extended virtual addressing in a
provisioning profile, so the normal build stops with *"Personal development
teams … do not support the Extended Virtual Addressing and iCloud
capabilities"*. `--free` builds without them:

```
./install-ios.sh --iphone --free YOUR_TEAM_ID
```

- Use the team named after you under Xcode > Settings > Accounts. A team id
  that is not listed there fails with "No Account for Team".
- The setting is remembered (`FREE_ACCOUNT` in `tools/local.env`); `--paid`
  turns it off.
- No iCloud: the saves stay on the device.
- Without extended virtual addressing the app may not be able to reserve the
  game's 4 GB of guest memory. This is untested; if the app closes at launch,
  a paid developer account is the way.
- The profile lasts 7 days; run `./rebuild.sh --iphone --no-game` again then
  (the game's files stay on the device).

## The launcher's pictures and the iPhone's HUD

- The iPhone and iPad launcher has three tabs (Game, Multiplayer, Settings),
  chosen from the pill at the bottom. Each can have a picture of your own at
  the top: put `game.jpg`, `multiplayer.jpg` and `settings.jpg` (or `.png`) in
  `port/ios/art/` before building. They are bundled into the app and never
  committed (see `port/ios/art/README.md`); a tab without one is black.
- On an iPhone the minimap sits at the top, clear of the rounded corners and
  the notch, with health and armour as two round gauges to its left. The
  launcher sets `GTAIV_PHONE_HUD=1`; `GTAIV_PHONE_HUD=0` keeps the plugin's own
  layout. The panel's place is written into `VIMinimap/VIMinimap.ini`
  ([Panel] X, Y, Width, Height) when the plugin starts.
