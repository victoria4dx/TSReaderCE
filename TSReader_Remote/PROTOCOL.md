# TSReader Remote protocol, version 1

```
Android app  <== TLS ==>  TSReaderRemote.exe  <== named pipe ==>  TSReaderPro.exe (one process per running profile)
```

`TSReaderRemote.exe` ("the host") runs on the PC, owns the network port, knows the paired devices and starts and closes
TSReader. Every running TSReader ("an instance") offers a named pipe that only the same Windows user can open. The host
answers some commands by itself and passes the others on to the instance the connection is attached to.

## 1. Frames

The same on TLS and on the pipe. All numbers little endian.

| Bytes | Meaning |
|---|---|
| 4 | length of the payload, without these 5 bytes |
| 1 | type: `J` (0x4A) JSON in UTF-8, `D` (0x44) stream data (MPEG-TS packets) |
| n | payload |

Limits: a frame from the app at most 64 KiB, before it has logged in 4 KiB. A `J` frame to the app at most 2 MiB, a `D`
frame at most 64 KiB. A frame that is longer, of another type or not valid JSON ends the connection.

Requests: `{"id":7,"cmd":"status", ...}`. `id` is a number the app chooses. The answer has the same `id` and
`"ok":true` with the results, or `"ok":false,"error":"<code>","message":"<English text for the user>"`. Requests may be
sent without waiting for the previous answer; answers can come in another order. Events have no `id`:
`{"event":"status", ...}`. Unknown fields are ignored, in both directions. Unknown command: error `unknown_command`.

Common error codes: `bad_request`, `unknown_command`, `not_attached`, `not_allowed`, `busy` (a dialog is open on the PC
or the source is being tuned), `recording` (would destroy a recording), `not_running`, `not_supported`, `failed`,
`timeout`.

Silence: the app sends something at least every 15 s (`{"cmd":"ping"}` if nothing else). The host ends a connection
after 45 s without a frame. The host sends at least an event `status` or `ping` every 5 s, so that the app notices a dead
connection after 15 s.

## 2. Security

* TLS 1.2 or 1.3, port 14390 by default. The host has a self-signed certificate (ECDSA P-256). **The app doesn't trust any
  authority: it compares the SHA-256 of the certificate (DER) with the one it learned when it was paired**, and nothing else.
* Every device has a random token of 32 bytes of its own. The host stores only the SHA-256 of it.
* Nothing but `hello`, `pair` and `auth` is accepted before the login. A connection has 10 s for that.

### hello
First frame of every connection: `{"id":1,"cmd":"hello","protocol":1,"app":"1.0.0"}`
Answer: `{"id":1,"ok":true,"protocol":1,"nonce":"<base64, 32 bytes>","pairing":true}`. `pairing`: the PC shows a code now.
Other versions: error `protocol` with the `protocol` of the host.

### pair
The PC shows a code of 12 characters (Crockford base32: `0-9A-Z` without I, L, O, U; shown as `ABCD-EFGH-JKMN`) for 5
minutes, as text and in a QR code with
`tsreader://pair?v=1&c=<code>&f=<base64url without padding, SHA-256 of the certificate>&p=<port>&a=<addresses, comma separated, each host or host:port>&n=<name of the PC, percent encoded>`.
With the QR code the app checks the certificate before it sends anything. A code that was typed in is written in capitals without
dashes and spaces, `O` becomes `0`, `I` and `L` become `1`.

`{"id":2,"cmd":"pair","device":"Galaxy Z TriFold","nonce":"<base64, 32 bytes>","proof":"<base64>"}`

`proof` = HMAC-SHA256(key = the 12 characters, message = `"TSReaderRemote pair client v1"` + byte 0 + SHA-256 of the certificate
**the app sees in this connection** + nonce of the host + nonce of the app). So somebody between the two with another certificate can't
pass it on, and can't find a code with 60 bits in 5 minutes.

Answer: `{"id":2,"ok":true,"proof":"<base64>","device_id":"<32 hex digits>","token":"<base64, 32 bytes>","name":"<PC>","addresses":["192.168.1.20:14390","home.example.org:14390"]}`.
Its `proof` has the text `"TSReaderRemote pair server v1"` and the same rest. The app checks it, then stores the certificate's
SHA-256, `device_id`, `token` and addresses. The connection is logged in after that. A code works once; five wrong proofs end it.
Errors: `pairing_off`, `wrong_code`.

### auth
`{"id":2,"cmd":"auth","device_id":"...","token":"..."}` → `{"id":2,"ok":true,"name":"<PC>","version":"2.9.1","addresses":[...],"positioner":true}`.
`positioner`: this device may move the dish. When that is changed on the PC the event `{"event":"device","positioner":true}` comes, within 5 s. Error `auth`: unknown or removed device, the app has to be paired again.

## 3. Commands the host answers

* `ping` → `ok`.
* `profiles` → `{"profiles":[{"name":"1.8m Ku-V (99W)","title":"1.8m Ku-V (99W)","module":"TSReader_BDASource_TBS6904SEA.dll","source":"TBS6904SEA","index":1,"tuning":"12140 V 29994","running":true,"instance":4748}]}`
  in the order of the profile browser. The default profile has the name `""` and the title `Default`. `instance` only while it's running.
* `instances` → `{"instances":[{"instance":4748,"profile":"...","title":"...","state":"running","recording":false}]}`. An event `instances`
  with the same list comes when it changes.
* `start` `{"profile":"...","close":[4748]}` starts TSReader with this profile and its last tuning, without questions on the PC. `close`: instances to
  close first, when they use the same tuner. → `{"instance":5120}` when it's ready to be attached (up to 40 s, longer if others have to finish a recording first). Already running: its number at once.
  Error `tuner_in_use` with `"instances":[4748]`, the numbers of those that use the same module and index and aren't in `close`; error `recording` if one in `close` is
  recording and `"force":true` isn't given.
* `close` `{"instance":4748,"force":false}` closes TSReader. Error `recording` unless `force`.
* `attach` `{"instance":4748}`: the commands of section 4 go to this instance from now on, its events come from it. Answers after a `status` is there:
  `{"status":{...}}`. `{"instance":0}` detaches. When the instance ends: event `{"event":"detached","instance":4748}`.

## 4. Commands the instance answers

### status
Answer `{"status":{...}}`; the event `{"event":"status","status":{...}}` comes every second.

```json
{"instance":4748,"profile":"1.8m Ku-V (99W)","version":"2.9.1",
 "state":"running",
 "dialog":"",
 "source":"TBS DVB-S/S2 6904SE Tuner A Card",
 "tuning":{"kind":"satellite","frequency":12140,"polarity":"V","symbol_rate":29994,"input":1,"lnb":10750,"tone":true,"text":"12140 MHz V/R 29994"},
 "lock":true,"rf":-21.0,"snr":17.9,"min_snr":7.9,"margin":10.0,"ber":0.0,"quality":91,"strength":94,
 "type":"DVB-S2 8PSK 3/4","network":"DVB",
 "rate":59400000,"tei":0,"continuity":0,"run_time":125,
 "program":3,"pid":0,"tables":true,"tables_version":17,
 "can":{"satellite":true,"scan":true,"positioner":true,"video":true,"original":true,"folders":true,"positions":true,"keys":true,"arc":true},
 "recording":{"active":true,"kind":"program","program":3,"name":"HD01","file":"HD01 2026-12-25 1130.ts","bytes":123456789,"seconds":62,"error":""},
 "streams":1}
```

* `state`: `starting`, `tuning`, `running` (also without a lock), `scanning`, `stopped`.
* `dialog`: title of a window on the PC that waits for an answer there; most commands get `busy` as long.
* `kind`: `satellite` (MHz, also with decimals; the PC takes whole ones when it tunes), `terrestrial` (kHz), `other` (files and networks: only `text` counts).
* `lock`: `null` if the source doesn't tell. `rf` (dBm), `snr` (dB), `min_snr`, `margin`, `ber`, `quality`, `strength` (%) are missing when unknown. **They also come without a lock.**
* `rough`: `true` if the tuner only gives estimates (TBS 6904SE): `snr` and `margin` in whole dB, `rf` in steps of up to 5 dB, no `ber`. Otherwise it's missing.
  The same in the items of a blindscan.
* `type` is empty when unknown. `program`: number of the program selected on the PC, 0 for none; `pid`: the selected PID or 0.
* `can`: `original` (quality of the live stream), `folders` (folder and name of a recording), `positions` (stored positions of the motor for satellites) and `keys` CCW plugin is there) came later, and `arc` (Blindscan the Belt) after them. Where they are missing the app doesn't offer these functions.
* `tables`: all program tables are there. `tables_version` changes when the answer of `programs` has changed, but not for the rates and for `now` and `next` alone.
* `kind` of a recording: `program`, `all`, `pids`, or `programs` (every program to a file, only started on the PC; without `bytes` and `seconds`). `error`: text of a write error.
* `message`: with `state` `stopped`, why the last tuning failed. Text for the user, may be empty.

### programs
→ `{"tables_version":17,"programs":[{"program":3,"name":"HD01","provider":"PBS","pmt_pid":48,"pcr_pid":49,"scrambled":false,"service_type":1,
"now":{"title":"News","start":1766683800,"duration":1800,"text":"..."},"next":{...},
"pids":[{"pid":49,"type":2,"name":"MPEG-2 Video","kind":"video","detail":"1920x1080","rate":14200000,"language":"","scrambled":false}]}]}`

`kind`: `video`, `audio`, `other`. `start` is a Unix time, `duration` in seconds. `now`, `next` and `rate` may be missing.
`"key":true`: a key is stored for this program. It isn't `scrambled` any more then, even if the key is wrong.

### Other
* `select` `{"program":3,"pid":0}` selects a program, or one PID of it, on the PC. The live stream follows it.
* `thumbnail` `{"program":3,"pid":49,"width":320}` → `{"jpeg":"<base64>","width":320,"height":180}`. Error `not_available` if there's no picture yet.
* `epg` `{"program":3}` → `{"events":[{"title":"...","start":1766683800,"duration":1800,"text":"..."}]}`, at most 200.
* `satellites` → `{"satellites":[{"index":0,"name":"Galaxy 16","orbital":99.0,"west":true,"count":24,"position":12}]}`, the lists of the PC. `position`: under which number the motor of
  this tuner has stored it, missing if none was assigned. A satellite with a position but without a list comes too, with `count` 0.
* `transponders` `{"satellite":0}` → `{"transponders":[{"frequency":11780,"polarity":"H","symbol_rate":30000,"name":"","standard":"DVB-S2"}]}`,
  `standard` is `DVB-S` or `DVB-S2`.
* `tune` `{"frequency":11780,"polarity":"H","symbol_rate":30000,"input":1}` (satellite sources; without `input` the switch input stays;
  `"standard":"DVB-S"` or `"DVB-S2"` if it is known, otherwise the PC looks for the transponder in its lists) → `ok` when tuning has begun,
  the result shows in `status`. Error `recording` unless `"force":true`, which stops the recording.
* `restart` tunes the same again, with `recording` and `force` like `tune`.
* The error `recording` also comes when nothing is recorded but something else on the PC would be lost, `message` says what.
* `record` `{"kind":"program","program":3}`, `{"kind":"all"}` or `{"kind":"pids","pids":[49,52]}`, optional `"minutes":60` → `{"file":"HD01 2026-12-25 1130.ts"}`. Optional `"folder":"D:\\Recordings"` and
  `"name":"My film"`; without them the PC chooses folder and name. An existing file is never overwritten, the new one gets a number. `failed` if the folder isn't there.
  A program that is recorded is selected on the PC too, so the live stream changes to it.
  Error `recording` if one is running.
* `record_stop` → `ok`.
* `folders` `{"path":"D:\\Recordings"}` → `{"path":"D:\\Recordings","parent":"D:\\","free":1830000000000,"folders":[{"name":"Films"}]}`. An empty `path` lists the drives
  (`name` `D:\`, `label`), without `path` it is the folder of the next recording. Only names of folders on drives of the PC, no files. `parent` is empty for a drive.
* `key` `{"program":6,"key":"112233445566"}` gives the CCW plugin the constant code word of a program: 12 digits, 16 with the checksum bytes, 32 for an even and an odd
  key; spaces don't matter. The plugin stores it, the program is selected. Error `wrong_checksum`: ask, then again with `"force":true`. `bad_request`: not a key. The key never comes back.

### Blindscan
* `scan` `{"from":11700,"to":12200,"polarity":"V"}`; `polarity`: `H`, `V` or `both`. All of them may be missing: the PC takes its last settings. Error `not_supported`
  if the tuner can't, `recording` unless `"force":true`.
* `scan_stop`; what has been found stays.
* `scan_results` → `{"scan":{"active":true,"phase":"search","percent":40,"message":"Searching 11700 - 12200 MHz V","from":11700,"to":12200,"polarity":"V","version":12,
"items":[{"index":0,"frequency":12139.7,"polarity":"V","symbol_rate":30000,"type":"DVB-S2 8PSK 3/4","state":"done","lock":true,"rf":-21.0,"snr":17.9,"margin":10.0,
"rate":59400000,"network":"","tsid":1,"services":[{"program":3,"name":"HD01","provider":"","kind":"tv","scrambled":false,"pids":[{"pid":49,"name":"MPEG-2 Video","kind":"video","language":""}]}]}]}}`.
  `phase`: `idle`, `search`, `check` (tunes to each to read level and services), `done`, `stopped`, `failed`. `state` of an item: `found`, `checking`, `done`.
  `kind` of a service: `tv`, `radio`, `data`.
* The event `{"event":"scan","scan":{...without items...}}` comes when something has changed; when `version` differs, ask for the results.
* `scan_tune` `{"index":0}` ends the scan if it's still active and tunes to this item. Error `recording` unless `"force":true`. With `"program":3` and maybe `"pid":49` that one is
  selected as soon as the tables are there.

### Positioner
Only if `auth` said `"positioner":true`, otherwise `not_allowed` (the host checks it). Only while the instance is running and `can.positioner`.
* `positioner_info` → `{"latitude":40.0,"longitude":-100.0,"max_position":255,"last":{"kind":"position","position":3}}`, `last` also
  `{"kind":"usals","orbital":99.0,"west":true}`, `{"kind":"moved"}` or missing; `latitude` and `longitude` are missing when they aren't entered on the PC.
* `positioner_goto` `{"position":3}` (0 to 255; 0 is the reference position).
* `positioner_usals` `{"orbital":99.0,"west":true}` (needs the location) → `{"angle":-2.3}`. Error `below_horizon`, `no_location`.
* `positioner_assign` `{"orbital":58.0,"west":true,"position":70}` notes on the PC that the motor has stored this satellite as 70, `"position":null` removes it. Nothing moves.
* `positioner_step` `{"direction":"east","steps":1}` (1 to 20).
* `positioner_hold` `{"direction":"east"}`: moves as long as it's repeated every 500 ms. The PC stops the motor by itself when it hasn't come for 1.5 s, when the
  connection ends or after 60 s. The motor is told a time limit too, in case the PC fails.
* `positioner_stop`. Always allowed, also for a device that may not move the dish, during a scan and while the source is being tuned (then it's sent as soon as
  the source runs). It also ends the movement that another device is holding: `positioner_hold` of that one is answered with `busy` until it has sent
  `positioner_stop` itself or nothing for 1.5 s, so its button has to be released first. The same after the 60 s.
  With `"own":true` it does something only if this device was the last one that moved the dish, so it leaves the movement of another one alone, also one
  to a position: for a button that was let go, while the button to stop comes without it.
* While one device is holding a direction, all other commands of the others are answered with `busy`.
* `positioner_store` `{"position":3,"confirm":true}`, `positioner_limit` `{"limit":"east"|"west"|"off","confirm":true}`.

### Blindscan the Belt
The dish goes from satellite to satellite and each one is scanned, by several tuners at the same time when the dish has them. Only with `can.arc`. All of it uses the settings
of the profile, the same ones as the window on the PC. `arc_info`, `arc_results`, `arc_picture`, `arc_ignored` and `arc_stop` are always allowed, the others need the permission
to move the dish (`not_allowed`).
* `arc_info` → `{"from":11700,"to":12200,"polarity":"H","peak":false,"speed":1.5,"tuners":[{"name":"2.8m Ku-H","polarity":"H","from":11700,"to":12200,"motor":true}],
"satellites":[{"orbital":99.0,"west":true,"name":"Galaxy 16","position":12,"wanted":true,"skip":[1]}]}`. `tuners`: the first one is the one of this program. `polarity` can also be
  `none`: that tuner only moves the dish. `satellites`: the ones with a stored position. `skip`: numbers of the tuners (from 0) that don't scan this satellite.
* `arc_set` `{"from":11700,"to":12200,"polarity":"both","peak":true,"speed":1.5,"satellites":[{"orbital":99.0,"west":true,"wanted":true,"skip":[1]}]}` → like `arc_info`. Everything may be
  missing, also satellites and what is in them, and then stays as it is. `busy` while a scan is running.
* `arc_start` begins with the stored settings; the results from before are gone. Errors like `scan`, and `bad_request` if nothing is chosen.
* `arc_stop` ends the scan and stops the motor. `arc_there`: the dish is where it should be, don't wait any longer.
* The event `{"event":"arc","arc":{"active":true,"moving":false,"percent":12,"message":"...","waiting":3,"run":1,"version":40}}` comes when something has changed. `waiting`: pictures
  that aren't decoded yet.
* `arc_results` → `{"arc":{...as in the event...,"satellites":[{"orbital":99.0,"west":true,"name":"Galaxy 16","state":"running","error":"","peak":"","count":4,"locked":3,"ignored":0,
"version":70012}]}}`. `state`: `waiting`, `running`, `done`, `stopped`, `failed`. `error`: text, also when only one of the tuners had a problem.
* `arc_results` `{"satellite":0,"run":1}` → `{"items":[...]}`, the transponders of one satellite (number in the list above); ask again when its `version` differs. The items are the ones
  of `scan_results` with `"tuner":"profile"` (empty: the one of this program), `grab` (another number when the pictures are taken again) and
  `"pictures":[{"program":3,"pid":49,"name":"HD01","state":"waiting"|"there"|"none"}]`. `index` is the number for the commands below.
* `arc_picture` `{"run":1,"item":0,"picture":0}` → `{"jpeg":"<base64>","width":320,"height":180}`.
* `arc_tune` `{"run":1,"item":0,"program":3,"pid":49}` → `{"way":12}`: seconds until the dish is there, 0 if it is. Then it is tuned and the program is selected. With `"profile":"..."` the
  transponder belongs to another tuner: the TSReader with this profile is started when the dish is there. Errors like `scan_tune`.
* `arc_ignore` `{"run":1,"item":0}` leaves this transponder out from now on. `arc_ignored` → `{"ignored":[{"orbital":99.0,"west":true,"frequency":11780.0,"polarity":"H","symbol_rate":30000,
"name":""}]}`, `arc_unignore` with the values of one of them.
* `not_available`: `run` isn't the current one any more.

## 5. Live stream

A connection of its own: `hello`, `auth`, then
`{"id":3,"cmd":"stream","instance":4748,"quality":"720p","audio":0}` → `ok`. From then on `D` frames with an MPEG transport stream (H.264 and AAC stereo) and events:

* `{"event":"stream","state":"start","program":3,"name":"HD01","width":1280,"height":720,"aspect":1.7778}`: a new stream starts with the next `D` frame, the time stamps begin again. The app makes a
  new source for its player. Comes at the beginning, when another program is selected, after tuning, when the quality changes and after an error in the stream.
  `width` and `height` are the coded size, 0 for sound only. `aspect`: width by height on the screen, differs from it with 4:3 and anamorphic pictures; missing
  without video. `name` may be empty right after tuning, the name in `programs` comes later.
* `{"event":"stream","state":"waiting","message":"No signal"}`: there will be no data for the moment.
* `{"event":"stream","state":"audio","audio":52,"tracks":[{"pid":52,"name":"MPEG-1 Audio","language":"eng"}]}`: what can be heard.

The app may send in this connection: `{"id":4,"cmd":"stream_set","quality":"480p","audio":53}` (either may be missing) and `ping`.
`quality`: `1080p`, `720p`, `480p`, `360p` (6, 3, 1.2 and 0.6 Mbit/s), `original` or `audio` (only sound). `audio`: a PID, 0 for the first one.

`original`: video and sound as they are received, if the device can play them. `"decoders":["h264","h264-10","h264-422","hevc","hevc-10","mpeg2","aac","ac3","eac3","mp2"]` in
`stream` and `stream_set` says what it can; the PC converts the rest: sound to AAC (Dolby E, SMPTE 302M always, with the time stamps of the original), video to H.264 with 1080 lines.
Then the packets keep their PIDs and time stamps, stream types are those of the source, and a packet with only an adaptation field and `random_access_indicator` stands in front of
each picture where a decoder can begin.
At most 2 streams per instance: error `too_many`. When the network is too slow the PC leaves out whole groups of pictures; the app shows only what it gets.
