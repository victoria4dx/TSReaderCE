# TSReader CE - MPEG Transport Stream Analyzer

**Version 2.8.59** — [download the installer](https://github.com/victoria4dx/TSReaderCE/releases/latest)

> **Just want to use TSReader?** Download `TSReaderCE_..._Setup.exe` from the
> [releases page](https://github.com/victoria4dx/TSReaderCE/releases/latest) and run it.
> *Code > Download ZIP* is the source code, not the program. The programs in its folder
> `old_versions` are kept only for history, and `TSReader.exe` doesn't start from there
> ("TSReader_SourceHelper.dll was not found").

This is a fork of [TSReader/TSReader](https://github.com/TSReader/TSReader),
licensed under the GPL-3.0 like the original.

TSReader is a Windows application for analysing MPEG Transport Streams.
Originally developed circa 2004-2008 with Visual C++ 6.0 by Rod Hewitt
KG6TTD (G6TTD), this codebase has been migrated to build with modern
Visual Studio (2022 / 2026) using CMake.

> **In memory of Rod Hewitt KG6TTD (G6TTD)** — passed away March 2025.
> This project continues his work under a memorial build. The running
> application shows a splash screen at startup with memorial text and
> a link to donate via PayPal to help cover hosting costs. It can be turned
> off with the check box in it or with *Settings > Show memorial at startup*.

The codebase originally shipped in three editions (Lite, Standard, Pro).
This modernisation project focuses exclusively on the **Pro edition** —
the top-tier version with all features, decoders, and plugins enabled.

## Prerequisites

| Software | Version | Notes |
|----------|---------|-------|
| Visual Studio | 2022 (v17) or 2026 (v18) | Community edition is fine. Install the **Desktop development with C++** workload |
| CMake | 4.3.0+ | Must be on PATH |
| Git | Any recent | For cloning the repo |
| Inno Setup 6 | 6.7+ | Only needed for building the installer |

## Quick Start

```cmd
git clone https://github.com/victoria4dx/TSReaderCE.git
cd TSReaderCE

:: Generate the Visual Studio solution (Win32/x86 is required)
cmake -G "Visual Studio 18 2026" -A Win32 -DTSREADER_PRO=ON -B build

:: Build Release
cmake --build build --config Release
```

For Visual Studio 2022, use:

```cmd
cmake -G "Visual Studio 17 2022" -A Win32 -DTSREADER_PRO=ON -B build
```

> **Note:** The `-A Win32` flag is required. TSReader is a 32-bit (x86) application.
> `-DTSREADER_PRO=ON` builds the Pro edition with profiles (`-L`); without it CMake builds the Standard edition.

## Build Output

After a successful build, the following files will be in `build\Release\`:

| File | Description |
|------|-------------|
| `TSReaderPro.exe` | Main application (~1.3 MB) |
| `TSReader_SourceHelper.dll` | Helper library — **built from `TSReader_SourceHelper/` source** alongside the exe |
| `libfaad2.dll` | AAC audio decoder (pre-built, auto-copied) |
| `PEGRPCS.DLL` | Charting library (pre-built, auto-copied) |
| `vcruntime140.dll`, `msvcp140.dll` | Visual C++ runtime for the SRT and Airwavz source modules (from Visual Studio, auto-copied) |

## Running

TSReader requires additional runtime files from the source tree. The easiest options:

1. **Use the installer** (recommended) — see *Building the Installer* below.
2. **Run from source directory** — copy the build output to the repo root and run from there.

When the app starts you'll see the memorial splash screen (photo, tribute
text, GitHub and PayPal links, plus a **Continue** button). Click
**Continue** to dismiss it and the normal source-selection / tune flow
begins.

### Required Runtime Files

TSReader loads these from its working directory:

- `*.bmp`, `*.png` — UI icons and status images (plus `rod_splash.png` for the memorial splash)
- `*.ini` — Configuration files
- `*.lst` — Source preset lists
- `Sources\` folder — **Source plugin DLLs** (loaded dynamically via LoadLibrary)
- `Forwarders\` folder — Stream forwarder plugin DLLs
- `Satellites\` folder — Satellite transponder configs

> **Important:** Without the `Sources\` folder, TSReader cannot open any transport streams. At minimum, `TSReader_File.dll` must be present for file-based input.

## Building the Installer

```cmd
"C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer.iss
```

Output: `installer_output\TSReaderCE_2.8.59_Setup.exe` (~45 MB)

The installer includes the player mpv for live video and thumbnails. It isn't in this
repository: put `mpv.exe` in the folder `mpv` first, see [mpv/README.txt](mpv/README.txt)
for the version, its license and its source code.

The installer packages everything needed: executable, DLLs (including
the built-from-source `TSReader_SourceHelper.dll`), bitmaps, configs,
source plugins from both `Sources/` and `Sources_Archive/` (flattened
into one `{app}\Sources` at install time), forwarders, satellite
data, and the memorial splash image. The default install location is
`C:\Program Files (x86)\TSReaderPro` (following Windows guidelines for
32-bit applications); the user can change this during setup.
Runtime-writable files (`*.lst`, `*.ini`, `Satellites\*.ini`) are
installed with `Users:modify` ACLs so non-admin users can persist
tune-dialog changes in place. The CCW plugin saves the keys you type in `BISS.ini` and `DCW.ini`.
The installer creates them empty and leaves them alone in an update; no keys are included.

## Recent Changes

Version 2.8.59:

- **Alarm when the lock is lost**: *Settings > Sound alarm if signal lock is lost*
  (setting `SignalLockAlarm` of the profile). The siren (`archive-siren.wav`) sounds
  when a tuner that was locked has had no lock for 2 seconds, and ends when the lock is
  back, a message is answered or the option is switched off.
- **SNR in dB with the TBS modules** too: `RF:-35dBm SNR:14.8dB BER:0.0000000` in the
  general information, where only the name of the tuner was. It needs a driver that
  tells the SNR; other tuners stay as they were.
- **Network Type** shows the modulation, for example `DVB-S2 8PSK 5/6 FEC`, for
  satellite signals of the TBS and StreamReader modules. Files and networks still show `DVB`.
- **Minimum SNR** for this modulation and code rate and how much is left, between
  the SNR and the null BER: `Min SNR: 9.4dB Margin: 4.2dB`. DVB-S2 from table 13 of EN 302 307 (an ideal
  receiver, real ones need up to about 1 dB more), DVB-S from EN 300 421.
- **The installer brings the DLLs that some source modules need** (SRT, Airwavz, Alitronika,
  TechnoTrend, Teleview). On a PC without them these modules were missing in the list of
  sources. The modules for MTSA, StreamLabs, TeVii, FutureTel, Alitronika 660 and Alitronika ASI v4
  need DLLs from the maker of the device.
- **Recordings as `.ts`**: the save dialogs offer *Transport Stream Files (\*.ts)*.
- **CCW plugin** (`MDPlugins\CCW.dll`), written anew in `CCW/` as there was no source: takes keys with
  the checksum bytes (16 characters) and with spaces, and checks the checksums. The key
  files are the same as before. The installer brings it, together with
  `FFDecsa_64_MMX.dll`, which does the descrambling (FFdecsa, GPL 2 or later, source in
  `FFDeCsa-1.0.0-Altx/`).
- **Check for New Version** opens the releases page of this repository.
- **Live video of the selected program** in place of its thumbnail: *Settings > Thumbnail
  Thread > Live video of the selected program*, and *Live video with sound* below it
  (settings `LiveVideo` and `LiveVideoSound` of the profile, both off by default). Select a
  program or one of its PIDs in the tree and its thumbnail becomes the live picture, usually
  in less than a second. The other thumbnails stay as they are. MPEG-2, H.264 and H.265;
  scrambled programs keep their thumbnail. Interlaced video (1080i, 576i, 480i) is
  deinterlaced by itself, with each field shown for smooth motion. It uses the free player
  [mpv](https://mpv.io), which the installer brings on 64-bit Windows. Without the installer
  put `mpv.exe` in a folder `mpv` in the folder of TSReader. The player is a program of its own, so a slow or broken
  one doesn't hold up reception or recordings.
- **Live video of all programs**: the option of this name below *Live video of the selected
  program* (setting `LiveVideoAll`) plays every video that is on the screen, one player for
  each. Only the selected program has sound. Videos without a thumbnail get the free space
  behind the thumbnails. Every video needs its share of the
  processor, so on a slow PC show fewer thumbnails or large ones.
- **Sound of the live video**: click on the live video with the right mouse button and choose
  the audio track. *Live video with sound* is there too.
  - *Dolby E* in SMPTE 302M is recognized and decoded, with an entry for each of its programs
    (for example 5.1 and stereo). This needs a recent mpv; with one that cannot do it these
    tracks stay silent, as they would be loud noise.
  - *Phase aligned pairs*: several MPEG layer II tracks that belong together are played as one
    surround track. *5.1 from PIDs ...* takes the first three pairs; with *Combine pairs to
    surround sound* you check two to four pairs in the order front, center + LFE, surround, back.
    They are put together by their time stamps to the sample, and a lost frame of one pair is
    silence there and doesn't shift it against the others.
- **Thumbnails of all kinds of H.264 and H.265**: 4:2:2, 4:4:4, 10 and 12 bits, HDR, interlaced
  H.264, and streams without I pictures ("intra refresh"). The built-in decoders cannot do these,
  or not always: there was "Video decoder crashed", "only 4:2:0 can be shown" or a broken picture.
  mpv decodes them now, the same player as for the live video (see above), which has to be there
  for it. It also helps when the
  H.265 decoder of Windows is missing, and when a built-in decoder for MPEG-2, MPEG-4, H.264 or
  H.265 fails. Without mpv the thumbnail says that it needs it.
- **Dolby E Audio** is shown as the stream type when a stream with SMPTE 302M carries Dolby E,
  not "LPCM Audio" or "PCM Audio". The PMT doesn't tell, so TSReader looks into the stream; the
  name changes when the content does.

Version 2.8.58:

- **Renamed to TSReader CE, version `2.8.58`** (`FILEVERSION` 2,8,58,0).
  The program file, the registry key (`HKCU\Software\TSReaderPro`) and the
  default folder keep their names, so settings, shortcuts and scheduled
  recordings go on working.
- **The memorial splash can be turned off**: check box in the splash, and
  *Settings > Show memorial at startup*. The setting is
  `HideMemorialSplash` in `HKCU\Software\TSReaderPro` and counts for all
  profiles.
- **Modern Windows controls**: the manifest is embedded in the program.
  The toolbar of the profile browser (`-L`) is there again.
- **Features of TSReader 2.8.57** that the public source didn't have, ported
  from the 2.8.57 program: SCTE-35/104, H.265 and T2-MI, character sets, EPG with
  XMLTV, charts and logs, archiver, forwarder, recording options, command line
  switches, stream monitor, caption logs, viewers, XML export.
- **Main window as in 2.8.57**: fonts, thumbnail sizes, borders and icons.
- **Cancelling the tuning dialog** closes the program and keeps the source of the
  profile (2.8.53h went back to the source selection, and the source was lost).
- **"Failed to lock signal"** appears in the middle of the TSReader window.
- **GPL-3.0** in *About* and in the license window instead of the old agreement.
- **Tested with real satellite tuners** (StreamReader and TBS modules) and fixed
  on the way: TBS tuners no longer report "Failed to lock signal" although data
  arrives; no continuity errors at the start any more; the control server command
  `TUNE` no longer crashes or hangs, and answers
  `699 Source is still being tuned` when the first tuning takes longer than 60 s.
- **Version bumped** to `2.8.53h-memorial` (`FILEVERSION` 2,8,53,6).
  `TSReader_SourceHelper.dll` is now built from the in-repo source as
  a first-class CMake target, with 14 stub functions filling in the
  ordinals (49-63) that prebuilt 2019-2022 source plugins import but
  Rod's pre-2008 source predates. The host and SourceHelper now share
  the same `VARIABLES` struct layout regardless of `MAX_SOURCE_MODULES`,
  so UDP / TCP / satellite tune-dialog edits actually reach `v->ss`
  instead of overshooting into the enlarged `sourcemodules[]` region.
  Resolves `KNOWN_ISSUES` BA-1 (UDP data flow broken in 2.8.53f/g).
- **Version bumped** to `2.8.53g-memorial` (`FILEVERSION` 2,8,53,5).
  Fixes a NULL-pointer fault when a user cancels the current source's
  tune dialog and then picks a different source from the resulting
  source-selection dialog. The cancel-and-reselect path rebound the
  host's function pointers but skipped calling the new plugin's
  `TSReader_Init`, so the plugin's static `ss` was still NULL when its
  `TSReader_TuneDialog` ran — `ss->fDontTune` then crashed at offset
  0x1851 in `TSReader_UDPMulticast.dll v2.6.0.41` (and any other 2008-
  vintage source plugin that follows the same `ss = pss;` pattern).
- **Version bumped** to `2.8.53f-memorial` (`FILEVERSION` 2,8,53,4).
  Installer now grants Users `modify` on runtime-writable config files
  (`*.lst`, `BISS.ini`, `diseqcU.ini`, `dvbt.ini`, `S2emu.ini`,
  `Satellites\*.ini`) so non-elevated users can persist tune-dialog
  changes under `C:\Program Files (x86)\TSReaderPro\`. Previously the
  underlying `CreateFile(GENERIC_WRITE)` failed silently and dialog
  changes appeared to vanish on next launch.
- **Version bumped** to `2.8.53e-memorial` (`FILEVERSION` 2,8,53,3).
  Includes raising `MAX_SOURCE_MODULES` from 128 to 512 so the now
  333-strong combined plugin set in `Sources/` fits — the 128 cap
  produced "Too many source modules" at startup.
- **Version bumped** to `2.8.53d-memorial` (`FILEVERSION` 2,8,53,2).
  Marks the upgrade of the bundled `TSReader_SourceHelper.dll` from
  the 2008 build to a 2018 build, which is what makes the BDA source
  plugins added in `Sources_Archive/` actually loadable. Without that
  newer SourceHelper, startup aborted with "ordinal 63 could not be
  located in TSReader_BDASource_TBS5220DVBC.dll" — that ordinal lives
  in SourceHelper, not in the plugin.
- **Version bumped** to `2.8.53c-memorial` (exe `FILEVERSION`/
  `PRODUCTVERSION` 2,8,53,1 in `TSReader.rc`; installer `AppVersion`).
- **Memorial splash screen** at startup with Rod's photo, tribute text,
  GitHub link, PayPal donate link, and a Continue button.
- **Cancel in source tune dialog** now returns to the source selection
  dialog rather than exiting the application.
- **Version bumped** to `2.8.53b-memorial` (exe version info and installer).
- **URLs updated** throughout the codebase:
  - `coolstf.com` → `tsreader.co.uk`
  - `rod@coolstf.com` → `support@tsreader.co.uk`
  - GitHub references updated to `github.com/TSReader/TSReader`
- **Purchase link removed** (Digital River checkout URL is dead).
- **Installer** now installs to `C:\Program Files (x86)\TSReaderPro` by
  default with user-selectable directory and admin elevation.
- **Sources_Archive/** added: 218 additional source-plugin DLLs from
  Rod's posthumous archive (2019–2022 builds, including SAT>IP, IPTV,
  SRT, HDHomeRun DVB-T/C/ISDB-T and an extensive set of TBS BDA tuners).
  These are additive — no filename overlap with the existing `Sources/`
  set — and the installer copies both folders into `{app}\Sources` so
  TSReaderPro sees them as one flat plugin directory at runtime.

## Project Structure

```
TSReader/
├── CMakeLists.txt          # Main build file
├── installer.iss           # Inno Setup installer script
├── splash.c                # Memorial splash screen module
├── rod_splash.png          # Memorial photo
├── *.c / *.h               # Core TSReader source
├── stubs/                  # SDK replacement implementations
│   ├── isource_impl.c      # ImgSource SDK → stb_image + GDI
│   └── stb_image*.h        # stb single-header image libraries
├── include/                # Shared headers
├── h264/                   # H.264 decoder (built from source)
├── vc1/                    # VC-1 decoder (built from source)
├── libmad-0.15.1b/         # MPEG audio decoder (built from source)
├── a52dec-0.7.4/           # AC-3 audio decoder (built from source)
├── libmpeg2/               # MPEG-2 video decoder (pre-built .lib)
├── TSReader_SourceHelper/  # Helper DLL — built from source as a
│                           #   CMake target. Provides tune dialogs and
│                           #   SI/PSI helpers shared with all source
│                           #   plugins. Ordinals 1-48 are full
│                           #   implementations; 49-63 are __cdecl
│                           #   stubs covering 2008-2018 additions Rod's
│                           #   source predates.
├── Sources/                # Source plugin DLLs (pre-built)
├── Sources_Archive/        # Additional source plugins from Rod's
│                           #   posthumous archive (merged into
│                           #   {app}\Sources by the installer)
├── Forwarders/             # Forwarder plugin DLLs (pre-built)
└── Satellites/             # Satellite config INI files
```

## Troubleshooting

**CMake can't find a compiler** — Run from a Developer Command Prompt, or ensure VS C++ workload is installed.

**Missing DLLs at runtime** — Check that `libfaad2.dll`, `PEGRPCS.DLL`, and `TSReader_SourceHelper.dll` are alongside the exe. The build copies these automatically.

**No source plugins** — Ensure the `Sources\` subfolder with plugin DLLs is in the same directory as the executable.

**Splash photo not showing** — Ensure `rod_splash.png` is in the install directory (next to `TSReaderPro.exe`). The splash falls back to text-only if the image cannot be loaded.

**Where it crashed** — A crash of the main loop writes the module, the address and the callers to the debug output (visible with DebugView). Look the offsets up in `build\Release\TSReaderPro.map`.

**Clean rebuild:**

```cmd
rmdir /s /q build
cmake -G "Visual Studio 18 2026" -A Win32 -DTSREADER_PRO=ON -B build
cmake --build build --config Release
```
