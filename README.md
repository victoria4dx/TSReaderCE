# TSReader CE - MPEG Transport Stream Analyzer

**Version 2.9.1** — [download the installer](https://github.com/victoria4dx/TSReaderCE/releases/latest)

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
| `TSReaderRemote.exe` | TSReader Remote, lets the Android app control TSReader |
| `TSReader_SourceHelper.dll` | Helper library — **built from `TSReader_SourceHelper/` source** alongside the exe |
| `Sources\TSReader_StreamReader*.dll` | Source modules for the tuners that `StreamReader.dll` knows |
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

## Remote Control

*TSReader Remote* (`TSReaderRemote.exe`, in the folder of TSReader) lets an Android phone, foldable or tablet control the
TSReader programs of this PC. The app shows the signal, the programs with their PIDs and the guide, and plays the selected
program live. It starts and changes profiles, tunes, runs a blindscan or Blindscan the Belt, records on the PC and moves the dish. Android 8.0 or
later. Several TSReader programs can run at the same time, the app changes between them.

**On the PC**

1. In TSReader choose *File > Remote Control...*, or start *TSReader Remote* from the Start menu.
2. Check *Allow remote control with the TSReader app*. Until then nothing can connect. If the Windows firewall asks, allow it for
   private networks.
3. *Pair a device...* shows a QR code and a code to type in. Both are good for one device and for five minutes.
4. *Start with Windows*, if you want to reach the PC without starting it there. It then waits beside the clock. It runs as the
   user who is logged on, so somebody has to be logged on; the screen may be locked.

**On the phone**

1. Install the app: open `TSReader-Remote-1.1.apk` from the [releases page](https://github.com/victoria4dx/TSReaderCE/releases/latest)
   on the phone ([android/README.md](android/README.md) tells how to build it yourself). Android asks whether it may
   install apps from this source.
2. Scan the QR code, or type in the address and the code that the PC shows.
3. Choose a profile. If TSReader isn't running with it yet, it's started on the PC.

**From outside of your home**

The app talks to the PC directly, there's no server between them. For the way through your router:

1. Forward the TCP port 14390 of the router to the same port of this PC. *TSReader Remote* shows the address of the PC, and the port can be
   changed there.
2. Enter the public address of your connection at *Address on the Internet*, best a name of a dynamic DNS service, as most
   connections get a new address now and then. The paired devices learn it when they connect the next time at home.
3. The installer opens the firewall only for private networks. If this PC is in a public one, change the rule *TSReader Remote* in Windows.

At home the app uses the address in your network by itself. With carrier-grade NAT (the router has no public address) forwarding
isn't possible; a VPN to your home works then.

**What protects it**

- Everything is encrypted with TLS, the live picture too. The app knows the certificate of your PC from the pairing and accepts no other one.
- Only paired devices get in. *Remove* takes a device out at once. After wrong attempts an address has to wait, longer each time.
- **A device may move the dish only when you check it in the list of the devices.** A held button moves the motor only as long as the
  phone confirms it; without the phone it stops after 1.5 seconds. Goto and USALS go all the way, as with the buttons on the PC.
- A phone can't delete or overwrite files. When you choose a folder for a recording it sees the names of the folders on the drives of the PC, but no files.
  Without a choice recordings go to the folder of the last recording of the profile, or to *Videos* if there is none.
- A key (CCW, BISS) that is entered on the phone goes to the PC, which stores it. The phone doesn't keep it.

**Good to know**

- Commands that would end a recording are asked for first.
- The picture is made for the phone by the player mpv (see *Live video*): H.264 with 1080p to 360p, or only the sound. One picture needs about
  as much of the processor as the same program does as live video on the PC, up to two devices can watch each TSReader.
- *Original* sends the picture as it is received, with the whole bit rate: for your home network. It isn't converted, only what the phone can't play is. Dolby E is
  always decoded by the PC, a 5.1 mix is kept. Interlaced video isn't deinterlaced then.
- Scrambled programs have no picture until their key is entered (*Enter key*, needs the CCW plugin on the PC).
- When a window waits for an answer on the PC the app shows its title, but the answer has to be given on the PC. A TSReader
  that was started by the app doesn't ask questions while it starts and tunes.

## Building the Installer

```cmd
"C:\Program Files (x86)\Inno Setup 6\ISCC.exe" installer.iss
```

Output: `installer_output\TSReaderCE_2.9.1_Setup.exe` (~45 MB)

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

Version 2.9.1:

- **Blindscan the Belt**: *File > Blindscan the Belt...* looks for occasional feeds on all satellites that a motorized dish reaches. It moves the
  dish to the stored position of each checked satellite, runs a blindscan there with your range and polarity, and takes one picture of
  each video PID that isn't scrambled. Everything is listed below the position and name of its satellite: transponders with and without a lock, clear and
  scrambled services with their PIDs, and the pictures. It goes on until the last satellite or until *Stop*, which also stops the motor.
  - The list has the satellites with a stored position. Assign the positions first in *File > DiSEqC Positioner*. Which ones are
    checked, the range, polarity and the other settings are kept for each profile.
  - *Tuners...* is for dishes whose polarities or bands are connected to different tuners, for example an orthomode feed with one LNB for each
    polarity. Open the window with the profile of one tuner, add the profiles of the others, and choose for each what it scans. One of them moves
    the dish: the stored positions are the ones of that tuner, and only it sends commands to the motor. All tuners scan a satellite at the same time,
    and the dish moves on when the last one has finished. Tuners of the same card take turns for the search itself, but not for what comes after it.
  - TSReader runs in the background for each of the other tuners during the scan, so none of them may be in use by another window. *Tune* shows a transponder
    of another tuner in a window with the profile of that tuner.
  - *Scan With...*, also with the right mouse button on a satellite, chooses which of the tuners scan it, for example only the one for C band where nothing is on
    Ku band. Several satellites can be selected at once. The other tuners still scan all the other satellites, and the dish doesn't go where nobody scans.
  - The app *TSReader Remote* has it too: *Tune > Belt scan*, with the pictures, the satellites and tuners, and *Leave out*. Starting it needs the permission to move the dish.
  - The motor always gets its commands while the tuner is set to horizontal, with 18 V.
  - A motor doesn't tell when it has arrived, so TSReader calculates the time from the distance and from *Dish speed*, 0.5 degrees per second at first. Enter the
    speed of your motor, better a bit less. *Dish is there* ends the wait.
  - *Peak the dish on each satellite* scans once to find the strongest signal, and moves the dish step by step to the west while its SNR
    gets better or stays the same, then one step back. If the first step to the west makes it worse, it does the same to the east. There are at least 1.5 seconds between
    two steps. The stored position isn't changed. If the SNR never drops within 20 steps, or the signal is lost, the dish returns to the stored position.
  - *Ignore*, also with the right mouse button, hides a transponder, for example one with a permanent channel. The next scans don't tune it
    any more and only count it. *Ignored List...* brings it back.
  - *Tune* or a double click tunes to a transponder. If the dish isn't there any more, it moves there after a question.
  - It was only tested with a simulated tuner and motor.
- **Blindscan with the TBS 6904SE is much faster**: TSReader now uses the receiver chip of this card itself too, instead of the scan of the driver. On a
  3.7m dish 500 MHz of C band with 5 transponders took about 20 s with all names and PIDs, the search alone 8 s. The driver needed 88 s for its search.
- **Missing pictures and names after tuning**: when the first packets after tuning were damaged, TSReader could take six packets for one and lose five of every six from then on.
  The thumbnails stayed gray or broken and the continuity errors counted up until the next tuning.
- **Blindscan the Belt with several tuners**: when the PC was busy at the start, all results of the other tuners could be missing.
- **Dark mode**: lists that are switched off during a scan stay dark, and *TSReader Remote* has it too, with the pairing window.
- **Live Video Mosaic**: *View > Live Video Mosaic...* opens a window with live video of all programs of the transponder, up to 32. It can have any size, and
  the pictures get as large as they can. Check a program below its picture to hear it; several can be heard at the same time. It uses the player mpv, which the installer includes,
  and works without the live video in the thumbnail area. The window stays open when you tune to another transponder. The older mosaic for VLC 1.1 is still there
  as *Live Mosaic with VLC 1.1...*.
- **StreamReader source modules for DVB-S/S2, DVB-T/T2, DVB-C and DVB-C2** (`TSReader_StreamReaderDVBS.dll`, `...DVBT.dll`, `...DVBC.dll`, `...DVBC2.dll`), made from source.
  They work with every tuner that `StreamReader.dll` knows. It comes with CrazyScan and similar programs and isn't included: put the 32-bit version into the
  folder of TSReader. The *...* button of the source dialog lists the devices with their numbers. A TBS 6904SE isn't opened with them, because a question for its signal
  can stop the whole PC; use its own source modules. These modules were only tested with a replacement for `StreamReader.dll`, not with a tuner.
- **Source module for DekTec ASI inputs** with the current DTAPI, for the PCI(e) cards and USB devices that the old DekTec modules don't know. It needs the SDK of DekTec and isn't
  part of the installer. To build it, add `-DTSREADER_DEKTEC=ON -DDTAPI_INCLUDE_DIR=<folder with DTAPI.h> -DDTAPI_LIBRARY=<32-bit DTAPIMT.lib>` to the CMake command.
  It was only tested with a replacement for the DTAPI, not with a device.
- **Plug-ins (MDAPI)**: up to 64 plug-ins instead of 5, and 4096 filters for all of them together. Plug-ins can start filters while they are being started. They are called in the order of their
  file names. Two plug-ins with the same numbers in their menus don't get each other's commands any more. A plug-in that returns something invalid for the whole stream can't damage the
  buffers any more. Tab and Esc work in up to 128 plug-in windows.
- **Up to 4 GB of memory** on 64-bit Windows instead of 2 GB.
- **Choosing a source module**: no more error windows of Windows and of the old FutureTel and Teleview modules while the list is being made. *OK* can only be clicked once a module is selected.
- **Three or more TBS cards of the same model**: the device number is now the place of the card in the list of Windows. The modules didn't count tuners that they couldn't open, so with the first two cards in use there was no device 2 ("Cannot connect to requested DVB-S tuner"), and device 1 could be the third card. The message also says how many of these tuners Windows lists.
- **A source module that doesn't initialize**: the message has the name of the module and the device number, and can make TSReader ask for another module at the next start.
  The tuning dialog doesn't open behind an error message of a module any more.

The mosaic and everything below it are contributions of [vempireblitz-dev](https://github.com/vempireblitz-dev), based on [their fork](https://github.com/vempireblitz-dev/TSReader) (GPL-3.0).

Version 2.9:

- **Tuning a signal that is too weak to lock**: there's no "Failed to lock signal" any more with the
  source modules for TBS cards. The program runs, shows the level in the general information, for example
  `Signal: Unlocked Quality 0% Signal 63%` and `RF:-52dBm SNR:n/a (no lock)`, and goes on by itself when the lock
  comes. Some drivers tell the SNR without a lock too, others only the level.
  Those of the TBS 6903 and 6908 say nothing, so there both come from the receiver chip: the level always, the SNR as
  soon as there is a carrier, for example `RF:-35dBm SNR:3.7dB (no lock)`. The other source modules close
  their tuner when it doesn't lock, so with them the message stays.
- **Blindscan**: *File > Blindscan...* searches a range of frequencies for transponders, tunes to each one
  and lists frequency, polarity, symbol rate, type, SNR, margin, level, bit rate and services, with the names and types of all
  PIDs below. A double click or *Tune* tunes to a transponder. *Export* saves the list as a table (CSV) or as a satellite list
  for the tuning dialog. It works with the modules for the TBS 6903, 6904SE and 6908. A scan never moves the dish.
  With the TBS 6903, 6904SE and 6908 TSReader measures the spectrum and finds the transponders with the receiver chip itself, which is
  much faster than the scan of the driver: on a TBS 6908 200 MHz of C band with 5 transponders took 5 s, and 500 MHz with 16
  transponders, some of them weak or disturbed by transmitters on the ground, 15 to 25 s. The TBS 6903 has the same receiver chip and works
  the same way, but so far it could only be tried with one transponder that was too weak for a lock. The TBS 6904SE has another
  receiver chip that measures 60 MHz at once: 500 MHz with 5 transponders took 8 s. After the search it reads the names and PIDs of each
  transponder, 1 to 10 s each. If the fast way doesn't work, the driver does the search.
  It tries each transponder only once and misses one now and then, so TSReader lets it search a second time after the first
  results have been checked. With a TBS 6904SE 500 MHz with 9 transponders took 3.5 minutes that way. Transponders that don't lock stay in the list
  with their SNR.
- **Remote control with an Android app** for phones, foldables and tablets: *File > Remote Control...* opens *TSReader Remote*
  (`TSReaderRemote.exe`) on the PC, the app is in `android/`. Choose a profile, see signal and programs, watch the selected program live, record, tune, run a blindscan
  and move the dish. See *Remote Control* below.
- **Positioner: a satellite can be assigned to a stored position.** *File > DiSEqC Positioner* has a list with the satellites. Choose one, enter the number under which the motor
  has stored it and press *Assign*. From then on choosing `58.0W Intelsat 21  [70]` and *Go To* is enough. Each tuner has its own numbers; *Assign* moves nothing and
  *Store* still saves the current position in the motor. With the field empty, *Assign* removes the number.
- **Dark mode**: *View > Dark Mode*, in the main window and in the profile browser. It is one setting for all profiles, off at first,
  and changes the open windows at once. It covers the dialogs of the source modules and the charts too, except charts with their own colors.
  It needs Windows 10 version 1903 or later. The file dialogs of Windows look as Windows wants them.
- **TBS 6528, DVB-S/S2**: new source module `TSReader_BDASource_TBS6528DVBS.dll`, before there were only the ones for cable and terrestrial. It was made
  from the module of the TBS 6928 and hasn't been tried with a TBS 6528 yet, so please report whether it tunes and switches DiSEqC inputs.
- **The TBS 6904SE could crash the PC**: its Windows driver (1.0.0.4 and 1.1.0.4) divides by zero when it is asked for the SNR at the wrong
  moment, for example soon after tuning, and Windows stops with a blue screen. Version 2.8.59 asks it every two seconds, so
  don't use that version with this card. TSReader doesn't ask this driver any more. It calculates the numbers from the
  percentages, so they are estimates now: `RF:~-32dBm SNR:~12dB`, whole decibels, the level in steps of up to 5 dB, and no BER.
  The driver doesn't tell the type of the signal either, it is found by the bit rate a few seconds after the lock.
  The source modules for TBS cards only show level and SNR in dB when the driver was checked for this error: TBS 6903 and 6908.
  For other TBS cards they show quality and signal in percent.
  StreamReader asks the driver in the same way. With a TBS 6904SE the program therefore can't show lock, level, SNR and type
  through StreamReader (`TBS 6904SE: no signal data through StreamReader`), and the alarm for a lost lock doesn't work there: use
  the source module for the TBS 6904SE instead. When this driver is installed, the same happens if StreamReader doesn't tell the
  name of its device, or if `4T2` is on in `StreamReader.ini`. Nothing changes for other cards through StreamReader.
- **Tuning doesn't stop the window for 5 s any more**: the source modules for TBS cards ask for the signal every 5 s and the program had to
  wait for the end of this pause whenever the source was closed, so at every tuning and at the end of the program.
- **Only one restart of the source at a time**: the TUNE command of the Control Server no longer gets in the way of a restart or a
  blindscan that was just started in the window, and closing the program waits until a restart is finished. Both could crash it.
  After parameters that the source doesn't understand the next command works again. DISEQC waits until the source is tuned, and
  answers `557 Source isn't open` when there's nothing it could be sent to.
- **USALS in the positioner window turned the dish to the wrong side** (2.8.53h did, 2.8.57 didn't): a satellite in the
  east was sent as one in the west and the other way round. The commands are the same as in 2.8.57 now.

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

## Contributors

- **Rod Hewitt KG6TTD (G6TTD)** wrote TSReader.
- **[TSReader/TSReader](https://github.com/TSReader/TSReader)** published the source code and moved it to current versions of Visual Studio.
- **[victoria4dx](https://github.com/victoria4dx)** maintains TSReader CE.
- **[vempireblitz-dev](https://github.com/vempireblitz-dev)**: the live video mosaic with sound for each program, the source modules for StreamReader and current
  DekTec devices, the larger plug-in support, the use of 4 GB of memory and the better handling of source modules that can't be loaded or don't initialize
  come from [their fork](https://github.com/vempireblitz-dev/TSReader). The ones here are new implementations based on it; parts of the DekTec module are taken from theirs.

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
├── TSReader_Remote/        # TSReaderRemote.exe: owns the network port, encryption
│                           #   and paired devices. PROTOCOL.md describes what
│                           #   it, the app and TSReader say to each other
├── android/                # The Android app
├── TSReader_StreamReader/  # Source modules for the tuners that StreamReader.dll knows
├── TSReader_DektecASI/     # Source module for DekTec ASI inputs (optional, needs their SDK)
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