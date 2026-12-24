# Changelog

Notable changes to Bandit Launcher. Nightly packages are numbered by build revision rather than by release, so entries here are dated.

## 2026-12-24

### Added

**Home and Manage.** Press X to switch profiles or Y to cycle through them. Use LB or RB to open Manage. Appearance changes the background, colours and layout, and can import a theme code from a friend.

**Activity.** Check your recent playtime and milestones. Bandit keeps these on this console and excludes time while the app is suspended.

**Downloads.** Set a speed limit for game files, mods, packs and shaders. While Minecraft is downloading you can pause, resume and see about how long is left.

**Storage.** Check what takes up space, clear shaders or remove old logs. Delete everything also removes your worlds and profiles. Export anything you want to keep through Remote Files first.

**Three new themes.** OLED, Crimson and Frost. Pick one in Appearance or Settings.

### Changed

**Repair downloads has moved.** Open Manage, then Downloads. Settings and Sign out are in Manage too.

## 2026-12-09

### Changed

**Newer graphics driver.** Minecraft now runs on Mesa 26.3.1, up from 26.1.3. Frame rates with vsync on are the same as before.

## 2026-12-06

### Added

**Update your mods.** A profile shows which of its mods have updates. Press Y on a mod to update it, or pick Update to update them all. Stable mods only get stable updates.

**Search a profile's mods.** A search box above the mods filters them as you type.

### Changed

**A tidier profile screen.** The profile's buttons are in a list on the left, and each mod is a card with its icon and description, like when you browse for mods. Rename is in the list now, since Y updates a mod.

### Fixed

**Long descriptions end with "...".** Descriptions too long for their card no longer stop partway through a sentence.

## 2026-12-05

### Added

**The Bandit Pack.** A ready to play Minecraft 1.21.11 profile made for Xbox, at the top of the Modpacks and Recommended tabs. It has Sodium, Lithium, FerriteCore and other mods that help the game run smoothly, settings picked for the console, and the Bandit Launcher server already in the Multiplayer list. Installing it makes a new profile called Bandit Pack and sets it as the active profile.

**Storage on the title screen.** The bottom left of the title screen shows how much of the console's storage is used.

### Changed

**Newer Fabric, NeoForge and Forge.** Fabric Loader is 0.20.1 on every version from 1.20.1 up. NeoForge and Forge use the newest build for each Minecraft version, for example NeoForge 21.1.268 for 1.21.1 and Forge 47.4.29 for 1.20.1. Mods that asked for a newer loader than the launcher had should now load. Profiles you already have switch to the new builds the next time you play them.

## 2026-11-26

### Added

**Turn mods off without deleting them.** Open a profile, pick a mod and press A to turn it off. It stays in the list, greyed out and marked Off, and Minecraft does not load it. Press A again to turn it back on. Mods you turn off are not included when you export the profile as a .mrpack.

**Duplicate a profile.** A profile has a new Duplicate button that makes a full copy, with the same mods, worlds and settings, called "<name> copy". Press Y on the copy to rename it.

**A link to make a CurseForge API key.** The CurseForge key section in Remote Files now links straight to the CurseForge page where you make a key. When CurseForge is picked in Settings and no key is set, Settings shows a QR code for the same page.

### Fixed

**Backing up a NeoForge profile works.** NeoForge keeps a cache of the jars bundled inside mods in very deep folders, and Backup failed on them because the path was too long for the console. Backup, Duplicate and deleting a profile now handle paths of any length.

## 2026-11-25

### Fixed

**NeoForge packs download and start again.** Pressing Play on a NeoForge profile stopped with an error about listenablefuture-9999.0-empty-to-avoid-conflict-with-guava.jar, because its download path was too long for the console. Files now download into a short temporary folder first and are then moved into place.

## 2026-11-13

### Added

**Themes.** Settings has a new Theme option with seven colour themes: Bandit, Midnight, Moss, Ocean, Berry, Ember and Daylight, which is a light one. Each press moves to the next and the screen changes straight away. You can also make your own: upload a small theme file to the new Themes folder in Remote Files and it shows up in Settings after the built in ones. A theme file only needs the colours it changes. See docs/THEMES.md for how to write one.

## 2026-11-12

### Fixed

**Opening the launcher on an Xbox One shows a message instead of going straight back to Home.** The screen says Xbox One is not supported and that the launcher needs an Xbox Series X or Xbox Series S.

## 2026-11-11

### Changed

**The launcher has a new look.** Every screen has been redrawn. The main menu, sign-in and loading screens have a full screen picture behind them. The selected item is solid white. The green highlights are now tan, the colour of the crate on the app icon. The sign-in code is shown one character per tile, and Remote Files shows a QR code for its address. Long names end in an ellipsis. Menus and buttons are where they were and work the same way.

## 2026-11-10

### Added

**Polish is included.** Choose Polski under Language in Settings. A console set to Polish picks it automatically. Thanks to Edek_z_krainy_kredek for the translation.

### Fixed

**Modpacks should install on profiles with a different loader version.** A pack was refused with "Pack target does not match the selected profile" unless the profile had the exact Fabric, Quilt, Forge or NeoForge version the pack was made with, and most packs list an older one. Packs now only need the same Minecraft version and loader. Forge packs for 1.12.2 also install on Cleanroom profiles.

**Larger modpacks should install.** Packs over 128 MB were refused, which ruled out many packs that bundle resource packs, shaders or worlds. The limit is now 2 GB, and pack files are written straight to storage while they install, so a large pack needs no more memory than a small one. Packs imported through Remote Files are still limited to 128 MB per upload.

## 2026-11-03

### Fixed

**The mouse cursor in Minecraft should reach the whole screen again.** Since the 1440p and 4K update, the game was given mouse positions for an 854 by 480 window, the size Minecraft asks for before the launcher resizes it. The cursor could only reach the top left part of the screen, and clicks landed up and to the left of where it was drawn.

**Fixes from the main channel that this channel had missed are back in.** Closing Minecraft should shut its graphics down cleanly, so the launcher is in a good state if the game is started again. Minecraft is told the real screen size after it starts and when fullscreen is toggled. The mouse cursor no longer changes what the game has set up for drawing, and copying and pasting text no longer leaks memory.

## 2026-11-02

### Fixed

**A mouse plugged into the console should click where the cursor is on the title screen and other menus.** Until a world was joined, the launcher treated menus as gameplay unless the controller mod was installed, so the mouse cursor was not drawn or kept on screen and clicks drifted away from it. Menus are now treated as menus from the start. A change earlier today that stopped the mouse moving in menus has also been undone.

## 2026-11-01

### Fixed

**1.12.2 no longer tries to download Linux libraries.** Preparing Minecraft 1.12.2 with Forge could stop with a download failure on a Linux only netty file the console never uses. Those files are no longer in the download list. If a download still fails on 1.12.2, send the `mc_launch.log` from the launcher's log folder.

## 2026-10-31

### Added

**Minecraft 1.12.2 with Forge.** 1.12.2 is in the version list as an experimental target. It runs through Cleanroom, a version of Forge 1.12.2 that works on newer Java, so most Forge 1.12.2 mods load as they are. The controller has the same features as on newer versions: button guides, menu snapping, the radial menu, the controller settings on Back, and the console keyboard for chat and signs.

**Recommended mods for 1.12.2.** The Recommended tab now lists mods that were tested on Xbox with 1.12.2: Nothirium for faster chunk rendering, VintageFix, Universal Tweaks, Entity Culling, Had Enough Items, Xaero's Minimap and LemonSkin. OptiFine does not work on 1.12.2 in the launcher yet. It shows up in the mod list but does not change anything.

### Fixed

**The game fills the screen at 1440p and 4K.** The console used to report the same scale whatever the TV was set to, so a 1440p or 4K output showed a 1080p picture in one corner unless the scale was set by hand in `mesa_env.txt`. The launcher now reads the TV's output mode and sizes the game to match. A value set in `mesa_env.txt` still takes priority.

## 2026-10-30

### Fixed

**The controller cursor no longer hides behind modded menus.** Mods such as Essential draw their windows and popups after the game draws the menu, and the cursor used to be drawn before them, so it disappeared underneath. It is now drawn last, above the menu, any mod overlays and toasts. This applies to Fabric, Forge and NeoForge on every supported version.

## 2026-10-29

### Added

**Walking is analogue on Forge and NeoForge.** Push the left stick a little to walk slowly and all the way to run, the same as on Fabric.

**Keyboard Like Movement.** A new option in the controller settings makes the stick walk at full speed in set directions, like the keyboard. It is meant for servers that reject analogue movement, and it is available on Fabric, Forge and NeoForge for every Minecraft version.

**Show Button Guides.** A new option in the controller settings hides the button hints in menus and on the HUD.

**Latin American Spanish is included.** Choose Español (Latinoamérica) under Language in Settings. Thanks to Sumer Double P for the translation.

## 2026-10-25

### Added

**Latin American Spanish is picked automatically.** A Spanish console set to Mexico, Argentina, Colombia or another Latin American country uses a language file named `es-419` if there is one, and plain `es` otherwise.

**Translation files are checked when they are sent in.** A file that is not valid, has no name, or changes a `{0}` is flagged on the pull request. The same check runs locally with `scripts/update-translations.ps1 -Check`.

## 2026-10-24

### Added

**The launcher can be translated.** Settings has a new Language option, and each language is a plain text file in the `lang` folder. Anything a file does not translate stays in English. Every screen and message is covered, from sign in errors to pack imports, and the Remote Files page follows the chosen language too. The first time it runs, the launcher picks a language that matches the console's setting if one is available. No translations ship yet. See `docs/TRANSLATING.md` for how to add one, including how to try a file from Remote Files, which has a new Languages folder.

## 2026-10-23

### Added

**The launcher tells you when a new version is out.** When it opens, it checks GitHub for the newest version on the channel you installed. If there is a newer one, a notice shows what changed and a QR code for the release page. You can skip that version, or be reminded next time. Updating is still done from a PC, so nothing installs by itself. The check can be turned off in Settings.

**A What's new page on the main menu.** It shows the changelog without leaving the launcher. It reads the latest copy from GitHub, and falls back to the one that came with your version when you are offline.

## 2026-09-04

### Security

**The remote file server printed its access PIN into the log.** The file browser generates a six digit PIN per session, and that PIN was being written to the launch log, which is collected into crash zips. Anyone holding a crash zip who could also reach the console on the network while that same session was still running could have used it. The PIN is no longer logged, there is now a retry limit and a lockout, and it no longer falls back to a predictable value when the system random source is unavailable. The PIN is generated fresh each session, so there is nothing to change.

**Downloaded files were not always verified.** When a hash lookup failed, the error was swallowed and a blank hash was written into the download manifest, and a blank hash matched anything. Hash failures now stop the build instead.

**JAR signature checking was switched off in every shipped build.** A development setting disabling all signature algorithms had been left in the packaged Java configuration. Signature verification is back on.

**Authentication responses were parsed by scanning for text rather than by reading JSON.** The old scanner had no understanding of nesting or scope, and the entitlement check was a plain substring search. Both now parse properly.

**Raw server responses no longer end up in error messages.** Authentication failures were concatenating whole HTTP bodies into text that reached the log and then the crash zip, which could carry session material.

**The signing certificate password is no longer stored in plaintext**, and the build no longer picks an arbitrary code signing certificate from your store when the expected one is missing.

### Fixed

**1.21.4 could not launch at all.** It failed on startup with a duplicate ASM error, before a single mod loaded. Minecraft declares its own copy of ASM on 1.21.2 through 1.21.10, Fabric Loader declares a different one, and the launcher put both on the classpath. 1.21.4 was the only version in that range the launcher offered, so it was the only one anyone could run into. It now starts. The fix covers the whole range, for whenever the other versions are added.

**The version catalogue no longer lists targets with no controller support.** Sixteen entries were removed. They downloaded their full runtime during a build and had no controller variant behind them. Each will return as it gains real support.

**1.21.4 dropped to the idle framerate while playing with a controller.** Minecraft 1.21.2 added a framerate limiter that watches for keyboard and mouse activity. Controller input never reached it, so the game throttled itself mid-play. Already fixed on 1.21.11, now fixed on 1.21.4.

**The mod browser's target list ran off the bottom of the screen** once the catalogue grew past a handful of versions.

**Version numbers sorted incorrectly.** A prerelease such as `1.0-alpha` ranked above `1.0`, which could pick the wrong Forge artifact.

**A failed sign in and a first run were indistinguishable**, because a real credential store failure was being reported as an empty token.

**Bundled mods could be skipped** for a non default target when no version specific folder existed.

### Controller support on 1.20.1, 1.20.4, 1.21.1 and 1.21.4

These four shipped a reduced version of the controller mod. Everything below already worked on 1.21.11 and now works on all of them.

- **Radial menu.** Hold D-Pad Up, point with the right stick, release to run the bound action. Eight slots, each assignable to any Minecraft key binding.
- **On-screen button guide.** Context hints in menus and in the world, showing what each button does for whatever you are looking at.
- **Creative inventory.** The cursor now works on the creative screen, which it did not before.
- **Controller text entry.** The Xbox keyboard opens by itself for signs, chat, world names and server addresses, and typing updates the field as you go.
- **Full settings screen.** A Radial tab for assigning slots, and the Controls tab now runs past the controller actions into Minecraft's own key bindings, so any key can be placed on a controller input.
- **Swap Hands and the menu secondary action** were implemented but hidden. They can now be seen and rebound.
- **Analog movement.** The left stick was on or off. It is now proportional on every target.
- **Menu navigation** uses Minecraft's own navigation rather than simulated arrow keys, so focus moves correctly and no longer sticks inside a text box.
- Closing the on-screen keyboard no longer takes two button presses, and menu overlays no longer draw underneath the list behind them.

### Performance

**Logging was costing frame time.** Every log line was opening and closing its file, across four separate logger implementations. Those are now one shared logger that keeps the handle open.

**Garbage collection pauses and log churn during play have been cut**, and the watchdog no longer dumps every thread on a routine tick.

**The Mesa runtime folder was being looked up repeatedly at startup** and falling back to a legacy path each time.

### Known issue

Typing into the creative inventory search box with the controller keyboard closes the game on 1.20.1, 1.20.4 and 1.21.1. The on-screen keyboard is disabled for that one box on those three versions until the cause is found. Every other text field works, and 1.21.4 and newer are unaffected.

### Building from source

**Setup is one command.** `scripts\setup.ps1` now fetches the Mojang and Fabric metadata, client libraries, native DLLs, the Fabric installer and the asset index, then installs and patches the loader. Of the twelve prerequisites the docs used to list, only the Forge installer still has to be placed by hand, and only if you are building Forge.

**Builds are incremental.** The compatibility mod, the controller mod and the loader patches no longer wipe their output and rebuild from scratch every run. Mojang's version manifest was being fetched twenty nine times per build and is now fetched once and cached.

**Three duplicated logger classes, two duplicated settings classes and several copy pasted helpers** were replaced with shared modules.

**The GLFW shim compiles at a real warning level** rather than the lowest MSVC offers, and at the C++ standard it was written for.

**The Python asset generation step is gone.** It produced five static images from an icon that does not change, and needed a Python install with a hardcoded path.

**The controller mod build now fails if a target falls behind the newest one**, so features cannot silently go missing from a version again. An incremental build fault that skipped recompiling edited controller sources has also been fixed.

### Documentation

- `BUILDING.md` rewritten around the setup script, with the manual steps kept as an appendix for machines that cannot reach Mojang and Fabric.
- Minecraft `26.2` is now documented. It needs JDK 25, ships unobfuscated with no Fabric intermediary, and its mixins target Mojang names rather than intermediary ones.
- `THIRD-PARTY.md` added, listing every third party component with its upstream, version and licence. Vendored code now carries attribution.
- `COMPATIBLE MODS.md` renamed to `COMPATIBLE-MODS.md` so the filename has no space in it.
- Em-dashes, BOMs and trailing whitespace cleaned out, and `@author` tags corrected on three shipped mixins.

### Removed

Around 4 MB of unreferenced code and 10 MB of unused assets, including a stale patch file that no longer applied, duplicate splash screens, and several functions with no callers.
