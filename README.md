# LumaPort

Watch NDI® sources on big, sharp screens in your room, with a Samsung Galaxy XR or any other Android XR headset.

LumaPort receives NDI® video over the local network and shows it with as little delay, and as true to the source, as the
device allows. It is a native Android XR app: Kotlin and Jetpack XR for everything in the room, and a C++/Vulkan engine
of its own for everything between the network and the display. Phones, tablets and headsets in Home Space get the same
receiver in a window.

![A screen in the room, with its controls below and the picture settings beside it](docs/images/room.png)

*The app's own layout, panels and engine output, drawn on a computer from slightly behind the viewer's place. It is not a
photo from a headset.*

> **Before you start:** the NDI library is not part of this repository, because its licence does not allow that.
> You get it from [ndi.video](https://ndi.video) for free and choose it once in the app:
> [docs/NDI_RUNTIME.md](docs/NDI_RUNTIME.md). The built-in test pictures work without it.

## What it does

**Picture**
- Takes the picture from the NDI library with all the colour detail there is, in 8 or 16 bits: 4:2:2, or 4:4:4 from
  sources that send it, such as computer screens (NDI 6.4 or later). Converting it to RGB is done precisely, on the GPU.
- HDR10 (PQ) and HLG are passed on as HDR, or converted to normal brightness if you prefer or the display cannot show
  them (NDI 6 or later). Rec. 601, 709 and 2020 are supported; what the source declares wins, and you can overrule it.
- Scales with a high-quality filter to what the headset can actually resolve, so that text neither shimmers nor blurs.
- Interlaced sources become 50 or 60 full pictures a second.
- Brightness, contrast, saturation, sharpness and display gamma, remembered for each source.

**3D and panoramas**
- Side by side and top and bottom, full or half size, with both eyes swapped if necessary.
- 180° and 360° pictures, flat or in 3D, all around you.
- Recognised by the name of the source ("Camera SBS", "Rig VR180"). If only the picture looks like 3D, the app asks.

**Cut-outs**
- Transparency sent by the source lets your room show through, with clean edges.
- A green or blue background can be removed right in the headset, including its reflections on the subject.

**Sound**
- Comes from where the screen is, or directly with the least possible delay.
- Follows the sender's clock without clicks or slowly growing delay, and adapts its safety margin to the network.
- Channel choice, surround fold-down, reference levels, and an extra delay for lip sync.

**Room**
- Up to four screens. Move and resize each by hand; they can also come along when you walk.
- Your room, your room dimmed, or complete darkness around them.
- Moving to Home Space and back keeps the connection.
- All panels follow the text size chosen in Android's settings, up to the largest.

**For productions**
- Tally in both directions: a red or green frame for sources that are on air or in preview, and the choice to report
  yourself as watching.
- Pan, tilt, zoom, focus and stored positions for cameras that allow it. A camera never keeps moving because a panel was
  closed or the connection changed.
- NDI groups, discovery servers, fixed addresses for networks without discovery, and low-bandwidth preview.
- Measured delay, losses, irregularity and more under *Adjust → Details*, with a report to copy.

**Reliability**
- A source that disappears is picked up again as soon as it is back, also at another address.
- Nothing builds up: a picture that is overtaken by a newer one is never drawn.
- A lost graphics device, surface or audio output is rebuilt while everything else goes on.

| Sources | 3D | Details |
|---|---|---|
| ![List of sources](docs/images/sources.png) | ![3D settings](docs/images/3d.png) | ![Measurements](docs/images/details.png) |

## What you need

- A headset with Android XR, or any device with Android 14 or later and Vulkan 1.1.
- The NDI library for Android, preferably 6.4 or later ([how to get it](docs/NDI_RUNTIME.md)).
- A good network. A 1080p60 source needs roughly 130 Mbit/s, and 4K60 roughly 250 Mbit/s, so use 5 or 6 GHz Wi-Fi close to
  the access point, and connect the access point and the sender by cable.
- To build it: JDK 21 and the Android SDK. Gradle and Android Studio fetch the rest.

## Build and install

```bash
./gradlew assembleRelease
```

```bash
adb install -r app/build/outputs/apk/release/app-release.apk
```

A release build is signed with your debug key unless there is a `keystore.properties` with `storeFile`, `storePassword`,
`keyAlias` and `keyPassword`. The debug build is a separate app beside it, larger and slower.

GitHub keeps a finished app for every push as well (*Actions*, then *Artifacts* below a run). Each of those has a key of its
own, and Android accepts an update only with the same key, so uninstall the previous one first.

Then give the app the NDI library. Copy it to the headset and choose it under *Sources → Choose the file*:

```bash
adb push libndi.so /sdcard/Download/
```

## Use

- **Sources** lists what is on the network. Tap one to watch it, or the button beside it to open another screen.
- **Tap a screen** to show or hide its controls. They disappear by themselves after a while.
- **Adjust** has everything about the picture, 3D, cut-out, sound, signal and camera. **Place** has the size of the
  screen, your surroundings, and the choice to let the screens come along with you.
- Whatever you have changed gets a *Reset* beside it.

A source can also be opened from a computer:

```bash
adb shell am start -n io.github.usvg12.lumaport/.MainActivity --es source "'STUDIO (Camera 1)'"
```

## State of the project

Everything above is implemented. Automated tests cover it as far as a computer can: the engine against a genuine NDI 6.3.2
library on Linux, the app on Jetpack XR's simulated headset, and both together in a window on an emulator with Android 14.
On an emulator with Android XR, the app started in Full Space, but the computer was too slow for that system to show
anything. **It has not been run on a real headset yet.** What only a headset can show, such as the delay you can feel,
comfort, and how the system presents HDR, is still to be judged there. What NDI 6.4 adds has been tested with a stand-in for
the library only. [docs/TESTING.md](docs/TESTING.md) has a list to go through, and says how to run the tests.

Known limits:
- The NDI library decides what can be received. NDI HX sources depend on what it can decode on your device, and have not
  been tried.
- Fisheye pictures are not supported; 180° and 360° sources must be equirectangular.

## How it works

[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) explains the path of a picture from the network to the display, the decisions
behind it, and what was measured. The Unity project that this app replaces is kept in [legacy-unity](legacy-unity).

## Licences and trademarks

NDI® is a registered trademark of Vizrt NDI AB. Website: [ndi.video](https://ndi.video). This project is not affiliated with
or endorsed by Vizrt.

- The NDI header files in `engine/src/main/cpp/third_party/ndi` are © Vizrt NDI AB and under the MIT licence.
- The icons are Material Icons by Google, under the Apache License 2.0.
