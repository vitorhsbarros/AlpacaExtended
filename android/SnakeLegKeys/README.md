# Snake Leg Keys

A simple Android piano MIDI controller for the Polyend Tracker Mini, drawn in the Tracker's own "Anniversary" look.
Connect the phone to the Tracker with a USB OTG adapter. The phone is the USB host, and the Tracker shows up as a MIDI device on its own.

- Multitouch keys (1, 1.5, 2 or 3 octaves, or 2 rows), glissando, Octave - / +
- Velocity: fixed, or Touch Y (higher on a key plays softer) with a Soft/Linear/Hard curve
- MIDI channel 1-16, Hold (latch in the app), Panic (All Notes Off on every channel)
- Pitch bend strip (springs back; stock Tracker CE ignores incoming bend) and Mod strip: CC 1 (sample cutoff) or CC 110-115 (synth Macros 1-6)
- One or two scales (Scale 2 shown as dots, its root as a red ring): 12 roots x Major, Minor, Dorian, Phrygian, Lydian, Mixolydian, pentatonics, Blues
- Setup page: output device (Auto picks the Tracker), keys, velocity, note names, Mod CC, strips. Settings are saved.

No permissions, no network. minSdk 23 (Android 6), plain Java, no libraries. The app draws itself on one View (`KeysView`).

## Build
`./build.sh <keystore>` uses Ubuntu's Android packages (aapt, dalvik-exchange, zipalign, apksigner, android-sdk-platform-23).
No Gradle or Google SDK download is needed. Use the same keystore each time so that updates install over the old version.

`test/` holds a Robolectric test that drives touches and renders the screens to PNG (it needs androidx.test monitor
classes on the classpath; see the pom).
