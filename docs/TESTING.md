# Testing

Almost everything can be tested on a computer: the engine is portable, the app's tests run in Robolectric with Jetpack XR's
simulated headset, and both use the real engine. What only a headset can show has [a list of its own](#on-a-headset).

GitHub runs all of this, except the tests with a genuine NDI library, for every push (`.github/workflows/check.yml`).

## The app and the Kotlin API

```bash
./gradlew testDebugUnitTest
```

This builds the engine for your computer first, which needs a C++20 compiler and JDK 21. Everything else comes with the
Android SDK. The tests start the whole app, in the room and in a window, with a stand-in for the NDI library
(`tests/fake_ndi`) and with the built-in pictures, and use it as a person would.

To see what the panels look like, without a device:

```bash
./gradlew :app:testDebugUnitTest --tests '*PanelPictures*' -Proborazzi.test.record=true
```

The pictures are then in `app/build/outputs/panels`, and in `panels-large-text` beside it as they are for people who have
chosen the largest text in Android's settings.

## The engine

With CMake, Ninja, a C++20 compiler and `glslc` (part of the Vulkan SDK and of the NDK):

```bash
cmake -S engine/src/main/cpp -B build/host -G Ninja
```

```bash
cmake --build build/host && ctest --test-dir build/host --output-on-failure
```

| Program | What it tests |
|---|---|
| `test_base` | Statistics, threads, JSON, text conversion |
| `test_video` | Frame layouts, colour mathematics, pacing, wrong frame rates, recognition of 3D |
| `test_audio` | Clock drift, jitter, stalls, packets and outputs of every rhythm, resampling quality, levels, channel choice |
| `test_ndi` | Loading the library, discovery, receiving, malformed input. With the stand-in, which keeps the books: every frame must be returned once, to the right receiver |
| `test_player` | Connections that break, sources that move, precision that has to be reduced, cameras that have to stop |
| `test_render` | Every pixel format, matrix, transfer function and pass against a reference calculated on the processor in double precision |
| `test_render_loop` | Windows that come and go, lost devices, frames in any order, and each step of setting up that fails once |
| `test_engine` | All of it together, also with a sender that puts nonsense into every field it can |
| `test_ndi_real` | The same with a genuine NDI library, see below |

The drawing tests need a Vulkan device and are skipped without one. A software device such as Mesa's lavapipe will do
(`mesa-vulkan-drivers` on Ubuntu). They use the Vulkan validation layers if these are installed, and any complaint is a
failure.

### With sanitizers

Use these after every change to threads or memory. Each needs a build directory of its own:

```bash
cmake -S engine/src/main/cpp -B build/asan -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DLP_SANITIZE=address,undefined
```

```bash
cmake -S engine/src/main/cpp -B build/tsan -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DLP_SANITIZE=thread
```

If the address sanitizer reports leaks that begin in `vkCreateInstance`, they are from a graphics driver. Choose the software
device then, with `VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json`.

The thread sanitizer cannot look into libraries that were not built for it. This tells it which ones to leave alone:

```bash
TSAN_OPTIONS="suppressions=$PWD/engine/src/main/cpp/tests/tsan.supp" ctest --test-dir build/tsan --output-on-failure
```

### With a genuine NDI library

If you have the NDI SDK for Linux, name its library, and `test_ndi_real` and `test_engine` send and receive real NDI on your
computer. This is how the statements about NDI in [ARCHITECTURE.md](ARCHITECTURE.md) were found. Finding sources needs
Avahi to be running.

```bash
LP_NDI_RUNTIME=/path/to/libndi.so.6 ctest --test-dir build/host --output-on-failure
```

## On a headset

None of this has been done on a real headset yet. Let it test itself first. Connect it with `adb`, wear it, and do not touch
anything for a few minutes:

```bash
./gradlew connectedDebugAndroidTest
```

This compares the colours that the headset's own graphics processor draws with what was sent, checks that it keeps up with
60 pictures a second in HD and UHD, plays sound both ways, and takes the whole app through every kind of screen, both spaces and
several interruptions. It uses the built-in pictures, so it needs neither NDI nor a network, and it installs an app of its own
beside the one you use. The measurements are in the log:

```bash
adb logcat -d -s DeviceTest
```

It works on tablets, phones and emulators, too, without what only a headset has. On an emulator, speed is not judged. The
computer needs hardware virtualisation (KVM on Linux) for one: without it, Android 14 works at a snail's pace, and Android XR
gives up before an app can show anything.

Then go through this list. If something is not as described, *Adjust → Details → Copy a report* has everything needed to look
into it, and the log has the rest. While the app is running:

```bash
adb logcat --pid=$(adb shell pidof -s io.github.usvg12.lumaport)
```

**First steps, without NDI**
- [ ] The app starts in Full Space with the list of sources in front of you, at a comfortable distance and size.
- [ ] *Moving test picture*: motion is smooth, the finest lines are neither blurred nor shimmering, grey steps show no bands.
      *Details* says how many pixels are rendered; the number follows when you change the size of the screen.
- [ ] *3D test picture*: has depth, and near things are near. *Swap left and right* turns it inside out.
- [ ] *Cut-out test picture*: your room shows through, edges are clean, without dark or bright fringes.
- [ ] *HDR test picture*: *Details* says HDR10 or HLG under *Rendered*, and steps above white can be told apart. If the system does not
      offer HDR to apps, it says sRGB, and the bright steps are compressed instead of cut off.

**In the room**
- [ ] Moving a screen by its handle, resizing it at its corners. *Back to the start* undoes both.
- [ ] A tap on a screen shows and hides the controls. With several screens, it selects one.
- [ ] Controls and panels are never behind a screen, even the largest, and can be read without moving your head much.
- [ ] *Come along with me*: looking around moves nothing, walking away or turning round does.
- [ ] *Surroundings*: the room, dimmed, and dark.
- [ ] Home Space and back: the picture and the sound go on.
- [ ] Taking the headset off and putting it on again: the picture is back at once.

**With NDI**
- [ ] The library can be chosen, and sources appear within a few seconds.
- [ ] 1080p60 and 2160p60: *Details* shows no losses after the first seconds, and 16 bits (see *Samples*).
- [ ] Hold a clock with milliseconds in front of the camera, take a photo of the clock and of the lenses, and compare: that is the
      whole delay. *Received to ready* is the part this app is responsible for.
- [ ] Sound comes from the screen, and stays there when you turn your head. *Directly* has noticeably less delay.
- [ ] Unplug the sender for a minute, change its address, or restart it: the picture comes back by itself.
- [ ] Walk out of reach of the Wi-Fi and back.
- [ ] An hour of playing: no growing delay, no gaps in the sound, no overheating, and *Recovered from errors* does not appear.
- [ ] A PTZ camera stops when you let go, and when you close the panel or take off the headset while it is moving.
- [ ] NDI HX sources, if you use any: which ones play depends on the NDI library and the device.
