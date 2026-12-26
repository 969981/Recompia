# Recompia guide

Everything about Recompia that is not on the [front page](../README.md): what it does, how to set it up on each platform, Link Play,
common problems and where your files are.

> [!WARNING]
> **Game version 3.0.0 is now the main version. Support for 2.0.1a is limited and will end.** From release 0.25.0, Recompia is built for game update 3.0.0. A 2.0.1a dump still works for now, but it stays as it is today: new features and fixes are made for 3.0.0 only, and a future release will stop supporting 2.0.1a. Dump update 3.0.0 when you can: the launcher asks for the 3.0.0 files and builds the game from them (only the shaders the update changed are translated, your saves are kept).

## The launcher at a glance

The launcher holds **Recompia**, **Zonith** and **Crest** in one window. **Games** at the top left shows all three; press a game's name in the top bar to open its page.

| Where | What you find there |
|---|---|
| **Overview** | What is new, your last backup, achievements and play time. Setup and updates show their progress here. **Versions** opens the update channel and older versions. |
| **Mods** | Your mods, **Browse mods**, and the **Built-in extras** (camera aim, sort button, storage box tabs and more). |
| **Saves** | Profiles, backups, the save editor, the save folder and importing a save. |
| **Settings** | **Display**, **Graphics**, **Audio**, **Controls** and **Files**. Your game files, repair, the setup log and the game language are under **Files**. |
| **Solo** / **Co-op** | The switch next to **Play**. **Co-op** shows your worlds, and the **Link Play** button. |
| Magnifying glass | Searches games, settings, mods and actions. Type "fullscreen", for example. |
| Pulse line | **Activity**: what is running, and what happened before. |
| Gear | **Launcher settings**: language, updates, account, Steam, bug reports and Discord. |

Zonith and Crest have an **Overview** and **Settings**, with their own **Play** and **Update**.

- **Your own pictures:** press the picture button at the top right of a game's page to change its background, card, logo and icon, from a file or from SteamGridDB.
- **With a controller:** the buttons to use are shown along the bottom of the window.

## Features

### Play together (Link Play)
- **Visit a friend's island, or invite them to yours**, on the same Wi-Fi or over the internet.
- **Cross-play with players of the [parent project](https://github.com/xFractals/pokopia-native)**.
- Set it up in the launcher: switch to **Co-op** and press **Link Play**. No files to edit.
- Step-by-step guide: [Playing together](#playing-together).

### Import your saves
- **Already playing on Eden or Ryujinx?** One button under **Saves** finds your save and brings it over. Your emulator's copy isn't touched.
- **Got a save somewhere else?** Pick its folder (the one with `B00`, `G00` and `S00` inside).
- **Your current save is never deleted.** It's kept as a backup folder first.
- If a save can't be written (a full disk, OneDrive or antivirus holding the file), your last good save is kept and the game tells you.

### Easy setup
- **Use your dump as it comes:** a folder (with `base` and `updates`) or a single `.nup` or `.nx` file.
- **Clear messages if something is wrong with your dump:** the wrong game version, a missing update, or files damaged while copying. The launcher tells you what to do.
- **Checks before it starts:** enough disk space, a working graphics driver, enough memory.
- **Slower, keeps the PC usable** does what it says while the game is built. You can pause and carry on later.
- **Quick Start (experimental)** is available during desktop setup and in **Launcher settings > General**. Leave it off for the smoothest first session. Turn it on to prepare the opening and commonly used shaders first. **Overview** shows the percentage of the full shader list processed. The game can pause briefly the first time it needs a new effect.
- Background translation slows down when frames take longer. Closing the game keeps completed work for your next session. With packed storage, new files take extra space until the game closes and the launcher packs them. To finish everything before playing, turn off Quick Start and press **Set up**. Finished shader caches stay valid.
- **Play when it's done** starts the game after setup or an update, with a countdown you can cancel.
- **Updates are quick:** only the parts that changed are rebuilt.
- The launcher tells you when a new version is out, also while it is open, and sends a notification when a long setup or update is finished.

### Controls
- **Any controller:** Xbox, PlayStation, Switch Pro and more, with rumble and motion. Buttons follow the Switch layout by default.
- **Keyboard and mouse.** The mouse also works in menus: click to confirm the highlighted item; scroll or use the arrow keys to move the highlight.
- **Change any button** on the F1 **Controls** page.
- **On-screen button icons match what you're holding:** keyboard, Xbox, PlayStation, Steam Controller or Switch.
- **Typing your name** works with a controller, mouse or keyboard.
- **Quit without Alt+F4:** hold Select and Start (View and Menu on an Xbox pad), or use **Quit game** in F1.
- **Open the F1 menu from a controller:** click both sticks (L3 + R3); change or turn it off with `[overlay] pad` in `controls.ini` (`none` = off). It cannot be the quit combination.

### Steam Deck and handhelds
- Steam Deck, Legion Go S and other handhelds are recognised: controller icons stay on screen and the picture size suits the screen.
- 16:10 screens are filled edge to edge, with no black bars.
- Runs natively on SteamOS, with handheld speed-ups (about 26 to 53 fps on a Steam Deck and 55 to 75 fps on a Legion Go S, measured by players).
- The launcher runs on Linux and SteamOS too: see [Linux, SteamOS and the Steam Deck](#linux-steamos-and-the-steam-deck).

### Android phones and tablets
- **One APK for arm64 phones and tablets** (Android 11 or later, Vulkan 1.3). It holds no game files: the game is built on the phone from your own dump, with no PC needed.
- **Touch controls or a controller.** The touch controls hide by themselves when a USB or Bluetooth controller is connected. Drag on an empty part of the screen to turn the camera.
- **Phone defaults chosen for you:** the resolution, frame rate limit and memory settings fit the phone's GPU and memory on the first start. You can change them in the app's **Settings**.
- **Link Play** works on the phone too: see [Playing together](#playing-together).
- Set up and play: see [Android](#android).

### Graphics
- **Play at any resolution**, 4K and above. Lower **Render resolution** (**Settings > Display**) if it runs slowly.
- **Quality presets** (Switch 2, High, Ultra and more) set how far you can see and how sharp textures are. A preset for a handheld can also set the render resolution or the frame rate limit: the launcher then says so and offers **Undo**.
- **HDR** on HDR screens.
- **Window, borderless or full screen.** Choose the monitor, cap the frame rate, show an FPS counter. Alt+Enter switches modes while playing.
- **Upscalers:** FSR 1 and NVIDIA Image Scaling work.
- **FSR 3 and DLSS / DLAA are there but don't look good yet** and need rework. Leave them off for now.

### In-game settings
Press **F1** in the game to change graphics, controls and sound (volume, output device, mute when the window is in the background). Most changes apply straight away.

On Android, open the game's pause menu, then **Settings**: the phone's display rows are on the **Display** and **Performance** tabs (see [Android settings](#android-settings)).

## Quick start

1. Download `Recompia-<version>-windows-x64.zip` from the [latest release](https://github.com/Dittobyte/Recompia/releases/latest) and extract it anywhere.
2. Run `Recompia.exe`. If SmartScreen warns, choose **More info → Run anyway**. Pick your dump folder and press **Set up**: it compiles the game on your PC (about 7 minutes), then builds the shader cache (1 to 2 hours, you can pause and continue later).
3. Press **Play**.

F1 opens the settings in game. Middle mouse toggles Joy-Con 2 mouse mode (point and click to place and break blocks).

### Linux, SteamOS and the Steam Deck

1. Download `Recompia-<version>-linux-x86_64.tar.gz` from the [latest release](https://github.com/Dittobyte/Recompia/releases/latest) and extract it anywhere (for example your home folder).
2. Run `Recompia.AppImage` in that folder (double-click it, or `./Recompia.AppImage` in a terminal). Pick your dump folder and press **Set up**: the first time it downloads its build tools (Python and Zig, about 100 MB), compiles the game, then builds the shader cache. You can pause and continue later.
3. Press **Play**.

Nothing runs through Proton or Wine: the launcher, the game, the shader translator and the build tools are all native Linux programs.

If `Recompia.AppImage` does not start on a system without FUSE, run `./Recompia.AppImage --appimage-extract-and-run`.

To start from Steam (Game Mode on the Deck): add the launcher to Steam, either in the launcher (the gear, **Steam**, **Add to Steam**) or in Desktop Mode with **Add a Non-Steam Game**, picking `Recompia.AppImage` and leaving the launch options empty. The shortcut opens the launcher, which checks for updates; then press Play. More detail, and what was tested, in [launcher/README.md](../launcher/README.md#linux-steamos-the-steam-deck-bazzite-other-distributions).

On NixOS (x86_64-linux), install and run Recompia through the Nix flake (nix run github:Dittobyte/Recompia, or add the flake to your system or Home Manager configuration) instead of the AppImage; updates are also managed with Nix rather than the launcher's updater. See [docs/nixos.md](nixos.md) for setup and development.

### Android

**What you need:**
- An arm64 phone or tablet with Android 11 or later and Vulkan 1.3. It was tested on a Snapdragon 8 Gen 3 (Adreno 750). The included Mesa Turnip driver lists Adreno 6xx, 7xx and 8xx GPUs (Snapdragon 8 Gen 1 to 8 Gen 3 and 8 Elite). 12 GB of RAM is recommended; phones with less get a [low memory profile](#common-problems). Phones with other GPUs (Exynos, Mali and others) use the phone's own driver and cautious defaults, and are far less tested. On them, **Settings**, **GPU driver** can install a driver zip built for that GPU (such as Mesa PanVK for Mali); this is Experimental, and **Use the system driver** there undoes it.
- Your own decrypted dump of the game, as folders: the same folder the PC launcher takes (`base` and `updates`, or `exefs` and `romfs`). About 7.3 GB. The app never downloads game data and includes no game files.
- Free space: about 7.3 GB for the game files, 2.6 GB while the game is built (0.6 GB stay) and 6.6 GB for the shaders. Translating the shaders on the phone needs 12 GB free when it starts.

**Set up:**
1. Download `Recompia-<version>-android-arm64.apk` from the [latest release](https://github.com/Dittobyte/Recompia/releases/latest) and open it on the phone. Allow your browser or file manager to install apps if Android asks.
2. Copy your dump to the phone: connect it to the PC with a USB cable, choose **File transfer** on the phone, and copy the whole folder into the phone's `Download` folder. A microSD card or a USB drive works too. Copy in binary mode: a text-mode FTP copy damages the files.
3. Open Recompia and press **Get started**. On **Storage access**, press **Allow storage access** and allow access to all files: the app reads your dump where it is and keeps its own data in `/sdcard/Recompia`.
4. On **Game files**, a dump in `Download` or at the top of the phone's storage is listed under **Found on this phone**. Otherwise press **Choose a folder** and pick it. The files are checked and read where they are, nothing is copied. (A folder the app cannot read in place is offered as a copy into `/sdcard/Recompia/dump` instead.)
5. On **Build**, press **Start building**. The game is built on the phone from your files: about 45 minutes on a Snapdragon 8 Gen 3 phone on a charger, longer on slower or hot phones. Keep the phone plugged in and somewhere cool. The build goes on with the app closed, and **Pause** keeps finished work.
6. On phones with an Adreno GPU, the **Graphics driver** step comes next: press **Use the included Turnip driver**. The phone's own driver shows a black picture in this game.
7. On **Shaders**, press **Translate on this phone** (about 1.5 to 2 hours on the same phone; it can be paused). Or, if you have Recompia on a PC, copy its `shader_cache` folder (without its `corpus` folder) to `/sdcard/Recompia/shader_cache` and press **Import a shader cache from a PC install**: that skips the long translation.
8. Press **Play**.

**How to get your game files onto the phone** on the app's Home has the same steps.

#### Touch controls and controllers

- **Touch controls** show when no controller is connected. The menu button on screen opens the touch menu: **Hide touch controls**, **Edit layout** (drag a control to move it; tap one, then **Smaller** or **Bigger**), **Exit to Recompia** and **Back to the game**.
- Drag on an empty part of the screen to turn the camera; a short tap there goes to the game. Sensitivity and inverted axes are in the app's **Settings**, **Touch camera**.
- **Controllers** over USB or Bluetooth work. The touch controls hide while one is connected (**Hide when a controller is connected** in **Settings**).
- Opacity, size, vibration and **Reset touch layout** are in the app's **Settings**, **Touch controls**.

#### Android settings

The app's **Settings** has the display, touch controls, gameplay, Link Play and GPU driver settings; most apply the next time the game starts. In the game, the pause menu's **Settings** has these on the **Display** tab:

| Setting | What it does |
|---|---|
| **Frame Rate Limit** | Each choice is a whole number of the screen's refreshes. 30 by default; lower runs cooler and steadier. |
| **Resolution** | The 3D picture's resolution, from 15% to 100% of the screen per side. Menus and text stay sharp. Changes at once: lower it if the phone gets hot or slow. The first start picks a share of the screen that suits the phone's GPU. |
| **Dynamic Resolution** | Off by default. Lowers the resolution below the one above while the GPU falls behind, and raises it back up to it. **Dynamic Resolution Mode** picks **GPU Time** or **Heat** (also holds it below what keeps the phone from throttling). |

And on the **Performance** tab:

| Setting | What it does |
|---|---|
| **Upscaler** | **SGSR** (Snapdragon Game Super Resolution, the default and the recommended choice: cheaper and steadier) sharpens the enlarged 3D picture. **SGSR 2** builds more detail over several frames, but costs more and can shimmer slightly while moving. **FSR 3** (AMD FidelityFX Super Resolution 3.1) gives the steadiest, most detailed picture and costs the most GPU time: for powerful phones. SGSR 2 and FSR 3 are not offered on phones with the low memory profile. **Off** stretches the picture. Menus stay sharp either way. Applies when the settings are saved. |
| **Sharpness** | How much SGSR 2 or FSR 3 sharpens its picture (SGSR does not use it). Changes at once. |

## Mods and translations

You can layer a folder of replacement files (a text or texture mod, a translation) over the game without touching the game dump: **Settings > Files > Replacement game files**, or `romfs_mod` under `[fs]` in `pkp.ini`. Nothing is bundled with this project; get a mod from its author.

The folder you choose must look like the game's own `romfs`: the same files and folders, starting at the top level. Its files replace the game's files with the same path, folders are merged, and files that only the mod has are served as well.

```text
MyMod/                       <- choose this folder in Settings > Files > Replacement game files
├── LD_C0_R.BIN              <- same path as in the game's romfs
├── LI_C0_R.IDX
└── motor_asset_re/
    └── ...
```

If a download has an outer folder (for example `2.0.1/romfs/...`), choose the inner `romfs` folder, the one that contains `LD_C0_R.BIN`, not the outer one. If the folder level is wrong, `pkp.log` says that none of the mod's files replaces a game file. Mods that replace files containing shaders are not supported.

### Modtopia mods on PC

Open **Mods** in the launcher and press **Browse mods**, or put a `.pkmod` file, a mod folder or a zip into the mods folder (**Open mods folder**) and press **Reload**. Switch each mod on or off in the list. **Needs your OK** means that the mod runs code on your PC: read what it does before you allow it. If the game does not start with a mod, use **Settings > Files > Start without mods**.

### Modtopia mods on Android

Put the `.pkmod` file in `Recompia/mods` on the phone. The app's **Mods** page (Home) lists it. A mod with only files works at once. For a mod with code, choose **Allow its code**; if the page then says that the mod needs the game built again, choose **Set up again** there. This builds the game code on the phone and keeps saves and shaders. Switch mods on and off in the game: Settings, Mods tab.

A mod with code needs an Android version inside its package (`bin/android-arm64/mod.so`). Code for Windows, Linux or macOS cannot run on a phone, and the Mods page says when a mod has no Android version: ask its author for one.

**For mod authors:** the same C source builds for Android with the Android NDK (r27 or newer). From a folder made with the Modtopia template:

```sh
cmake -S . -B build/android-arm64 -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30
cmake --build build/android-arm64
mv build/android-arm64/stage/bin/linux-arm64 build/android-arm64/stage/bin/android-arm64
python tools/pack.py build/windows-x64/stage build/linux-x64/stage build/android-arm64/stage --out dist
```

The `mv` is needed because the template names every ARM Linux build `linux-arm64`. If `mod.toml` has a `platforms` list, add `"android-arm64"` to it. Hook points in `mod.toml` need no change: they are the same on every system.

### Mods e traduções (Português do Brasil)

Você pode colocar uma pasta de arquivos de substituição (um mod de texto ou de texturas, uma tradução) por cima do jogo sem mexer no dump: **Settings > Files > Replacement game files**, ou `romfs_mod` em `[fs]` no `pkp.ini`. Este projeto não inclui nenhum mod; peça ao autor do mod.

A pasta escolhida precisa ter a mesma estrutura da pasta `romfs` do jogo: os mesmos arquivos e pastas, a partir do nível mais alto. Os arquivos dela substituem os arquivos do jogo com o mesmo caminho, as pastas são mescladas, e arquivos que só existem no mod também são usados.

Se o download tiver uma pasta externa (por exemplo `2.0.1/romfs/...`), escolha a pasta `romfs` de dentro, a que contém `LD_C0_R.BIN`, e não a pasta externa. Se o nível da pasta estiver errado, o `pkp.log` avisa que nenhum arquivo do mod substitui um arquivo do jogo. Mods que substituem arquivos com shaders não são suportados.

## Updating from an older version

Your saves, settings and shaders stay. The launcher looks for Recompia updates when it starts, about every half hour while it is open, and when you press **Refresh** on the **Versions** page.

**The launcher updates on its own,** from version 1.0.0 on. It looks for its own update when it starts and every 5 minutes. When there is one, the update icon at the top shows a dot: press it, then **Update**. That takes seconds, no game is built again, and Recompia stays as it is. Updating Recompia, or going back to an older version of it, leaves the launcher as it is.

**From 0.7.5 on:** press **Update** next to **Play**. The launcher downloads the new release, checks it, swaps its own files, closes and opens again by itself. When the release changes the game code, the launcher first builds the new game program (`pkp.exe`) next to the one you have, with the new release's own tools. That takes from a few minutes to an hour, depending on your PC, and you can keep playing the whole time: the **Overview** shows the progress, and the update installs once the game is closed. **Cancel** stops it until then and changes nothing; the next **Update** picks up where it stopped.

**From 0.7.0 or older:** download the new zip (Windows) or `Recompia-<version>-linux-x86_64.tar.gz` (Linux) from the [latest release](https://github.com/Dittobyte/Recompia/releases/latest), close the game and the launcher, and extract it over your install, into the same folder. It holds no saves, settings, shader cache or game files, so nothing of yours is replaced.

**If you see Finish update after an update:** that release changed the game code and it could not be built before the update (an install that was extracted by hand, or an older version picked under **Versions**), so the launcher builds the game program (`pkp.exe`) again from your game files. It also happens when you skipped such a release earlier and update by hand later. This takes from a few minutes to an hour, depending on your PC, and your shaders and saves are kept. It is not the long first setup: shaders are only translated again when the release notes say so, and then only the ones that changed. The old `pkp.exe` stays until the new one is ready.

**If an update fails,** the launcher says why (no space, no connection, the game still running). Nothing of yours was changed: fix the reason and press **Update** again.

**To go back to an older version:** open **Overview**, press **Versions**, then **Go back to this**. The launcher copies your save and settings to `rollback-backups` first. **Update channel** on the same page (Recompia's only, the launcher has none) switches between **Stable** and **Experimental**: see [Experimental builds](testing-builds.md).

Press **Back up now** under **Saves** first if you want a backup. A save that a newer version wrote may not load in an older one.

**Android:** download the new `Recompia-<version>-android-arm64.apk` from the [latest release](https://github.com/Dittobyte/Recompia/releases/latest) and install it over the app you have. Your saves, settings, shader cache and game files in `/sdcard/Recompia` stay. If Home then shows **Set up again**, press it: the new version brings new build tools or a new game interface, so the game is built again on the phone. Saves and shaders are kept.

**Android, from 0.16 to 0.17.0:** the 0.17.0 APK has a lower version number for Android than the 0.16 APKs, so Android refuses to install it over 0.16. Until a release with the fix ([#898](https://github.com/Dittobyte/Recompia/pull/898)) is out, uninstall 0.16 first, then install 0.17.0. Uninstalling keeps everything in `/sdcard/Recompia` (saves, shader cache, `pkp.ini` and `controls.ini`), but removes what the app keeps inside itself: the built game, the GPU driver and the touch controls' settings and layout. The setup then runs again: allow storage access, pick your game files, build the game again and, on Adreno phones, choose the Turnip driver again. The shader cache is found where it is.

## Playing together

> [!NOTE]
> **Link Play supports game update 3.0.0 from release 0.25.6.** The launcher's **Link Play** page and the Android app's Link Play settings are there again. Co-op, where everybody plays the story in one world, is there on Windows as a beta: see [the World Servers guide](world-servers.md).

Link Play puts several players on one island. Everyone in a session needs the same game version: **3.0.0** with 3.0.0, or 2.0.1a with 2.0.1a. Cross-play with players of the parent project works on game version **2.0.1** only, so it needs a 2.0.1a dump. Players on game 1.0.5 cannot join.

**What changed.** Link Play now speaks the parent project's co-op protocol. It does not work with earlier Link Play builds of this port, so everyone updates to this release.

**Each player needs their own save.** A copy of someone else's save cannot join its original.

**Set it up.** In the launcher, open Recompia, switch to **Co-op**, press **Link Play** and pick one under **Who can visit**:

| Choice | Use it for |
|---|---|
| Off | No Link Play. |
| Same network | The default. Same Wi-Fi or network: the host is found by itself. If not, type the host's address, for example `192.0.2.10` (under **This PC** on the host's page), in **Join directly**. |
| Internet | Play over the internet. Every room shows up in the game's **Visit a Friend** list: no room code, nothing to forward. |

Changes apply the next time the game starts.

**In the game**, open the PC in your first house, then **Link Play** (it unlocks after Environment Level 2 in the Withered Wasteland) and pick **Local connection**. (**Online connection** is Nintendo's own service and does not work here.) The host picks **Invite Others to Visit**, the others **Visit a Friend**.

**Same network.** Everyone picks **Same network**. Steam Deck and other Proton or Linux devices find hosts and are found too, on whatever network they are on. Cafe, hotel and guest Wi-Fi often keeps devices apart: there, play over the internet instead.

**Over the internet.** Everyone picks **Internet**. Nothing to forward and no code to type: the launcher uses the project's public relay, and every room on it shows up in the game's **Visit a Friend** list. For a private room, say yes when the game asks to set a **Link Code**: only players who type it can join. Your own relay or a forwarded port are under **Advanced**; any co-op relay of the parent project works there too, and `Recompia --host` runs one on a server. **[The Link Play guide](link-play.md)** has the steps and what to check when it does not connect; [the full multiplayer page](multiplayer/README.md) has relays and ports. The relay does not encrypt the game's traffic.

**Ports and firewall.** The first time you host, Windows Firewall asks about `pkp.exe`: allow **Private networks**. Your network must be Private too (Settings, Network & internet, your connection, Network profile type: **Private**).

| Port | Who | Protocol |
|---|---|---|
| 47600 | the host | TCP and UDP |
| 47610 | the relay | TCP, and UDP for the faster path |

**Visitors can build everywhere (experimental, off by default).** In the story areas the game puts visitors in Spectator Mode. **Visitors can build everywhere** lets them use moves and items, pick up, place and build there. Every player needs the same switch, or the host is not listed.

Link Play: joining and walking around together work. See [docs/multiplayer](multiplayer/README.md) for how it works and the `pkp.ini` keys.

**On Android.** Link Play is in the app's **Settings**, **Link Play**: **Same network** or **Internet**, as above. Phones do not find hosts on the network by themselves: to visit on the same network, type the host's address; to host, leave it empty. Over the internet, rooms on the relay show up in **Visit a Friend**. Changes apply the next time the game starts. Co-op is the **Recompia: Co-op** card on Home: join with the invite the co-op save's creator shares (the short code `XXX-XXX`, valid for 6 hours, or the long `PKCOOP1.` text), or make a new co-op save there and invite others. Everyone plays through the save's relay, and a new co-op save starts with a new game.

## Common problems

- **The window is black, or the game stutters a lot, on the first launch.** The game makes some shaders while it runs. The launcher translates the ones it has seen before every start and again after you quit, so the first runs are rough and later ones are better. Give it a minute and keep playing. If the setup stopped half way, open **Overview** and press **Continue setup**. It keeps finished work.
- **Windows says "Smart App Control blocked" the launcher, the setup or the game.** Smart App Control only runs programs that are digitally signed or already known to Microsoft, and it has no **Run anyway** button. The game (`pkp.exe`) is compiled on your own PC during setup, so it can never carry a signature. Turn Smart App Control off: **Windows Security**, **App & browser control**, **Smart App Control settings**, **Off**. On some Windows 11 versions it cannot be turned back on without resetting Windows, so read Windows' own message before you confirm. Then run `Recompia.exe` again and press **Set up** if it stopped.
- **The launcher says the game files are from an older version, or that the update is missing.** This release needs version 3.0.0 (2.0.1a still works, with limited support that will end). Dump the game again with the update installed. The base game alone is not enough.
- **The launcher says it found no usable game files, or Set up says a file does not match.** Pick the folder that holds `base` and `updates` (for example `Game_v3.0.0`). Each needs `exefs` (`main`, `sdk`, `subsdk0`, `rtld`, `main.npdm`) and `romfs`. A file that does not match is damaged. Dump it again, or copy it again. You choose another folder with **Change** on the **Overview** during setup, or later under **Settings > Files**.
- **The launcher says the game data (romfs) is incomplete, or the game closed at start with "pkp.exe exited with code 4".** Your dumping tool wrote the update's `romfs` without the base game's files under it (an update only holds the files it changes). Keep the base game in the same dump (`base` next to `updates`, each with `exefs` and `romfs`) and pick the folder that holds both: the launcher adds the missing files from `base` itself. Then press **Set up** once more. Otherwise dump the game again with the update merged into the base game.
- **The launcher says the dump was copied in text mode.** You copied it with FTP in text mode, which damages `main`, `sdk` and `subsdk0`. Copy the `exefs` and `romfs` folders again with the transfer type set to **Binary** (FileZilla: Transfer, Transfer type, Binary).
- **Your dump is one file** (`.nsp`, `.xci`). The launcher takes the game as folders, or as a `.nup` or `.nx` package (an `.nx` made from extracted files or from a `.nup`, not straight from the `.nsp` or `.xci`). Extract the `.nsp` or `.xci` to folders with your dumping tool.
- **Setup stops with an error about a file that cannot be opened or removed.** Put the folder somewhere plain, like `C:\Recompia`, not in a folder that OneDrive syncs. Your antivirus may be scanning the files it is building: wait for it, or allow the folder. **Open setup log** shows where it stopped (later: **Settings > Files > Setup log**).
- **Set up warns before it starts.** It checks free disk space (about 14 GB with packed shader files, the default, or about 31 GB with loose ones), Vulkan, memory and the processor first. On an Intel 13th or 14th generation desktop CPU, update the BIOS before you set up: without Intel's fix these CPUs can crash under long full load. If the PC gets hot or hard to use while it builds, turn on **Slower, keeps the PC usable**.
- **Low frame rate, or a blurry picture.** The picture size is fixed when the game starts. It is the size of the window or screen at that moment (**Settings**, **Display**).
  - Start in **Borderless** on a 4K screen and the game draws at 4K. That is heavy. Lower **Render resolution**.
  - Start **Windowed** (1280x720 by default) and press Alt+Enter, and the picture stays 720p, scaled up. Set **Window** to **Borderless** or **Fullscreen** before you press **Play**.
  - Set **Frame rate limit** to what your screen can show.
- **Link Play: the visitor cannot find the host.** Type the host's address in **Join directly** on the Link Play page (the host finds it there under **This PC**). Check that the host started the game and picked **Invite Others to Visit**, that Windows Firewall allows `pkp.exe` on Private networks, and that the network is Private. Cafe, hotel and guest Wi-Fi that keeps devices apart blocks LAN play for everyone: use **Internet**. If a room is private, check the Link Code. Changes on the Link Play page apply the next time the game starts.
- **Link Play: the connection is refused.** The players do not match. Everyone needs the same game version (3.0.0, or 2.0.1a), the same release (or the parent project for cross-play), and the same mods and the same **Visitors can build everywhere** switch.
- **Link Play: "Communication error" (9005) when you visit.** You are both playing copies of the same save, so both have the same player ID. Each player needs their own save.
- **The game crashed or does not start.** The **Overview** then offers what usually helps: **Start again**, and under **Other ways** starting without mods, with safe graphics or with the previous version. **Settings > Files > Repair and reset** clears settings, caches and old copies, and shows what changes first.
- **The controller is not detected.** Open the game with F1 and look at the **Gamepad** line on the Controls page. It says "No gamepad open" when the game sees none. Connect it before you press **Play**, then try the other cable or port. Close other programs that may be holding the pad.

**On Android:**
- **The picture is black on a phone with an Adreno GPU.** The phone's own driver shows a black picture in this game. In the app's **Settings**, **GPU driver**, choose **Use the included Turnip driver**. If the game no longer starts or looks wrong with a driver, choose **Use the system driver** there.
- **The phone has less than 12 GB of memory** (8 GB phones, for example). The app uses a low memory profile: lower shadow and texture sizes, a lower output resolution, and about 5 GB of free storage as extra memory for the game. With less free storage than that, the game starts without it and may be less stable: Home says so. Free some space for the best results.
- **The phone gets hot, or the frame rate drops after a while.** Phones slow down when they get hot. Lower **Resolution** in the game's **Settings**, **Display** (it changes at once), or the **Frame Rate Limit**. Set the frame rate counter's **Counter Detail** to **Full** to see how hot the phone is and how busy the GPU and CPU are. The build and the shader translation are long, heavy jobs: keep the phone plugged in and somewhere cool, and the app warns when it gets warm.
- **The build stopped when the app was closed by the system.** Open the app and press **Continue building**: finished work is kept.
- **Game files will not work.** The **Game files** step says what is wrong (an older version, the base game without the update, files missing or damaged while copying) and how to fix it, as on PC. Each of `base` or `updates/<version>` needs `exefs` and `romfs`. **Show details** lists what is missing.

If it is none of these, see [Reporting problems](#reporting-problems).

## Where your saves, logs and settings are

All of these are in the game folder: the folder with `Recompia.exe` and `pkp.exe`, unless you chose another one in **Settings > Files > Install folder**.

| What | Where |
|---|---|
| Saves | `save` (**Saves > Save folder** can point it elsewhere) |
| Backups of your save | `save-backups` (**Open folder** under **Saves**). One is made each time the game closes, unless you turned backups off. |
| Settings | `pkp.ini` and `controls.ini` (F1 in game writes `controls.ini`) |
| Log | `pkp.log`, written on every start from the launcher. A crash also writes `pkp_crash.txt`, `pkp_freeze.txt` or `pkp_fatal.txt`. |
| Translated shaders | `shader_cache` (about 26 GB) |
| Build files | `build` (the setup's work folder) |
| Unpacked `.nup` or `.nx` | `nup_dump`, if you picked a `.nup` or `.nx` (its add-ons, if any, in `nup_dump/aoc`) |
| Launcher settings | `%APPDATA%\org.pkp-recomp.launcher\launcher.json` (your dump folder and game folder) |

**On Android** they are in `/sdcard/Recompia` (the phone's internal storage, folder `Recompia`):

| What | Where |
|---|---|
| Saves | `save` (co-op saves in `coop-saves`). **Saves** on Home exports them as a zip for a PC, or imports a zip of a save folder from a PC. |
| Settings | `pkp.ini` and `controls.ini`. The touch controls' settings and layout are kept inside the app. |
| Log | `logs/pkp.log`. **Logs** on Home shows the latest logs and can share them or save a copy. |
| Translated shaders | `shader_cache` (about 6.6 GB) |
| Build files | `build` (the build's work folder) |
| Copied game files | `dump`, only if the app copied your dump. Otherwise it reads your dump where it is. |
| Built game and GPU driver | inside the app, removed when it is uninstalled |

**Storage** on Home shows what each takes and can delete the build files, the shader cache, a copied dump or the saves.

Never attach game files, the `build` or `shader_cache` folders, or saves to an issue. `pkp.log` is enough.

## Community

Questions, bug help, testing and chat: join the [Recompia Discord](https://discord.gg/VyRcUUQNKH). The launcher also has a **Join Discord** button (the gear, **About**). Bugs that need a fix are still reported on [GitHub](https://github.com/Dittobyte/Recompia/issues/new/choose).

## Reporting problems

[Open an issue](https://github.com/Dittobyte/Recompia/issues/new/choose) with `pkp.log` from the session where it happened (**Save logs** under **Settings > Files** puts all logs in one zip), your GPU and your Windows version (on Linux: your distribution, the Proton version and the device; on Android: the chipset, the Android version and the GPU driver, with the log shared from **Logs** in the app).

**Linux, SteamOS and Linux handhelds:** I (Jerban) look after the Linux side, so Linux bugs get fixed and sent out quickly through the one-click updater. Sorry for the frequent updates, and thanks for your patience. Please keep reporting Linux bugs, always with your logs: `pkp.log`, and `setup.log` for problems with Set up (see [Where your saves, logs and settings are](#where-your-saves-logs-and-settings-are)). Anything outside Linux is reviewed by Josh first.
