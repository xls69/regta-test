<img src="https://gitverse.ru/api/repos/18woldemar/reVC/media/branch/vercetti/res/images/logo_1024.png" alt="reVC logo" width="200">

## Intro

In this repository you'll find the fully reversed source code for GTA VC ([miami](https://gitverse.ru/18woldemar/reVC/content/miami) branch).

It has been tested and works on Windows, Android, Linux, MacOS and FreeBSD, on x86, amd64, arm and arm64;
this fork adds a Nintendo Switch build and drops macOS, which nobody here has the hardware to test.\
Rendering is handled either by original RenderWare (D3D8)
or the reimplementation [librw](https://github.com/aap/librw) (D3D9, OpenGL 2.1 or above, OpenGL ES 2.0 or above, Vulkan).\
Audio is done with MSS (using dlls from original GTA) or OpenAL.

Upstream could not build for PS2 or Xbox, and neither can this fork.

## This fork

Upstream reVC plus the following:

* **Jolt-driven ragdolls for dead peds.** A separate build, off by default. VC's own physics
  still owns everything alive and driven; [Jolt](https://github.com/jrouwe/JoltPhysics) owns
  corpses and a mirrored bubble of nearby collision rebuilt from the game's own collision
  models. The rule it is held to is the Half-Life: Source one — original look, upgraded
  physics, gameplay untouched.
* **A new Russian localization.** The text and the Cyrillic font come from the Grand Theft
  Auto: Vice City localization by [GamesVoice](https://www.gamesvoice.ru/product/gtavice),
  with the font by DimZet. **The voice acting is not included here** — only the text and the
  font; the full localization with Russian speech is on the studio's own page. Radio
  stations keep their English names.
* **A Vulkan renderer.** The whole backend, written for this fork: the world, the HUD, the
  fork's own pipelines, multisampling. It draws the same picture as the OpenGL build —
  measured between 0.07% and 0.38% across scenes, which is the level two runs of the same
  build differ by — and a frame costs about half as much on a desktop card. It is a separate
  build rather than a setting: the release files with `vulkan` in the name are that
  renderer, on the 64-bit platforms.
* **An Android port** — SAF folder picker on first launch, gamepad-only frontend, TV and
  leanback support.
* **San Andreas-style aiming on a gamepad.** With the free camera on, holding aim turns the
  body to face the camera and the stick strafes, the way San Andreas does it. The constants
  are read off SA's own code rather than guessed at; the crouch is left as Vice City had it.
* **LOD lights** — the distant window and street lights, in the spirit of project2dfx
  (credited below) and switchable in the menu. No data file is shipped: the table is built
  at load from the game's own models.
* **The PS2 controller cheats.** The pad codes here were *GTA III's*, inherited when reVC
  branched off re3 and never re-derived, so none of them had ever worked in Vice City. All
  56 are now read out of the PS2 executable — they are obfuscated there, not absent — and
  each was checked against the game running in an emulator.
* **Gamepad vibration on Linux and Android.** It only ever existed on the Switch: the
  desktop and Android skeletons carried empty stubs, so the setting in the menu drove
  nothing. Linux goes through evdev directly, Android through SDL.
* **Frame-rate and stock-game fixes**, from a sweep of frame-rate-dependent code and from
  reading SilentPatch's source (credited below).

Releases carry every platform in **both variants**. Only the ragdoll one is labelled — a
file without `jolt` in its name is the stock game:

    reVC-<version>-win-x64.zip                reVC-<version>-jolt-win-x64.zip
    reVC-<version>-win-x86.zip                reVC-<version>-jolt-win-x86.zip
    reVC-<version>-linux-x86_64.tar.xz        reVC-<version>-jolt-linux-x86_64.tar.xz
    reVC-<version>-linux-aarch64.tar.xz       reVC-<version>-jolt-linux-aarch64.tar.xz
    reVC-<version>-switch-aarch64.tar.xz      reVC-<version>-jolt-switch-aarch64.tar.xz
    reVC-<version>-android-arm64-v8a.apk      reVC-<version>-jolt-android-arm64-v8a.apk
    reVC-<version>-android-armeabi-v7a.apk    reVC-<version>-jolt-android-armeabi-v7a.apk
    reVC-<version>-gamefiles.zip

The files with `vulkan` in the name are the same builds on the Vulkan renderer:

    reVC-<version>-vulkan-win-x64.zip           reVC-<version>-jolt-vulkan-win-x64.zip
    reVC-<version>-vulkan-linux-x86_64.tar.xz   reVC-<version>-jolt-vulkan-linux-x86_64.tar.xz
    reVC-<version>-vulkan-android-arm64-v8a.apk reVC-<version>-jolt-vulkan-android-arm64-v8a.apk

Each file names the architecture the way its own platform does: Google's ABI names on
Android, x64 as Windows installers spell it, x86_64 as `uname` reports it. The Android
APKs carry **one** architecture each — a phone needs one of them, not both.

Two 32-bit builds are still shipped — Windows `x86` and Android `armeabi-v7a`. Everything
else is 64-bit, and Linux has no 32-bit build at all. **Vulkan is 64-bit only**, and not on
the Switch: those platforms ship the OpenGL build alone. There is no macOS build any more: the
runner that used to provide it is gone with GitHub, and there is no Mac here to replace it.

The **Switch** builds run under the Ryujinx emulator - both variants play at the game's 30
fps cap - but nobody has run either on the console itself. Treat hardware as untested.

Sister project: [re3](https://gitverse.ru/18woldemar/re3), the same treatment for GTA III —
minus the ragdolls, which are Vice City's only. The two share their build tooling on purpose.

Branches: `miami` mirrors upstream and is never committed to, `vercetti` is the line above,
and `starfish` is where things are tried before they ship — currently the Xbox version's
assets and a set of graphics features (sun shadow maps, planar water reflection, per-pixel
head- and streetlights). It builds in one variant only, with the ragdolls always on.

## Installation

- reVC requires game assets to work, so you **must** own [a copy of GTA Vice City](https://store.steampowered.com/app/12110/Grand_Theft_Auto_Vice_City/).
- Take a build from [Releases](https://gitverse.ru/18woldemar/reVC/releases), or build it yourself (see [Building from Source](#building-from-source) below).
- A release is split in two: the archive for your platform holds the executable (plus
  `OpenAL32.dll` and `libmpg123-0.dll` in the Windows ones), and `gamefiles.zip` holds the
  data files the game needs on top of your own copy. Unpack both over your GTA Vice City
  directory and run reVC from there — it resolves the data relative to the working directory.

## Screenshots

![screenshot 1](https://gitverse.ru/api/repos/18woldemar/reVC/media/branch/vercetti/res/images/screen1.jpg)
![screenshot 2](https://gitverse.ru/api/repos/18woldemar/reVC/media/branch/vercetti/res/images/screen2.jpg)
![screenshot 3](https://gitverse.ru/api/repos/18woldemar/reVC/media/branch/vercetti/res/images/screen3.jpg)
![screenshot 4](https://gitverse.ru/api/repos/18woldemar/reVC/media/branch/vercetti/res/images/screen4.jpg)

## Improvements

We have implemented a number of changes and improvements to the original game.
They can be configured in `core/config.h`.
Some of them can be toggled at runtime, some cannot.

* Fixed a lot of smaller and bigger bugs
* User files (saves and settings) stored in GTA root directory
* Settings stored in reVC.ini file instead of gta_vc.set
* Debug menu to do and change various things (Ctrl-M to open)
* Debug camera (Ctrl-B to toggle)
* Rotatable camera
* XInput controller support (Windows)
* No loading screens between islands ("map memory usage" in menu)
* Rendering
  * Widescreen support (properly scaled HUD, Menu and FOV)
  * PS2 MatFX (vehicle reflections)
  * PS2 alpha test (better rendering of transparency)
  * Xbox vehicle rendering
  * Xbox world lightmap rendering (needs Xbox map)
  * Xbox ped rim light
  * Xbox screen rain droplets
  * More customizable colourfilter
* Menu
  * More options
  * Controller configuration menu
  * ...
* Can load DFFs and TXDs from other platforms, possibly with a performance penalty
* ...

## Credits for work this fork drew on

Two projects for the retail executable were read while doing the above, both MIT.
Neither is vendored and no code was copied from either — what came across is named
in a comment at every site that used it.

* **[SilentPatch](https://github.com/CookiePLMonster/SilentPatch)** by Silent
  (CookiePLMonster). Its changelog and, more usefully, its source were read end to end
  for both Vice City and GTA III. Most of what came out was not a port at all: it
  pointed at places where *our* code was half-done, and the fixes are written against
  the decompiled source rather than lifted. One thing IS taken verbatim and is theirs —
  the `[DrawBackfaces]` model list in `SilentPatchVC.ini`, which they in turn credit to
  `DrawBackfaces.txt` from the mobile ports. `tools/fix_interior_areas.py` also applies
  their `*.ipl.diff` files, which are not shipped here: point the script at a checkout
  of theirs.
* **[project2dfx](https://github.com/ThirteenAG/III.VC.SA.IV.Project2DFX)** by
  ThirteenAG. The LOD lights are their idea, and reading their source is what fixed
  ours — the distance model, the cross-fade, the sub-pixel cutoff and the fog term are
  theirs, and their collector is what showed our census was counting a building once
  per sector it covered. No data file is shipped: our table is built from the game's
  own models at load.

Also read, and credited where used: **plugin-sdk** (DK22Pac, zlib) and
**gta-reversed-modern** for questions about how San Andreas does something.

## Modding

Asset modifications (models, texture, handling, script, ...) should work the same way as with original GTA for the most part.

Mods that make changes to the code (dll/asi, CLEO, limit adjusters) will *not* work.
Some things these mods do are already implemented in reVC (much of SkyGFX, GInput, SilentPatch, Widescreen fix),
others can easily be achieved (increasing limis, see `config.h`),
others will simply have to be rewritten and integrated into the code directly.
Sorry for the inconvenience.

## Building from Source  

When using premake, you may want to point GTA_VC_RE_DIR environment variable to GTA Vice City root folder if you want the executable to be moved there via post-build script.

Clone this fork with `git clone --recursive -b vercetti https://gitverse.ru/18woldemar/reVC.git reVC`. Then `cd reVC` into the cloned repository. (Upstream itself no longer exists — see [History](#history). The `-b miami` branch here is a copy of its last state; the same code also survives in mirrors such as [mrxenginner/reVC](https://github.com/mrxenginner/reVC), which is where the wiki links below point.)

<details><summary>Android</summary>

The Android port here is this fork's own, so upstream's walkthrough does not describe it.
The project is `android/launcher`; the native libraries it needs are fetched by
`android/setup_libs.sh` first. The build has two Gradle product flavors, `stock` and
`ragdoll`, so there is no plain `assembleDebug`:

```
bash android/setup_libs.sh
cd android/launcher
./gradlew assembleStockDebug        # or assembleRagdollDebug for the Jolt ragdolls
```

Android Studio works as well — open `android/launcher` and pick the variant in the Build
Variants panel. A release build is what `tools/release-build.py` does, one APK per ABI.

Upstream's original page, for the parts that are still the same:
[Building on Android](https://github.com/mrxenginner/reVC/wiki/Building-on-Android) (their
wiki, kept alive in a mirror).

</details>

<details><summary>Linux Premake</summary>

Distro packages: `glfw`, `openal`, `libsndfile`, `mpg123`, `libvorbis` (plus `opus` for
`--with-opus`), and the X11 development headers on a bare container.

```
./premake5Linux --with-librw gmake2            # add --with-ragdoll for the Jolt ragdolls
cd build && make config=release_linux-amd64-librw_gl3_glfw-oal -j$(nproc)
```

For Vulkan, swap the renderer in the configuration name — the same generate covers both:

```
cd build && make config=release_linux-amd64-librw_vulkan_glfw-oal -j$(nproc)
```

The configuration name is derived from the premake options rather than being a plain
`release_x86_64` — the graphics and audio backends are baked into it. Run `make help` in
`build/` for the full list. The binary lands in `bin/<config>/Release/`; copy or symlink it
into the game data directory and run it from there, since the data is resolved relative to
the working directory.

More detail, including the original walkthrough:
[Building on Linux](https://github.com/mrxenginner/reVC/wiki/Building-on-Linux) (upstream's
wiki, kept alive in a mirror).

</details>

<details><summary>Linux CMake</summary>

No conan: librw carries no `conanfile.py` any more and does not need one, so the old
`conan export vendor/librw librw/master@` step could not work. CMake builds the submodule
directly. These are the commands a release is built with.

```
sudo apt-get install -y ninja-build libglfw3-dev libopenal-dev libmpg123-dev libsndfile1-dev \
                        libgl1-mesa-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
cmake -S . -B build -G Ninja \
      -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DREVC_AUDIO=OAL -DREVC_WITH_OPUS=OFF \
      -DLIBRW_PLATFORM=GL3 -DLIBRW_GL3_GFXLIB=GLFW
cmake --build build --parallel
```

Add `-DREVC_RAGDOLL=ON` for the Jolt ped ragdolls. `-DLIBRW_PLATFORM=VULKAN` builds the
Vulkan renderer instead, and takes no `LIBRW_GL3_GFXLIB` — it needs the Vulkan headers and
loader from your distribution (`vulkan-headers`, `vulkan-icd-loader` or the equivalent).
A cross build for Windows needs two things mingw does not ship, and `tools/win-vulkan.sh`
makes both from the system's own headers; run it once, then build the
`win-amd64-librw_vulkan_glfw-oal` configuration.
</details>

<details><summary>MacOS Premake</summary>

```
./premake5Linux --with-librw --os=macosx gmake2
cd build && make help    # the configuration names are backend-derived, as on Linux
```

Nobody here has the hardware, so this is the last state it was known to work in rather than
something tested lately. The original walkthrough:
[Building on MacOS](https://github.com/mrxenginner/reVC/wiki/Building-on-MacOS).

</details>

<details><summary>FreeBSD</summary>

The Linux instructions apply as they are, with the same dependencies from ports or packages;
premake's `gmake2` output builds with GNU make (`gmake`). The original walkthrough:
[Building on FreeBSD](https://github.com/mrxenginner/reVC/wiki/Building-on-FreeBSD).

</details>

<details><summary>Nintendo Switch</summary>

The toolchain is devkitPro; `tools/setup-toolchains.sh` installs it into a user prefix
without root, and `tools/switch-build.sh` runs the build (under `bwrap`, because devkitPro
refers to `/opt/devkitpro` by absolute path):

```
tools/setup-toolchains.sh --check   # what is here, what is missing
tools/switch-build.sh               # REVC_RAGDOLL=OFF for the stock variant
```

The result is a `.tar.xz` with the NRO in `build-switch/`. It has been run under the Ryujinx
emulator only — see the note above.

</details>

<details><summary>Windows</summary>

Assuming you have Visual Studio 2015/2017/2019/2022:
- Run one of the `premake-vsXXXX.cmd` variants on root folder.
- Open build/reVC.sln with Visual Studio and compile the solution.
    
Microsoft recently discontinued its downloads of the DX9 SDK. You can download an archived version here: https://archive.org/details/dxsdk_jun10

**If you choose OpenAL on Windows** the executable needs `OpenAL32.dll` (from
`vendor/openal-soft/dist/Win64/` or `Win32/`) and `libmpg123-0.dll` (from `vendor/mpg123/`)
beside it; exit code 53 on startup means one of the two is missing. The longer version:
[Running OpenAL build on Windows](https://github.com/mrxenginner/reVC/wiki/Running-OpenAL-build-on-Windows).
</details>

> :information_source: premake has an `--with-lto` option if you want the project to be compiled with Link Time Optimization.

> :information_source: There are various settings in [config.h](https://gitverse.ru/18woldemar/reVC/content/vercetti/src/core/config.h), you may want to take a look there.

> :information_source: reVC uses a completely homebrew RenderWare-replacement rendering engine, [librw](https://github.com/aap/librw/). It comes as a submodule — pointed at [this fork's own librw](https://gitverse.ru/18woldemar/librw) (`revc` branch), which carries the changes the graphics work needed, so `--recursive` is not optional here. You can still point the `LIBRW` environment variable at a librw of your own.

If you feel the need, you can also use CodeWarrior 7 to compile reVC using the supplied codewarrior/reVC.mcp project - this requires the original RW34 libraries, and the DX8 SDK. The build is unstable compared to the MSVC builds though, and is mostly meant to serve as a reference.

## Contributing

The rules below are **upstream's**, kept because they are what the reversed code was
written to. There is nowhere upstream left to send a patch to (see [History](#history)),
so in practice they apply to this repository. This fork does not hold itself to them — the
ragdolls are exactly the kind of custom feature they rule out — but everything it adds
still goes behind a build flag or a menu switch, off by default, so the stock game is
always one setting away.

As long as it's not linux/cross-platform skeleton/compatibility layer, all of the code on the repo that's not behind a preprocessor condition(like FIX_BUGS) are **completely** reversed code from original binaries.  

We **don't** accept custom codes, as long as it's not wrapped via preprocessor conditions, or it's linux/cross-platform skeleton/compatibility layer.

We accept only these kinds of PRs;

- A new feature that exists in at least one of the GTAs (if it wasn't in III/VC then it doesn't have to be decompilation)  
- Game, UI or UX bug fixes (if it's a fix to original code, it should be behind FIX_BUGS)
- Platform-specific and/or unused code that's not been reversed yet
- Makes reversed code more understandable/accurate, as in "which code would produce this assembly".
- A new cross-platform skeleton/compatibility layer, or improvements to them
- Translation fixes, for languages original game supported
- Code that increase maintainability  

We have a [Coding Style](https://gitverse.ru/18woldemar/reVC/content/vercetti/CODING_STYLE.md) document that isn't followed or enforced very well.

Do not use features from C++11 or later.


## History

re3 was started sometime in the spring of 2018,
initially as a way to test reversed collision and physics code
inside the game.
This was done by replacing single functions of the game
with their reversed counterparts using a dll.

After a bit of work the project lay dormant for about a year
and was picked up again and pushed to github in May 2019.
At the time I (aap) had reversed around 10k lines of code and estimated
the final game to have around 200-250k.
Others quickly joined the effort (Fire_Head, shfil, erorcun and Nick007J
in time order, and Serge a bit later) and we made very quick progress
throughout the summer of 2019
after which the pace slowed down a bit.

Due to everyone staying home during the start of the Corona pandemic
everybody had a lot of time to work on re3 again and
we finally got a standalone exe in April 2020 (around 180k lines by then).

After the initial excitement and fixing and polishing the code further,
reVC was started in early May 2020 by starting from re3 code,
not by starting from scratch replacing functions with a dll.
After a few months of mostly steady progress we considered reVC
finished in December.

Since then we have started reLCS, which is currently work in progress.

### How that history ended

The paragraphs above are upstream's own, written while the project was alive. It is not any
more, and since every link in this file used to point at it, here is what happened.

On **19 February 2021** Take-Two Interactive sent GitHub a DMCA notice against re3 and reVC,
and both repositories went down together with hundreds of forks. The developers filed
counter-notices; Take-Two did not sue within the fortnight the DMCA gives it, and GitHub put
the code back in **May and June 2021**.

Take-Two sued instead. In **September 2021** it filed suit in California against four of the
developers by name — Angelo Papenhoff, Theo Morra, Eray Orçunus and Adrian Graber — and on
**29 September** sent GitHub a letter saying so. The repositories came down again the next
day, this time for good: `github.com/GTAmodding/re3` still answers **451** today, and GitHub's
own record of it is in [github/dmca](https://github.com/github/dmca/blob/master/2021/09/2021-09-29-take-two-legal-action/2021-09-29-take-two-legal-action.md).

The case (*Take-Two Interactive Software, Inc. v. Papenhoff et al.*) never reached a ruling on
whether reverse engineering a game you own is fair use. The parties agreed a settlement in
principle in February 2023 and the claims against the named defendants were dismissed **with
prejudice on 3 April 2023**. The terms are not public. The repositories were never restored.

What survived, survived as forks and mirrors, and they keep being taken down one by one — the
notice of **25 April 2025** removed `halpz/re3`, among others. That is why this fork lives on
GitVerse rather than GitHub, why the whole tree plus its history is archived off-platform, and
why some of the links above go to a mirror instead of to the project that wrote the code.

None of this is a licence to complain to anyone: reversing a game engine is what this code is,
and the people who did it took the risk in the open under their own names. Credit for
everything below the fork line stays theirs.


## License

We don't feel like we're in a position to give this code a license.\
The code should only be used for educational, documentation and modding purposes.\
We do not encourage piracy or commercial use.\
Please keep derivate work open source and give proper credit.
