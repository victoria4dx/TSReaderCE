# TSReader Remote for Android

Remote control of TSReader on a PC, from a phone, a foldable or a tablet: live picture, signal level, programs and PIDs,
guide, recording, tuning, blindscan, Blindscan the Belt and the motor of the dish. The app talks to *TSReader Remote* on the PC
(`../TSReader_Remote`), and only to it. The protocol between the two is described in `../TSReader_Remote/PROTOCOL.md`.

- Android 8.0 (API 26) or later, target Android 17 (API 37)
- Package `io.github.victoria4dx.tsremote`, Kotlin, Jetpack Compose with Material 3, Media3
- License: GNU General Public License 3.0, like TSReader Community Edition

## Build

Needed: a JDK 17 or later (tested with 21) and the Android SDK with platform 37.2 and build tools 37. The path of the SDK
belongs into `local.properties` (`sdk.dir=...`) or `ANDROID_HOME`. The libraries come from Google Maven and Maven Central.

    gradlew assembleDebug        app/build/outputs/apk/debug/app-debug.apk
    gradlew assembleRelease      app/build/outputs/apk/release/app-release.apk (shrunk with R8, about 3 MB)
    gradlew testDebugUnitTest    all tests, without a device
    gradlew lintDebug

A release for others needs its own key. Put `keystore.properties` beside this file; it is ignored by git:

    storeFile=C:/keys/tsremote.jks
    storePassword=...
    keyAlias=...
    keyPassword=...

Without this file the release build gets the debug key: good for a test, but an app signed like this can't be updated later
with one that has another key.

## How it is built

| Package | What it does |
| --- | --- |
| `net` | Frames, messages, addresses, pairing, TLS with the pinned certificate, racing the addresses of a PC |
| `session` | The control connection: reconnecting, state of the PC, requests, holding the dish buttons |
| `live` | The stream connection, the pipe to the player, the player |
| `data` | Paired PCs (tokens encrypted with a key of the Android Keystore), settings, last tunings |
| `ui` | `RemoteViewModel` with one `UiState`, `RemoteApp` with the layouts, `parts`, `panes` and `pages` |

The layouts are chosen by the size of the window and the hinge, never by the kind of device (`ui/LayoutChoice.kt`):

| Layout | When |
| --- | --- |
| Compact | narrower than 600 dp: picture, level, section, navigation at the bottom |
| Compact landscape | lower than 480 dp: picture left, section right |
| Tabletop | half folded with a horizontal hinge: picture on the upper half |
| Two panes, stacked | unfolded phones and small tablets; a hinge lies between the panes |
| Dashboard | from 1200 x 700 dp: programs or tuning, picture with graph, and recording, dish and scan together |

The activity handles changes of the window itself. The view of the picture moves from layout to layout and the stream goes
on. What was typed and scrolled is kept outside of the layouts (`ui/Drafts.kt`).

## Security

- TLS 1.2 or later. A connection counts only if the certificate has the SHA-256 stored when the PC was paired.
- With a typed code there is no fingerprint yet. The certificate of this one connection goes into the proofs of both sides,
  and nothing is stored before the proof of the PC is right.
- No plain text connections, no backup of tokens, no logging of codes and tokens, no analytics, no other servers.
- Only the activity is open to other apps. A `tsreader://pair` link shows what it wants and asks.

## Without a PC: the mock host

`tools/mock_host.py` behaves like TSReader Remote with invented profiles, programs, signal, scan and dish. No tuner is
touched. It needs Python 3.9 or later and openssl, for example the one of Git for Windows. With mpv it also sends a real
picture.

    python tools/mock_host.py --mpv C:/path/to/mpv.exe
    python tools/mock_host.py --bind 0.0.0.0 --advertise 192.168.1.20     for a real phone in the home network
    python tools/mock_host.py --ctl "{\"op\":\"state\"}"                     ask or steer the running one

It listens on port 14390 and shows the pairing code and the link. In the Android emulator the PC has the address `10.0.2.2`:
pair with the typed code and `10.0.2.2:14390`, or without typing

    adb shell am start -a android.intent.action.VIEW -d "'tsreader://pair?...'"

The commands for `--ctl` (lost connections, delays, errors, signal, dialogs and more) are described in the class `Control`
of the script.

## Tests

All tests run on the PC (JVM and Robolectric). Most of them use the real network code against the mock host. They look for
Python and mpv, or get them named:

    gradlew testDebugUnitTest -Ptsremote.python=C:/path/python.exe -Ptsremote.mpv=C:/path/mpv.exe

Without Python the tests with the mock host are skipped, without mpv the one with a real stream.

`ScreensTest` draws all screens for phones, foldables and tablets as PNG files to `app/build/screens`, or to the folder in
`-Ptsremote.shots=...`. It compares nothing: the pictures are there to be looked at.

### To check on a device or in the emulator

These things can't be tested without one:

- The picture itself: decoding on the surface, delay, sound with picture, change of the quality and of the audio track
- Unfolding, turning and split screen while the picture runs, picture-in-picture with its mute button
- The release build: R8 removes and renames classes
- Pairing with the camera (QR code), and with the link from the camera app
- Tokens in the Android Keystore, also after an update of the app
- Android 17: the question for the home network, and refusing it
- Holding the dish buttons with a finger, sliding off, an incoming call, the screen going off: the dish has to stop
- TalkBack, back gesture with preview, dynamic colors, the tone for aligning
- Changing between Wi-Fi and mobile network

## Libraries

| Library | License |
| --- | --- |
| AndroidX: Compose, Material 3, Activity, Lifecycle, Core, Window, CameraX, Media3 | Apache 2.0 |
| Kotlin, kotlinx.coroutines, kotlinx.serialization | Apache 2.0 |
| ZXing core | Apache 2.0 |
| Material Symbols (icons) | Apache 2.0 |

Only for the tests: JUnit 4 (EPL 1.0), Robolectric (MIT), Roborazzi (Apache 2.0). The app shows the licenses under
More, About.
