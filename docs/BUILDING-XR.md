# Building Ultimate No Mercy XR

All paths are from `exe/WWFNoMercyRecomp`.

The options are in `CMakeLists.txt`: `ARCADE_XR=ON` for the OpenXR build, `ARCADE_SDL2_SOURCE`, `ARCADE_OPENXR_SDK` and
`ARCADE_VULKAN_HEADERS` for those sources, `ARCADE_FFMPEG_NONE=ON` where there is no FFmpeg (Quest). `RecompiledFuncs/` must be
made from the six-man engine's ROM, as for the desktop build. The shaders need a `dxc` that can write SPIR-V.
For the Quest, configure with the NDK's toolchain file (`arm64-v8a`, `android-29`), build `NoMercyRecompiled`, then:

    quest\build_apk.ps1 -Build <cmake folder> -GameFiles <unpacked Windows release> -Out UltimateNoMercyXR.apk

It signs with a debug key it makes, and stops if a ROM is among the files. An app to publish is then signed with your own key:

    quest\sign_release.ps1 -Apk UltimateNoMercyXR.apk -Out UltimateNoMercyXR-release.apk -Key <a .keystore outside this repository>

Built with SDL 2.30.6, OpenXR-SDK 1.1.65, the Vulkan headers 1.3.275 and NDK 28.2.13676358. `tools/xr_icon.py` draws the icon.

## For developers: files over adb

The ROM can be put in place without the panel. The `chmod` lets the app read a folder that adb made:

    adb shell mkdir -p /sdcard/Android/data/com.ultimatenomercy.xr/files/roms
    adb push nomercy.z64 /sdcard/Android/data/com.ultimatenomercy.xr/files/roms/
    adb shell chmod -R 777 /sdcard/Android/data/com.ultimatenomercy.xr/files/roms

The log: `adb pull /sdcard/Android/data/com.ultimatenomercy.xr/files/game.log`

## Settings (environment variables, for a PC)

`NM_XR_X/Y/Z` (metres), `NM_XR_SCALE` (metres per game unit, 0.00075), `NM_XR_YAW`: where the ring starts (instead of where it was left). `NM_XR_RES`: resolution scale. `NM_XR_PROBE=1`: measurements in the log.
