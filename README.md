# NarutoStorm3iOS

**Naruto Shippuden: Ultimate Ninja Storm 3 Full Burst for Xbox 360, statically recompiled to native ARM64 for iOS with direct Metal rendering.**

ReXGlue translates the game's executable. The app reads levels, movies and sound from the player's own disc image. This repository contains the build scripts, host code and patches. Keep the image, generated sources, compiled app, signing material and shader recordings private.

## Contents

[Status](#status) · [How it works](#how-it-works) · [What you need](#what-you-need) · [Build](#build) · [Install and run](#install-and-run) · [Controls](#controls-hud-and-settings) · [Performance](#performance) · [Technical notes](#technical-notes) · [Repository layout](#repository-layout) · [License](#license)

## Status

| Area | Observed behavior |
| --- | --- |
| iPhone Duo | First launch, 4 minutes: the shader build, then the game at its 30 FPS cap. No crash |
| macOS | Title, menus, creating and loading a save, the story's prologue with the Nine-Tails fight, free battles on 13 of the 40 stages with random teams, and parts of the story battles against Gaara and Sasuke. The renderer paused and resumed |
| Disc | The executable's hash verified |

### Known issues

- One unattended Mac session crashed on the mode menu, seconds after a scripted gamepad had opened Online Battle by mistake and gone back. The cause is not diagnosed.
- Online Battle needs Xbox LIVE. The game says so and returns to the menu.
- The story has not been played through. Its later battles, Survival, Tournament, Practice and Challenge Missions have not been opened.
- Leaving the app and coming back has been checked on the Mac only, with the same renderer pause the phone uses.

## How it works

```mermaid
flowchart LR
  ISO[Disc image] --> V[Verify and stage]
  V --> X[default.xex]
  X --> R[ReXGlue] --> C[C++] --> A[ARM64 app]
  ISO --> A
  A --> M[XeniOS Metal renderer]
```

| Component | Role |
| --- | --- |
| CPU | ReXGlue 0.13.1 translates PowerPC functions ahead of time |
| GPU | The Metal driver translates Xbox 360 shaders and records pipelines |
| System | The patched runtime handles guest memory, files and input. RemoteIO plays sound on iOS |

## What you need

Use an Apple Silicon Mac with Xcode, the iPhoneOS SDK, CMake 3.25 or later, Ninja, Python 3, the ReXGlue 0.13.1 ARM64 SDK, MoltenVK and a Release Ninja build of XeniOS. The Metal driver requires iOS 26 or later. Use your own development signing identity and provisioning profile.

### Verified disc revision

| Title ID | Media ID | Version | Disc |
| --- | --- | --- | --- |
| 4E4D085C | 2576927D | 0.0.0.9 | 1 of 1 |

[disc-manifest.json](disc-manifest.json) pins the executable hash.

## Build

Run from the project root. Use a private working directory under `local/`.

### 1. Translate the game code

```sh
rexglue_sdk='/path/to/extracted/rexglue-sdk'
iso='/path/to/Naruto Shippuden - Ultimate Ninja Storm 3 Full Burst.iso'
python3 stage.py "$iso"
(cd local && "$rexglue_sdk/bin/rexglue" codegen nuns3_manifest.toml)
```

`stage.py` verifies the disc and extracts `default.xex`. Codegen translates about 43,700 functions.

### 2. Build the iOS runtime

The released ReXGlue 0.13.1 libraries target macOS, so the runtime is built from source with the [runtime patches](runtime-patches) applied. Set `moltenvk_ios` to the full path of `static/MoltenVK.xcframework/ios-arm64/libMoltenVK.a` in the MoltenVK package.

```sh
git clone --branch v0.13.1 --recurse-submodules \
  https://github.com/rexglue/rexglue-sdk.git local/rexglue-source
for patch in runtime-patches/*.patch; do
  git -C local/rexglue-source apply "$PWD/$patch" || exit 1
done
moltenvk_ios='/path/to/ios-arm64/libMoltenVK.a'
ios_sdk=$(xcrun --sdk iphoneos --show-sdk-path)
cmake -S local/rexglue-source -B local/rexglue-source/out/build/ios-arm64 -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_MACOSX_BUNDLE=OFF \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_TRACY=OFF \
  -DIconv_IS_BUILT_IN=OFF -DIconv_LIBRARY="$ios_sdk/usr/lib/libiconv.tbd" \
  -DREXGLUE_IOS_MOLTENVK_LIBRARY="$moltenvk_ios"
cmake --build local/rexglue-source/out/build/ios-arm64 --parallel 8 --target \
  rexapp rexxam rexxbdm rexfilesystem rexapu rexhid rexui rexgpu-xenos-vulkan \
  rexapu-sdl3 rexhid-sdl3 rexui-sdl3
```

The app expects the finished `.dylib` files in `local/rexglue-source/out/ios-arm64`.

### 3. Build the Metal driver

Build XeniOS for iOS first. The driver applies the [renderer patches](metal-driver/patches) to local copies of the affected source files. When Xcode has replaced the SDK version the XeniOS build was configured with, the scripts use the installed SDK.

```sh
XENIOS_SOURCE='/path/to/XeniOS' \
XENIOS_BUILD='/path/to/XeniOS/ios-release-build' \
REXGLUE_SDK="$rexglue_sdk" \
  metal-driver/build-ios.sh
```

The result is `local/xenios-gpu/ios/librexgpu-xenos-metal.dylib`.

### 4. Build the app

```sh
cmake -S ios-app -B local/build-ios -G Ninja \
  -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 \
  -DCMAKE_BUILD_TYPE=Release -DREXGLUE_RECOMP_OPTIMIZATION=O1 \
  -DREXGLUE_SDK="$rexglue_sdk" -DREXGLUE_IOS_SOURCE="$PWD/local/rexglue-source" \
  -DNUNS3_METAL_DRIVER="$PWD/local/xenios-gpu/ios/librexgpu-xenos-metal.dylib"
cmake --build local/build-ios --parallel 8
```

Place your own recorded `4E4D085C.xsh` and `4E4D085C.metal.xpso` in `local/shader-store/` before configuring to bundle them. Without recordings the app builds each pipeline on first use. See [Shader compilation](#shader-compilation).

### Windowed macOS build for testing

Build XeniOS for macOS with Ninja and LTO disabled. Set `XENIOS_SOURCE` and `XENIOS_BUILD` to the source and Mac build directories, respectively.

```sh
REXGLUE_SDK="$rexglue_sdk" sh metal-driver/build-mac.sh
cmake -S local -B local/build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DREXGLUE_RECOMP_OPTIMIZATION=O1 \
  -Drexglue_DIR="$rexglue_sdk/lib/cmake/rexglue"
cmake --build local/build-mac --parallel 8
cp local/xenios-gpu/librexgpu-xenos-metal.dylib local/build-mac/
local/build-mac/nuns3 --app.root="$PWD/local/mac-run" --title.game_root="$iso" \
  --gpu.driver=metal --apu.mute=true --ui.fullscreen=false --hid.shared_pads=true --kernel.headless=true
```

`NUNS3_INPUT=<file>` attaches a scripted gamepad that plays the commands written to that file ([input_script.cpp](mac-app/input_script.cpp)). The Mac build also accepts test commands there, such as `cmd scenes` and `cmd scene ccSceneBossBattleRoot03` ([test_commands.cpp](mac-app/test_commands.cpp)).

## Install and run

Sign the libraries in `local/build-ios/nuns3.app/Frameworks` first. Embed a development profile for `org.nuns3recomp.ios` and sign the app with matching entitlements. Install the signed app on the provisioned device. Use Finder file sharing to put the disc in the app's Documents folder as `Naruto Shippuden - Ultimate Ninja Storm 3 Full Burst.iso`. Preserve the spaces.

## Controls, HUD and settings

Use a gamepad or the touch controls. Press Start at the title, then choose a mode with the left stick. In a fight B attacks, Y charges chakra, A jumps, X throws shuriken, and LB and RB call the two support characters. Start pauses. The overlay includes a movable control layout, Fit and Fill modes, frame rate, memory and thermal status.

In Settings, **Background shader compilation** takes effect after fully closing and reopening the game. It defaults to off. Turning it on can reduce pauses when new effects appear, but some draws still have to wait and effects can briefly look wrong. Both modes prebuild recorded pipelines at launch.

## Performance

The game runs at its own cap of 30 frames per second.

On the iPhone Duo, the first launch lasted 4 minutes at thermal state 2. Its 22 windows of 300 frames averaged 29.8 FPS, and 15 of them measured 29.9 FPS or more. The first window, during startup, measured 28.5 FPS with a longest frame of 282 ms. In the other 21 the lowest was 29.3 FPS, the longest frame took 164 ms and 18 of 6,300 frames took over 50 ms. The GPU was 10–65% busy, the game used 0.8–1.4 processor cores, and Metal used at most 815 MB with about 2.6 GB left of the app's limit.

That first launch built 465 pipelines in 4.5 seconds on the phone. The session added 5 more.

On an Apple Silicon Mac, muted, a free battle session of 30 windows averaged 29.4 FPS, with the lowest at 26.5 FPS, while other programs kept the processor fully loaded. The GPU was 2–11% busy.

## Technical notes

The [manifest](nuns3_manifest.toml) names the game's `setjmp` and `longjmp` and translates `vexptefp` exactly. No functions or jump tables had to be declared. [game_fixes.cpp](game_fixes.cpp) holds the hooks into the game's code.

### Waiting for the GPU

The Direct3D library in the game checks whether the GPU has caught up with `sub_82745670` and calls it again at once while the answer is "not yet". Its pauses translate to nothing, so a waiting thread would spin a whole core. The hook yields to other threads for the first millisecond of a wait and then sleeps 0.1 ms between checks. It was in place before the first run, so there is no measurement without it.

### Thread names

The game names its threads from outside. In the runtime, a name that arrives while the new thread is still storing its own first name can free the same text twice and end the app, as seen in other ports. Names that arrive before the thread has started are dropped. They only serve debuggers.

### Shader compilation

The app merges bundled recordings into its cache and displays **Preparing shaders** while Metal builds stored pipelines. A previously unseen shader can pause the game on first use. The store recorded so far holds 159 shaders and 564 pipelines, from the Mac and the first session on the phone. On macOS it is under `~/Library/Caches/rexgpu-xenos-metal/shaders/shareable/`. Use [the merge tool](tools/merge_shader_store.py) with only this title's recordings. Keep the files private because they contain game code.

### Opening scenes for testing

The game keeps its screens on a stack of named scenes. The Mac test build can print that stack (`cmd scenes`) and open a scene by name from the mode menu, such as the nine story battles `ccSceneBossBattleRoot00` to `ccSceneBossBattleRoot08`. Together with the game's own COM VS COM battles this is how shaders were recorded. `cmd unlock` opens the whole roster for a test; do not save afterwards. The phone build does not contain these commands.

### Occlusion queries

The renderer's iOS default (`fast`) was compared with `strict` on the Mac in a paused story battle, 12 pictures each. Both drew the same scene, with similar small changes between pictures around the menu's moving text.

### Leaving the app

On iOS the app asks the Metal driver to finish its work and stop (`RexMetalSetPaused`) when it loses the foreground, and resumes it on return. On the Mac the scripted gamepad makes the same call: pauses of 5 s, 0.3 s and 45 s each reported the GPU idle, and play went on afterwards.

### Runtime patches

| Patch | Purpose |
| --- | --- |
| [0001](runtime-patches/0001-darwin-vm-region.patch) | Memory region queries on Darwin |
| [0002](runtime-patches/0002-ios-runtime-build.patch) | Build the runtime libraries for iPhoneOS |
| [0003](runtime-patches/0003-ios-metal-presentation.patch) | Present through the UIKit window's Metal layer |
| [0004](runtime-patches/0004-ios-guest-memory.patch) | Guest memory backing on iOS |
| [0005](runtime-patches/0005-stream-large-disc-images.patch) | Read large disc images in chunks when a whole-file mapping fails |
| [0006](runtime-patches/0006-ios-gpu-timing.patch) | GPU timing for the HUD |
| [0007](runtime-patches/0007-sdl-display-pixel-density.patch) | Selectable output pixel density |
| [0008](runtime-patches/0008-integer-resolve-destinations.patch) | Correct integer-format render-target copies |
| [0009](runtime-patches/0009-readback-size-limit.patch) | `gpu.xenos.readback_resolve_max_kb` |
| [0010](runtime-patches/0010-idle-yield-sleep.patch) | Idle workers sleep instead of spinning |
| [0011](runtime-patches/0011-guest-memory-uploads-at-submission-start.patch) | `gpu.vulkan.upload_guest_memory_at_submission_start` |
| [0012](runtime-patches/0012-pause-gpu-while-inactive.patch) | Stop GPU work while the app is not active |
| [0013](runtime-patches/0013-resolve-to-texture.patch) | `gpu.xenos.resolve_to_texture` |
| [0014](runtime-patches/0014-no-placeholder-pipelines.patch) | No render-thread stalls for shader compilation |
| [0015](runtime-patches/0015-reset-gpu-ring-on-initialization.patch) | Reset both GPU ring positions when a ring is initialized again |
| [0016](runtime-patches/0016-memexport-readback-changed-words.patch) | Copy back only the words a shader export changed |
| [0017](runtime-patches/0017-stream-large-packages.patch) | Read large STFS packages in chunks when a whole-file mapping fails |

Patches 0008, 0009 and 0011–0016 apply to the Vulkan fallback. On Metal, the app calls `RexMetalSetPaused` when it loses foreground access.

## Repository layout

| Path | Contents |
| --- | --- |
| `ios-app/`, `ios-cpu/` | UIKit host, controls, audio and CPU build |
| `mac-app/` | Windowed test host and scripted SDL gamepad |
| `metal-driver/` | Renderer adapter, patches and build scripts |
| `tools/`, `templates/` | Disc verification, shader merging and registration template |
| `local/` | Ignored private build files |

## License

The runtime patches and registration template retain the [ReXGlue license](third-party/ReXGlue-LICENSE). The driver headers mirror XeniOS and Xenia interfaces and retain their [license notice](third-party/XeniOS-LICENSE). The game and its assets belong to their respective owners.
