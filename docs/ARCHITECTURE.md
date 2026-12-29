# How LumaPort works

This document is for people who want to change LumaPort, or to know why it does things the way it does. How to test a
change is in [TESTING.md](TESTING.md).

## In short

```mermaid
flowchart LR
    source([NDI source]) -- network --> ndi[NDI library]
    subgraph engine [engine: C++ and Vulkan]
        ndi -- decoded frames, not copied --> inbox[Inbox: newest frame wins]
        inbox --> gpu[Render thread:<br/>unpack, deinterlace, scale, finish]
        ndi -- samples --> audio[Audio pipeline:<br/>clock and jitter]
    end
    subgraph app [app: Kotlin and Jetpack XR]
        gpu -- Surface --> entity[SurfaceEntity in the room]
        audio -- pulled by --> track[AudioTrack at the screen,<br/>or AAudio directly]
        ui[Controls] -- settings --> engine
    end
```

Three ideas decide most questions:

1. **The newest picture counts.** Nothing between the network and the display may form a queue. A frame that is overtaken
   by a newer one is dropped, never drawn late.
2. **The picture is not touched more than necessary.** Samples stay as the sender encoded them until one shader pass
   converts them with full precision. Every later step works on more bits than the display has.
3. **Anything can disappear at any time**: the source, the network, the window, the graphics device, the audio output, the
   NDI library itself. Whatever is still there keeps working, and what is missing is tried again.

| Directory | What is in it |
|---|---|
| `engine/src/main/cpp/core` | The engine. Portable C++20 without anything from Android, so that all of it can be tested on a computer. |
| `engine/src/main/cpp/android`, `jni` | What the engine needs from Android (window, AAudio, performance hints), and its Java interface. |
| `engine/src/main/kotlin` | The engine's Kotlin API: `LumaEngine`, `Viewer`, settings, and state as a flow. |
| `app/.../core` | The app without its looks: `Receiver` (the one engine, the network, the NDI library), `Stage` (up to four screens), `Screen`, `Sound`, saved settings. |
| `app/.../ui` | Panels and controls, the same ones in the room and in a window. |
| `app/.../spatial` | Everything about the room: where things stand, the picture as an object, surroundings, head tracking. |

## The path of a picture

**Receiving.** Each viewer has a control thread (`lp-player`) and one thread each that waits for video, sound and metadata.
Waiting is done inside the NDI library with a timeout of 100 ms, never by polling. A video frame is not copied: it keeps the
receiver alive until the engine gives it back, whatever order things are shut down in (`ReceiverHandle`).

Anyone on the network can be a sender, so nothing it says is taken for granted. Sizes, strides, rates, time stamps and
sound formats are checked before anything calculates with them, and a frame that does not add up goes back untouched. Text
is read in a time that depends on nothing but its length. A source can offer the web page with its settings, but nothing
else that Android would open.

What is asked for matters. `best` delivers 16 bits wherever the source has them, and 8 bits otherwise; from NDI 6.4,
`best_444` also keeps the full colour detail of 4:4:4 sources. `fastest` is always 8 bits and half the memory traffic. The
automatic setting starts with the best and changes to the fastest if frames get lost *because this device is too slow*.
`ReceptionMonitor` tells that apart from a slow network: on a slow device decoded frames pile up in the library, on a slow
network they never get that far.

**Drawing.** One render thread owns everything about Vulkan. It takes the newest frame, copies its planes to the GPU (large
ones with the help of two more threads), and runs these passes, leaving out what a picture does not need:

| Pass | What it does |
|---|---|
| `unpack` | Reads the samples as integers, puts chroma where it belongs, converts to RGB with one matrix that also contains the user's adjustments, removes the key colour, converts gamut and dynamic range. |
| `deinterlace` | Makes a full picture of every field, without waiting for the next one. What stands still keeps its full detail from earlier fields; what moves is filled in along its edges. |
| `scale` | Two passes with a proper filter, from Mitchell to Lanczos-3 depending on the sharpness, with as many samples as the reduction needs. The two eyes never mix. |
| finish | Part of the last pass: exact rounding with noise in place of banding, and transparency as Android expects it. |

Only one picture is in the works at a time. Buffers are presented in mailbox mode, where a new picture replaces one that has
not been shown yet. Shaders are compiled when they are first needed, and written to a file at once, because Android ends apps
in the background without notice. From then on, the first picture does not have to wait for them.

Every viewer has a graphics device of its own, so that trouble with one does not reach the others. When a screen is closed
while others are being shown, its device waits for the next one (`GpuPool`). That saves setting up a new one. It also avoids
destroying a device while another is drawing, which should be harmless, but takes Google's emulator down.

**Size.** The compositor of a headset resamples whatever it is given with a simple filter. That is fine when the picture is
about as dense as the display, but it shimmers with more pixels and blurs with fewer. So LumaPort scales by itself, to 1.15
times the pixels that the screen covers in the display, and leaves only the last small step to the compositor
(`OutputSizer`). The app measures twice a second how many pixels that is. A source that already fits is left as it is. On
phones and tablets, sizes match exactly.

**Smooth motion** is off by default because it costs delay. When on, `FramePacer` recovers the sender's cadence from its
time stamps and delays pictures by just as much as the irregularity seen lately, 80 ms at most. The clocks of the two
machines are never assumed to agree.

**Frame rate.** A sender declares one, but it may be wrong: the NDI library presets 29.97, and programs that do not care send
whatever they have under this label. `FrameRateCheck` compares the time stamps with the declared rate and, if they do not fit,
with the usual ones. What it finds is used everywhere: for smooth motion, for the refresh rate that the system is asked for,
and in what the app says about the source. One that keeps to no rate at all, as a game may, is treated as having none.

## Colour

What NDI documents and what it does differ, so this was measured with the genuine NDI 6.3.2 library on Linux:

- According to the documentation, the colour matrix depends on the resolution (Rec. 601 for SD, 709 for HD, 2020 for UHD).
  In fact the library converts RGB to YCbCr with **Rec. 709 at every resolution**. LumaPort therefore assumes Rec. 709,
  unless the source says otherwise in its `ndi_color_info` metadata or the user knows better.
- Its own conversion to RGB is imprecise: white comes out as 253 instead of 255, middle grey as 127 instead of 128, and
  blue is almost 7 % too weak. This is one reason to do that conversion here.
- Transparency is full range and not premultiplied.
- Interlaced sources arrive as two separate half-height fields within less than a millisecond, the second stamped a whole
  frame later.
- Odd widths and heights are rounded down to even ones, and pictures less than two pixels wide or high do not arrive at all.
  Lines are padded to multiples of 32 bytes.

PQ and HLG sources get a 10-bit surface of their own kind and are passed on unchanged. Where only PQ is possible, HLG is
converted to it. If the surface cannot be HDR, or the user does not want it, highlights are rolled off towards 203 nits, the
brightness of white paper in HDR video (ITU-R BT.2408). The same happens to HDR pictures with transparency, because an HDR
surface has only two bits left for that. Rec. 2020 sources in normal dynamic range get a Display P3 surface where there is
one.

## 3D and panoramas

An explicit choice by the user counts most, then the name of the source ("SBS", "TAB", "VR180", "360"...), then what the
picture looks like. For that, `StereoDetector` takes small thumbnails, four or five a second, and looks for the outlines in
one half of the picture in the other half. Every part of the picture may be shifted by a different amount, because that is
what depth is. Pictures that cannot tell do not count: dark ones, regular patterns, and halves that are exactly the same,
which two cameras never deliver but test charts do. Split-screen layouts can still fool it, so it never switches anything by
itself: the app offers 3D, and the user decides.

Both eyes are in one surface, side by side or on top of each other, and the system shows each eye its half. Swapping the eyes
is done while drawing. A flat display gets one eye only.

## Sound

The output pulls sound whenever it needs some, and that call never waits for anything and never allocates memory. Everything
else serves two goals: a buffer as small as the network allows, and no clicks.

The sender's clock and ours never quite agree, which would drain or fill any buffer in the end. So `AudioPipeline` compares
for every packet when it arrived with when the output might have asked for it. This reserve does not depend on how big
packets are, or on how many pieces an output takes in a row. Twice a second, the smallest one tells how the two clocks differ
and how irregular the network is. The safety margin follows that (4 to 120 ms), and remembers irregularities for longer if
they come back after having been forgotten. A high-quality resampler keeps to the margin by playing very slightly faster or
slower: at most 0.6 %, or a tenth of a semitone, and normally far less.

When a network has stood still, it then delivers everything at once. That would leave the sound behind the picture, so
whatever there has been no use for during a tenth of a second is skipped. Some sources always send sound in lumps. Packets
of any size are recognized as such; if small ones always come together, the first skips turn out to be wrong, and from then
on it waits longer.

After a pause, while an output is being exchanged for example, sound goes on with what arrives then. What has piled up in the
meantime is dropped, but not what was learned about the network and the clocks.

There are two ways out. `TrackAudioOutput` plays through an `AudioTrack` that Android XR places at the screen. *Directly*
uses AAudio, exclusively where the device allows that, with the least delay but without a place in the room.

NDI defines 1.0 as a studio's reference level with 20 dB of headroom above it, while computers put full scale there. The
automatic setting treats 1.0 as full scale until a source proves that it uses the headroom.

## Staying connected

`Player` watches over one source for as long as the user wants to see it:

- Nothing for 2 s: *stalled*. That may be normal, because some sources send only when the picture changes.
- Connection gone for 0.7 s: *reconnecting*. The NDI library is given 1.5 s to find a source that has moved by itself; then
  the receiver is made anew with its current address. If that does not help either, a completely new receiver is tried after
  10 s, then after 20 s, and so on, at most a minute apart.
- The network changed: discovery starts afresh and every player tries again at once.
- The app is not visible: receiving stops after 3 s, so that a short interruption costs nothing. The source stays open and
  comes back with the app.

The NDI library itself can be replaced, or its network settings changed, while the app is running. Players let go of the old
one, and pick their sources up again with the new one.

A camera is a special case. `Player` guarantees that a camera that was told to move is told to stop, whether the finger is
lifted, the panel is closed, the source is changed or the app goes away.

## In the room

The picture is a `SurfaceEntity`: the engine draws straight into its surface, and the system shows it with nothing in
between. Controls are Compose panels around it, on a sphere that is nearer to the user than any point of the screen, so that
the picture can never hide them. Distances follow one rule: Android XR scales an app with its distance so that one dp always
covers the same angle. The layout can therefore reason in degrees (`Spots.kt`). The size of a screen is the length of its
longer side: a portrait picture is as high as a landscape one is wide, and does not tower above the user.

A surface must outlive every use of it by the engine. `setSurface(null)` returns only when the render thread has let go, and
the app calls it from a modifier's `onDetach`, because Compose effects run only after the entity is gone.

What surrounds the screens is two separate wishes to the system, how much of the room to let through and what to show in its
place, and each takes effect at once. `Environment.kt` puts them in an order in which the system's own scene, which may be a
bright one, never flashes up between two dark ones.

Head tracking is needed only to let screens come along with the user and to know exactly how large a screen appears. The app
asks for that permission when the user turns the first on, and works without it.

## Decisions that may surprise

- **No Unity.** The earlier version of this project was a Unity app ([legacy-unity](../legacy-unity)). It received 8-bit RGBA,
  and by its own account showed pictures 2 to 4 frames late, because everything had to pass through a game engine's frame
  loop. With a `SurfaceEntity`, the engine draws a picture when it arrives, in the source's own precision.
- **`targetSdk` is 36.** Apps for Android 17 (37) must ask for a [new permission](https://developer.android.com/privacy-and-security/local-network-permission)
  to use the local network. Change this together with a dialog that asks for it, or nothing will be found.
- **Multicast receiving is off.** Access points send multicast at a low rate and do not repeat what gets lost. Without it,
  senders use unicast.
- **The headset is listed at a discovery server only from NDI 6.4 on.** In older versions, taking it off the list can crash
  the process, according to [NDI's release notes](https://docs.ndi.video/all/developing-with-ndi/sdk/release-notes).
- **The NDI library's version is found by reading its description of itself.** The headers in `third_party/ndi` are from
  6.3.2. What 6.4 added is defined beside its use in `ndi_receiver.cpp`.
- **State goes to Kotlin as JSON**, through one function that waits until something has changed. That keeps the interface
  small, and a snapshot is always consistent. Pictures and sound never take this way.

## What was measured

From the moment a genuine NDI 6.3.2 sender on the same computer hands over a 1280×720 picture until LumaPort has drawn it,
with a graphics card emulated by the processor: usually 17 ms, and 95 % within 22 ms. This includes the NDI library encoding
and decoding it. It shows that nothing in between waits; it does not say how fast a headset is. The app shows its own share of
the delay under *Adjust → Details*.
