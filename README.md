<img src="https://gitverse.ru/api/repos/18woldemar/re3/media/branch/claude/res/images/logo_1024.png" alt="re3 logo" width="200">

## Intro

In this repository you'll find the fully reversed source code for GTA III ([master](https://gitverse.ru/18woldemar/re3/content/master) branch). Vice City lives in a repository of its own, [reVC](https://gitverse.ru/18woldemar/reVC) — upstream kept it on re3's `miami` branch, which is gone with the rest of upstream (see [History](#history)).

It has been tested and works on Windows, Linux, MacOS and FreeBSD, on x86, amd64, arm and arm64;
this fork adds Android and Nintendo Switch builds and drops macOS, which nobody here has the
hardware to test.\
Rendering is handled either by original RenderWare (D3D8)
or the reimplementation [librw](https://github.com/aap/librw) (D3D9, OpenGL 2.1 or above, OpenGL ES 2.0 or above, Vulkan).\
Audio is done with MSS (using dlls from original GTA) or OpenAL.

The project was also ported to the Nintendo Switch, the PlayStation Vita and the Wii U. All
three of those repositories are gone from GitHub (see [History](#history)); this fork builds
for the Switch itself — see the release list below.

Upstream could not build for PS2 or Xbox, and neither can this fork.

## This fork

Upstream re3 plus the following:

* **A Vulkan renderer.** The whole backend, written for this fork: the world, the HUD, the
  colour filter, the Neo pipelines, the screen droplets and the leeds-like renderer. It
  draws the same picture as the OpenGL build — the two differ by 0.038%, where two runs of
  the same build differ by 0.047%. A separate build rather than a setting: the release files
  with `vulkan` in the name are that renderer, on the 64-bit platforms.
* **An Android port** — SAF folder picker on first launch, gamepad-only frontend, TV and
  leanback support.
* **A finished Russian menu** — the localization itself comes from upstream; the options
  this fork and re3 added stood in English in an otherwise Russian menu and are translated
  now, and four double-encoded lines are repaired. Radio stations keep their English names.
* **San Andreas-style aiming on a gamepad.** With the free camera on, holding aim turns the
  body to face the camera and the stick strafes, the way San Andreas does it. The constants
  are read off SA's own code rather than guessed at. GTA III wires the pad differently
  enough that this is its own implementation, not the Vice City one moved across.
* **LOD lights** — the distant window and street lights, in the spirit of project2dfx
  (credited below) and switchable in the menu. No data file is shipped: the table is built
  at load from the game's own models.
* **Gamepad vibration on Linux and Android.** It only ever existed on the Switch: the
  desktop and Android skeletons carried empty stubs, so the setting in the menu drove
  nothing. Linux goes through evdev directly, Android through SDL.
* **Frame-rate and stock-game fixes**, from a sweep of frame-rate-dependent code and from
  reading SilentPatch's source (credited below).

Releases carry eleven files:

    re3-<version>-win-x64.zip             re3-<version>-linux-x86_64.tar.xz
    re3-<version>-win-x86.zip             re3-<version>-linux-aarch64.tar.xz
    re3-<version>-switch-aarch64.tar.xz   re3-<version>-android-arm64-v8a.apk
    re3-<version>-android-armeabi-v7a.apk re3-<version>-gamefiles.zip

The files with `vulkan` in the name are the same builds on the Vulkan renderer. It is
64-bit only, and not on the Switch — those platforms ship the OpenGL build alone:

    re3-<version>-vulkan-win-x64.zip      re3-<version>-vulkan-linux-x86_64.tar.xz
    re3-<version>-vulkan-android-arm64-v8a.apk

Each file names the architecture the way its own platform does: Google's ABI names on
Android, x64 as Windows installers spell it, x86_64 as `uname` reports it. The Android
APKs carry **one** architecture each — a phone needs one of them, not both.

The Linux aarch64 build is cross-compiled on an x86_64 machine — see
`tools/linux-arm64-sysroot.sh`. There is no macOS build any more: no hardware.

The **Switch** build runs under the Ryujinx emulator, but nobody has run it on the console
itself. Treat hardware as untested.

Sister project: [reVC](https://gitverse.ru/18woldemar/reVC), the same treatment for Vice
City, which additionally carries Jolt-driven ragdolls. The two share their build tooling
on purpose — `tools/release-build.py` here is the same script with this game's shape.

## Installation

- re3 requires PC game assets to work, so you **must** own [a copy of GTA III](https://store.steampowered.com/app/12100/Grand_Theft_Auto_III/).
- Take a build from [Releases](https://gitverse.ru/18woldemar/re3/releases), or build it yourself (see [Building from Source](#building-from-source) below).
- A release is split in two: the archive for your platform holds the executable (plus
  `OpenAL32.dll` and `libmpg123-0.dll` in the Windows ones), and `gamefiles.zip` holds the
  data files the game needs on top of your own copy. Unpack both over your GTA III directory
  and run re3 from there — it resolves the data relative to the working directory. A build of
  your own goes in the same place, together with the contents of `gamefiles/`.

## Screenshots

![screenshot 1](https://gitverse.ru/api/repos/18woldemar/re3/media/branch/claude/res/images/screen1.jpg)
![screenshot 2](https://gitverse.ru/api/repos/18woldemar/re3/media/branch/claude/res/images/screen2.jpg)
![screenshot 3](https://gitverse.ru/api/repos/18woldemar/re3/media/branch/claude/res/images/screen3.jpg)
![screenshot 4](https://gitverse.ru/api/repos/18woldemar/re3/media/branch/claude/res/images/screen4.jpg)

## Improvements

We have implemented a number of changes and improvements to the original game.
They can be configured in `core/config.h`.
Some of them can be toggled at runtime, some cannot.

* Fixed a lot of smaller and bigger bugs
* User files (saves and settings) stored in GTA root directory
* Settings stored in re3.ini file instead of gta3.set
* Debug menu to do and change various things (Ctrl-M to open)
* Debug camera (Ctrl-B to toggle)
* Rotatable camera
* XInput controller support (Windows)
* No loading screens between islands ("map memory usage" in menu)
* Skinned ped support (models from Xbox or Mobile)
* Rendering
  * Widescreen support (properly scaled HUD, Menu and FOV)
  * PS2 MatFX (vehicle reflections)
  * PS2 alpha test (better rendering of transparency)
  * PS2 particles
  * Xbox vehicle rendering
  * Xbox world lightmap rendering (needs Xbox map)
  * Xbox ped rim light
  * Xbox screen rain droplets
  * More customizable colourfilter
* Menu
  * Map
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
  (CookiePLMonster). Its source, more than its changelog, is the index worth reading.
  Several of the fixes here are not ports: they are places where *our* code was
  half-done and their list pointed at them. Three more were found in Vice City first
  and turned out to be the same code in both games.
* **[project2dfx](https://github.com/ThirteenAG/III.VC.SA.IV.Project2DFX)** by
  ThirteenAG. The LOD lights are their idea, and their source is where the distance
  model, the cross-fade, the sub-pixel cutoff and the fog term come from. No data file
  is shipped: our table is built from the game's own models at load.

Research by **Nick007J** reached us through SilentPatch as well — the helicopter dust
cache and the roadblock heading are his findings.

## Modding

Asset modifications (models, texture, handling, script, ...) should work the same way as with original GTA for the most part.

CLEO scripts work with [CLEO Redux](https://github.com/cleolibrary/CLEO-Redux).

Mods that make changes to the code (dll/asi, limit adjusters) will *not* work.
Some things these mods do are already implemented in re3 (much of SkyGFX, GInput, SilentPatch, Widescreen fix),
others can easily be achieved (increasing limis, see `config.h`),
others will simply have to be rewritten and integrated into the code directly.
Sorry for the inconvenience.

## Building from Source  

When using premake, you may want to point GTA_III_RE_DIR environment variable to GTA3 root folder if you want the executable to be moved there via post-build script.

Clone this fork with `git clone --recursive -b claude https://gitverse.ru/18woldemar/re3.git re3`. Then `cd re3` into the cloned repository. `--recursive` matters: the librw submodule is pinned to our fork of it. (Upstream itself no longer exists — see [History](#history). The `master` branch here is a copy of its last state; the same code also survives in mirrors such as [mrxenginner/re3](https://github.com/mrxenginner/re3).)

<details><summary>Android</summary>

The Android port here is this fork's own; upstream had none. The project is
`android/launcher`, and the native libraries it needs are fetched by `android/setup_libs.sh`
first:

```
bash android/setup_libs.sh
cd android/launcher
./gradlew assembleDebug
```

Android Studio works as well — open `android/launcher`. A release build is what
`tools/release-build.py` does, one APK per ABI.

</details>

<details><summary>Linux Premake</summary>

Upstream's wiki page for this is gone with upstream, so here is the short form. Distro
packages: `glfw`, `openal`, `libsndfile`, `mpg123`, `libvorbis` (plus `opus` for
`--with-opus`), and the X11 development headers on a bare container.

```
./premake5Linux --with-librw gmake2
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
      -DRE3_AUDIO=OAL -DRE3_WITH_OPUS=OFF \
      -DLIBRW_PLATFORM=GL3 -DLIBRW_GL3_GFXLIB=GLFW
cmake --build build --parallel
```

`-DLIBRW_PLATFORM=VULKAN` builds the Vulkan renderer instead, and takes no
`LIBRW_GL3_GFXLIB` — it needs the Vulkan headers and loader from your distribution
(`vulkan-headers`, `vulkan-icd-loader` or the equivalent). A cross build for Windows needs
two things mingw does not ship, and `tools/win-vulkan.sh` makes both from the system's own
headers; run it once, then build the `win-amd64-librw_vulkan_glfw-oal` configuration.
</details>

<details><summary>MacOS Premake</summary>

```
./premake5Linux --with-librw --os=macosx gmake2
cd build && make help    # the configuration names are backend-derived, as on Linux
```

Nobody here has the hardware, so this is the last state it was known to work in rather than
something tested lately.

</details>

<details><summary>FreeBSD</summary>

The Linux instructions apply as they are, with the same dependencies from ports or
packages; premake's `gmake2` output builds with GNU make (`gmake`).

</details>

<details><summary>Nintendo Switch</summary>

The toolchain is devkitPro; `tools/setup-toolchains.sh` installs it into a user prefix
without root, and `tools/switch-build.sh` runs the build (under `bwrap`, because devkitPro
refers to `/opt/devkitpro` by absolute path):

```
tools/setup-toolchains.sh --check   # what is here, what is missing
tools/switch-build.sh
```

The result is a `.tar.xz` with the NRO in `build-switch/`. It has been run under the Ryujinx
emulator only — see the note above.

</details>

<details><summary>Windows</summary>

Assuming you have Visual Studio 2015/2017/2019:
- Run one of the `premake-vsXXXX.cmd` variants on root folder.
- Open build/re3.sln with Visual Studio and compile the solution.

Microsoft recently discontinued its downloads of the DX9 SDK. You can download an archived version here: https://archive.org/details/dxsdk_jun10

**If you choose OpenAL on Windows** the executable needs `OpenAL32.dll` (from
`vendor/openal-soft/dist/Win64/` or `Win32/`) and `libmpg123-0.dll` (from `vendor/mpg123/`)
beside it. Exit code 53 on startup means one of the two is missing.
</details>

> :information_source: premake has an `--with-lto` option if you want the project to be compiled with Link Time Optimization.

> :information_source: There are various settings in [config.h](https://gitverse.ru/18woldemar/re3/content/claude/src/core/config.h), you may want to take a look there.

> :information_source: re3 uses a completely homebrew RenderWare-replacement rendering engine, [librw](https://github.com/aap/librw/). It comes as a submodule — pointed at [this fork's own librw](https://gitverse.ru/18woldemar/librw) (`revc` branch), so `--recursive` is not optional here. You can still point the `LIBRW` environment variable at a librw of your own.

If you feel the need, you can also use CodeWarrior 7 to compile re3 using the supplied codewarrior/re3.mcp project - this requires the original RW33 libraries, and the DX8 SDK. The build is unstable compared to the MSVC builds though, and is mostly meant to serve as a reference.

## Contributing

The rules below are **upstream's**, kept because they are what the reversed code was
written to. There is nowhere upstream left to send a patch to (see [History](#history)), so
in practice they apply to this repository. This fork does not hold itself to them, but
everything it adds still goes behind a build flag or a menu switch, off by default, so the
stock game is always one setting away.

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

We have a [Coding Style](https://gitverse.ru/18woldemar/re3/content/claude/CODING_STYLE.md) document that isn't followed or enforced very well.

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
