# The NDI library

LumaPort talks to NDI® through NDI's own library, `libndi.so`. Its licence does not allow it to be in this repository, so
you add it yourself, once. Without it everything else works, including the built-in test pictures.

## Getting it

1. Download the **NDI SDK for Android** from [ndi.video](https://ndi.video) (*For developers → NDI SDK*). It is free.
   The *Advanced* SDK is a different product; its trial version stops after a few minutes.
2. In it, find `libndi.so` in the folder for **`arm64-v8a`**. That is the processor of the Galaxy XR and of practically
   every current Android device. For an emulator on a PC you need the one for `x86_64`, if the SDK has it.

Take **6.4 or later** if you can:

| Version | What it means here |
|---|---|
| 6.4 and later | Everything. Sources with 4:4:4 colour keep it, and the headset is listed at your NDI discovery server. According to its release notes it also fixes a crash on some ARM processors. |
| 6.0 to 6.3 | Everything except those. LumaPort does not register with discovery servers, because in these versions that can crash the app when a source is closed. *Finding* sources through one works. |
| 5 | Works in principle, but without HDR. Not tested. |

## Adding it

**In the app** (the easiest way, and the one to use for updates): copy the file to the headset, for instance with

```bash
adb push libndi.so /sdcard/Download/
```

then open *Sources*, choose *Choose the file*, and pick it. The app keeps its own copy, so the original can be deleted.
Later you can replace or remove it under *Sources → Settings → NDI library*, where you also see its version.

**When building**: put it here and build as usual.

```
app/src/main/jniLibs/arm64-v8a/libndi.so
```

Git ignores that folder. Please leave it that way: the library must not be committed. If you give an app that contains it
to others, you are distributing NDI's library, and the terms of the
[NDI SDK licence](https://docs.ndi.video/all/developing-with-ndi/sdk/software-distribution) apply to you.

A file chosen in the app has priority over one that was built in.

## If something does not work

**The app says that…**

| Message | Reason |
|---|---|
| *That library is for another processor* | It is from another folder of the SDK. Take the one from `arm64-v8a`. |
| *That is not the NDI library* | It is something else, such as the installer, or a `.zip` that still has to be unpacked. |
| *The end of that file is missing* | Copying or downloading it was interrupted. |
| *This device has no app to choose files with* | Put the library into the app when building it, as described above. |
| *The NDI library does not work* | Android refuses to load it, or it is not NDI's. *Settings → NDI library* shows Android's own explanation. |

**A source is not listed.** NDI finds sources by multicast DNS, which stays within one network and which some access points
filter.

- Are the headset and the source on the same network? A guest network, a VPN, or an access point that isolates its clients
  from each other all prevent NDI from working.
- Enter the address of the computer the source runs on under *Sources → Settings → Finding sources*. LumaPort then asks that
  computer directly.
- If you use an NDI discovery server or NDI groups, enter them in the same place.
- Open these ports in firewalls on the way:

| Port | |
|---|---|
| 5353 UDP | Finding sources (multicast DNS) |
| 5960 TCP | Asking a computer for its sources |
| 5960 and up, UDP | Video and sound, by reliable UDP (the default) |
| 5961 and up, TCP | One per stream |
| 6960 and up, 7960 and up, TCP and UDP | Receiving and sending in the other modes |
| 5959 TCP | The NDI discovery server, if you use one |

**The picture stutters or frames get lost.** *Adjust → Details* tells the network and the device apart.

- NDI needs roughly 130 Mbit/s for 1080p60 and 250 Mbit/s for 2160p60, without pauses. Use Wi-Fi on 5 or 6 GHz, close to
  the access point, and connect the access point and the sender by cable.
- Leave *Receive by multicast* off. Access points send multicast slowly and do not repeat what gets lost.
- *Adjust → Signal → Smooth motion* evens out what remains, at the cost of a little delay.
- *Low bandwidth* asks the source for its small preview picture.

**NDI HX sources** arrive as H.264 or HEVC. LumaPort asks the NDI library to use the hardware decoder. Which kinds it can
decode on your device is up to the library and the device.

## What LumaPort tells the library

At every start the engine writes NDI's own configuration file, with the addresses, discovery servers, groups and multicast
choice from the app's settings, and points `NDI_CONFIG_DIR` at it. Every receiver asks for

- the colour format `best_444` (`best` before 6.4), or `fastest` if you choose that or the device turns out to be too slow
  for 16 bits,
- fields as they come, because LumaPort deinterlaces by itself,
- the full bandwidth, or the preview if you choose *Low bandwidth*.

For developers on Linux: `LP_NDI_RUNTIME=/path/to/libndi.so` makes the tests use a genuine library as well, see
[TESTING.md](TESTING.md).

---

NDI® is a registered trademark of Vizrt NDI AB. Ports and bandwidths are from
[NDI's documentation](https://docs.ndi.video/all/developing-with-ndi/sdk/port-numbers).
