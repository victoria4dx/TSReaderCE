#!/usr/bin/env python3
"""A TSReader Remote host without TSReader, for testing the app.

Speaks the protocol of TSReader_Remote/PROTOCOL.md with invented profiles, tuners, programs, a blindscan, a recording and
a dish. No tuner and no motor is touched. The live stream is a test picture of mpv with a clock and a tone.

    python mock_host.py --code ABCDEFGHJKMN            (in the emulator the PC has the address 10.0.2.2)
    python mock_host.py --ctl '{"op":"fail","cmd":"tune","error":"busy"}'

The second form talks to a running mock host over its control port and makes things go wrong on demand, see Control.
Needs Python 3.9 or later, openssl (comes with Git for Windows) and, for the live stream, mpv.
"""
import argparse
import base64
import collections
import hashlib
import hmac
import json
import math
import os
import random
import secrets
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.parse

PORT = 14390
CONTROL_PORT = 14391
CODE_LETTERS = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"
CODE_LIFETIME = 300
LOGIN_TIME = 10
SILENCE_LIMIT = 45
MAX_FROM_APP = 64 * 1024
MAX_BEFORE_LOGIN = 4 * 1024
MAX_DATA = 64 * 1024 // 188 * 188
MIN_SNR = 7.9
QUALITIES = {"original": (1920, 1080, 12000), "1080p": (1920, 1080, 6000), "720p": (1280, 720, 3000), "480p": (854, 480, 1200), "360p": (640, 360, 600), "audio": (0, 0, 128)}


FOLDERS = {"C:\\": ["Users"], "C:\\Users": [], "D:\\": ["Films", "Recordings"], "D:\\Films": [], "D:\\Recordings": ["News", "Sport"],
           "D:\\Recordings\\News": [], "D:\\Recordings\\Sport": []}


class Refused(Exception):
    """A command that is answered with an error."""

    def __init__(self, code, message="", **more):
        super().__init__(code)
        self.code, self.message, self.more = code, message, more


# ---------------------------------------------------------------- invented data

def pid(number, kind, name, rate, language="", detail="", type_=0, scrambled=False):
    return {"pid": number, "type": type_, "name": name, "kind": kind, "detail": detail, "rate": rate, "language": language, "scrambled": scrambled}


def program(number, name, provider, video="1920x1080", audio=("eng",), scrambled=False, codec="H.264 Video", rate=8_000_000, radio=False):
    base = number * 16
    pids = []
    if not radio:
        pids.append(pid(base + 1, "video", codec, rate, detail=video, type_=0x1B if "264" in codec else 0x02, scrambled=scrambled))
    for i, language in enumerate(audio):
        pids.append(pid(base + 2 + i, "audio", "AC-3 Audio" if i == 0 and not radio else "MPEG-1 Audio", 384_000 if i == 0 else 192_000, language, type_=0x81, scrambled=scrambled))
    pids.append(pid(base + 9, "other", "DVB Subtitles" if not radio else "RDS data", 24_000, audio[0], type_=0x06))
    return {"program": number, "name": name, "provider": provider, "pmt_pid": base, "pcr_pid": base + 1 if not radio else base + 2,
            "scrambled": scrambled, "service_type": 2 if radio else 1, "pids": pids}


MULTIPLEXES = {
    (12140, "V"): (29994, 17.9, "DVB-S2 8PSK 3/4", [
        program(1, "PBS HD", "PBS", audio=("eng", "spa")), program(2, "PBS Kids", "PBS", "1280x720", codec="MPEG-2 Video"),
        program(3, "HD01", "PBS", audio=("eng", "spa", "mul"), rate=14_200_000), program(4, "Create", "PBS", "720x480", codec="MPEG-2 Video", rate=3_100_000),
        program(5, "World", "PBS", "720x480", codec="MPEG-2 Video", rate=2_800_000), program(6, "Backhaul feed with a rather long name 6", "", scrambled=True),
        program(7, "Classical 24", "MPR", radio=True), program(8, "Jazz at night", "WBGO", radio=True), program(9, "Data service", "", radio=True, audio=("und",)),
    ]),
    (11780, "H"): (30000, 12.4, "DVB-S2 QPSK 3/4", [program(1, "News feed 1", "Agency"), program(2, "News feed 2", "Agency", audio=("eng", "ara"))]),
    (11930, "H"): (20000, 10.1, "DVB-S QPSK 5/6", [program(101, "Sports 1", "Sport TV", audio=("spa",)), program(102, "Sports 2", "Sport TV", audio=("spa",), scrambled=True)]),
    (12060, "V"): (5000, 9.0, "DVB-S2 8PSK 2/3", [program(1, "Studio B", "", rate=4_000_000)]),
    (4120, "V"): (4937, 8.8, "DVB-S2 QPSK 1/2", [program(1, "Weather loop", "NOAA", "720x480", codec="MPEG-2 Video", rate=2_100_000)]),
}

SATELLITES = [
    ("Galaxy 16", 99.0, True, [(11780, "H", 30000, "Agency"), (11930, "H", 20000, "Sport TV"), (12060, "V", 5000, "Studio B"), (12140, "V", 29994, "PBS")] +
     [(11720 + 20 * i, "HV"[i % 2], 30000 if i % 3 else 6111, "") for i in range(20)]),
    ("SES-3", 103.0, True, [(4120, "V", 4937, "Weather"), (3980, "H", 30000, "")]),
    ("AMC-11", 131.0, True, [(4040, "H", 30000, ""), (4060, "V", 30000, "")]),
    ("Galaxy 19", 97.0, True, [(11836 + 32 * i, "V" if i % 2 else "H", 20765, "") for i in range(12)]),
    ("Hispasat 30W-5", 30.0, True, [(11884, "V", 27500, "")]),
    ("Astra 19.2", 19.2, False, [(11493, "H", 22000, "")]),
]

PROFILES = [
    ("", "Default", "TSReader_BDASource_TBS6904SEA.dll", "TBS6904SEA", 1, (12140, "V"), 99.0),
    ("1.8m Ku-V (99W)", "1.8m Ku-V (99W)", "TSReader_BDASource_TBS6904SEA.dll", "TBS6904SEA", 1, (12140, "V"), 99.0),
    ("1.8m Ku-H (99W)", "1.8m Ku-H (99W)", "TSReader_BDASource_TBS6904SEB.dll", "TBS6904SEB", 2, (11780, "H"), 99.0),
    ("3.1m C-V (103W)", "3.1m C-V (103W)", "TSReader_BDASource_TBS6904SEC.dll", "TBS6904SEC", 3, (4120, "V"), 103.4),
    ("90cm Ku multi switch, a profile with quite a long name", "90cm Ku multi switch, a profile with quite a long name", "TSReader_BDASource_TBS6904SED.dll", "TBS6904SED", 4, (11930, "H"), 99.0),
    ("Antenna", "Antenna", "TSReader_HDHomeRun.dll", "HDHomeRun", 0, None, 0),
    ("Recordings", "Recordings", "TSReader_File.dll", "File", 0, None, 0),
]


# ---------------------------------------------------------------- a tiny JPEG writer, for the thumbnails

def jpeg(width, height, colour):
    """A baseline JPEG of blocks with one colour each; colour(x, y) gives (r, g, b) for 0 <= x, y < 1."""
    dc_bits = [0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0]
    codes, code = {}, 0
    value = 0
    for length, count in enumerate(dc_bits, 1):
        for _ in range(count):
            codes[value] = (code, length)
            code += 1
            value += 1
        code <<= 1
    quant = 8
    out = bytearray(b"\xff\xd8\xff\xe0\x00\x10JFIF\x00\x01\x01\x00\x00\x01\x00\x01\x00\x00")
    out += b"\xff\xdb\x00\x43\x00" + bytes([quant]) * 64
    out += b"\xff\xc0" + struct.pack(">HBHHB", 17, 8, height, width, 3) + b"\x01\x11\x00\x02\x11\x00\x03\x11\x00"
    out += b"\xff\xc4\x00\x1f\x00" + bytes(dc_bits) + bytes(range(12))
    out += b"\xff\xc4\x00\x14\x10" + bytes([1] + [0] * 15) + b"\x00"  # one AC code: end of block
    out += b"\xff\xda\x00\x0c\x03\x01\x00\x02\x00\x03\x00\x00\x3f\x00"
    bits, count, last = 0, 0, [0, 0, 0]

    def put(v, n):
        nonlocal bits, count
        bits, count = bits << n | v, count + n
        while count >= 8:
            byte = bits >> (count - 8) & 0xFF
            out.append(byte)
            if byte == 0xFF:
                out.append(0)
            count -= 8
        bits &= (1 << count) - 1

    rows, columns = (height + 7) // 8, (width + 7) // 8
    for y in range(rows):
        for x in range(columns):
            r, g, b = colour(x / columns, y / rows)
            for i, v in enumerate((0.299 * r + 0.587 * g + 0.114 * b - 128, -0.1687 * r - 0.3313 * g + 0.5 * b, 0.5 * r - 0.4187 * g - 0.0813 * b)):
                level = round(v * 8 / quant)
                diff, last[i] = level - last[i], level
                size = abs(diff).bit_length()
                put(*codes[size])
                if size:
                    put(diff if diff > 0 else diff + (1 << size) - 1, size)
                put(0, 1)
    if count:
        put((1 << (8 - count)) - 1, 8 - count)
    return bytes(out + b"\xff\xd9")


def picture_of(number):
    def colour(x, y):
        hue = (number * 0.17 + x * 0.25) % 1
        k = [abs((hue * 6 + n) % 6 - 3) - 1 for n in (0, 4, 2)]
        light = 60 + 150 * (1 - y) * (0.6 + 0.4 * math.sin(x * 9 + number))
        return tuple(max(0, min(255, light * (0.45 + 0.55 * max(0, min(1, c))))) for c in k)
    return jpeg(320, 180, colour)


def guide(number, count=40):
    titles = ["News at the full hour", "Nature: the great river", "Antiques on the road", "Science tonight", "A very long title of a documentary about antennas, dishes and the people who align them",
              "Weather", "Jazz club", "The kitchen garden", "Local history", "Late movie"]
    start = int(time.time()) // 1800 * 1800
    return [{"title": titles[(i + number) % len(titles)], "start": start + 1800 * i, "duration": 1800,
             "text": "An invented event for testing. " * (1 + i % 4)} for i in range(count)]


# ---------------------------------------------------------------- one simulated TSReader

class Instance:
    def __init__(self, host, number, profile):
        self.host, self.number, self.profile = host, number, profile
        self.name, self.title, _, self.source, self.index, tuning, self.best_dish = profile
        self.satellite = tuning is not None
        self.started = time.time()
        self.dish = self.best_dish
        self.tuning = {"frequency": tuning[0], "polarity": tuning[1], "input": 1} if tuning else {}
        self.tuning_until = 0
        self.dialog = ""
        self.override = {}
        self.recording = None
        self.last_error = ""
        self.scan = {"active": False, "phase": "idle", "percent": 0, "message": "", "from": 11700, "to": 12200, "polarity": "both", "version": 0, "items": []}
        self.arc = {"active": False, "moving": False, "percent": 0, "message": "", "waiting": 0, "run": 0, "version": 0, "satellites": []}
        self.arc_items, self.arc_ignored = [], []
        self.arc_info = {"from": 11700, "to": 12200, "polarity": "H", "peak": False, "speed": 1.5,
                         "tuners": [{"name": self.title, "polarity": "H", "from": 11700, "to": 12200, "motor": True}, {"name": "1.8m Ku-H (99W)", "polarity": "V", "from": 11700, "to": 12200, "motor": False}],
                         "satellites": [{"orbital": o, "west": True, "name": n, "position": i + 1, "wanted": True, "skip": []} for i, (o, n) in enumerate(((97.0, "Galaxy 19"), (99.0, "Galaxy 16"), (103.0, "SES-3"), (131.0, "AMC-11")))]}
        self.program, self.pid = 0, 0
        self.tables_version = 1
        self.positions = {1: 99.0, 2: 103.0, 3: 131.0}
        self.last_position = None
        self.motor = {0: 12, 1: 70}
        self.moving = None          # (direction, time of the last hold, time of the first)
        self.target = None
        self.noise = 0.0
        self.tune_changed()

    def tune_changed(self):
        self.tuning_until = time.time() + 1.5
        self.program = self.pid = 0
        self.tables_version += 1
        self.stream_version = secrets.token_hex(4)

    # The signal

    def mux(self):
        if not self.satellite:
            return (0, 15.0, "8VSB", MULTIPLEXES[(12140, "V")][3][:3]) if self.source == "HDHomeRun" else (0, None, "", MULTIPLEXES[(11780, "H")][3])
        for (frequency, polarity), mux in MULTIPLEXES.items():
            if abs(frequency - self.tuning["frequency"]) <= 3 and polarity == self.tuning["polarity"]:
                return mux
        return None

    def level(self):
        """SNR and lock. The dish loses 3 dB for every half degree it points beside the satellite."""
        mux = self.mux()
        if mux is not None and mux[1] is None:
            return None, True
        self.noise = self.noise * 0.7 + random.uniform(-0.15, 0.15)
        peak = mux[1] if mux else 1.5
        error = abs(self.dish - self.best_dish) if self.satellite else 0
        snr = max(0.0, peak - 12 * error * error + self.noise)
        snr = self.override.get("snr", snr)
        lock = self.override.get("lock", snr >= MIN_SNR and time.time() > self.tuning_until and mux is not None)
        return round(snr, 1), lock

    def programs(self):
        mux = self.mux()
        if mux is None or not self.level()[1]:
            return []
        result = []
        for p in mux[3]:
            p = dict(p, pids=[dict(x, rate=int(x["rate"] * random.uniform(0.97, 1.03))) for x in p["pids"]])
            if p["program"] < 9:
                events = guide(p["program"], 2)
                p["now"], p["next"] = events
            result.append(p)
        return result

    def tick(self, seconds):
        if self.moving:
            direction, last, first = self.moving
            if time.time() - last > 1.5 or time.time() - first > 60:
                self.host.note({"cmd": "motor", "stopped": "no hold for 1.5 s" if time.time() - last > 1.5 else "60 s"})
                self.moving = None
            else:
                self.dish += 0.25 * seconds * (1 if direction == "west" else -1)
        elif self.target is not None:
            step = 1.5 * seconds
            self.dish = self.target if abs(self.target - self.dish) <= step else self.dish + math.copysign(step, self.target - self.dish)
            if self.dish == self.target:
                self.target = None
        if self.recording:
            r = self.recording
            r["bytes"] += int(r["rate"] / 8 * seconds)
            if r["until"] and time.time() > r["until"]:
                self.recording = None
        if self.scan["active"]:
            self.tick_scan(seconds)
        if self.arc["active"]:
            self.tick_arc(seconds)

    def tick_scan(self, seconds):
        s = self.scan
        s["elapsed"] = s.get("elapsed", 0) + seconds
        found = s["planned"]
        if s["phase"] == "search":
            s["percent"] = min(100, int(s["elapsed"] / 6 * 100))
            s["message"] = f"Searching {s['from']} - {s['to']} MHz {s['polarity']}"
            for i, item in enumerate(found):
                if len(s["items"]) == i and s["percent"] > (i + 1) * 90 / (len(found) + 1):
                    s["items"].append(item)
                    s["version"] += 1
            if s["percent"] == 100:
                s.update(phase="check", percent=0, elapsed=0)
        elif s["phase"] == "check":
            at = int(s["elapsed"] / 1.5)
            for i, item in enumerate(s["items"]):
                state = "done" if i < at else "checking" if i == at else "found"
                if item["state"] != state:
                    item["state"] = state
                    s["version"] += 1
                    if state == "done":
                        item.update(item.pop("later", {}))
            s["percent"] = min(100, int(at * 100 / max(1, len(s["items"]))))
            s["message"] = f"Reading {min(at + 1, len(s['items']))} of {len(s['items'])}"
            if at >= len(s["items"]):
                s.update(active=False, phase="done", percent=100, message="")
        self.host.send_event(self.number, {"event": "scan", "scan": self.scan_header()})

    def scan_header(self):
        return {k: v for k, v in self.scan.items() if k not in ("items", "planned", "elapsed")}

    def status(self):
        snr, lock = self.level()
        now = time.time()
        tuning_now = now < self.tuning_until
        mux = self.mux()
        if self.satellite:
            t = self.tuning
            rate = mux[0] if mux else t.get("symbol_rate", 27500)
            low = t["frequency"] < 5000
            tuning = {"kind": "satellite", "frequency": t["frequency"], "polarity": t["polarity"], "symbol_rate": rate, "input": t["input"], "lnb": 5150 if low else 10750,
                      "tone": not low, "text": f"{t['frequency']} MHz {t['polarity']} {rate}"}
        elif self.source == "HDHomeRun":
            tuning = {"kind": "terrestrial", "frequency": 563000, "text": "563 MHz, channel 29"}
        else:
            tuning = {"kind": "other", "text": "HD01 2026-12-24 2000.ts"}
        result = {"instance": self.number, "profile": self.name, "version": "2.9.1", "state": "scanning" if self.scan["active"] else "tuning" if tuning_now else "running",
                  "dialog": self.dialog, "source": f"{self.source} (simulated)", "tuning": tuning, "lock": lock, "type": mux[2] if mux and lock else "", "network": "DVB" if lock else "",
                  "rate": int(59_400_000 * random.uniform(0.999, 1.001)) if lock else 0, "tei": 0, "continuity": 0, "run_time": int(now - self.started),
                  "program": self.program, "pid": self.pid, "tables": lock, "tables_version": self.tables_version * 2 + bool(lock),
                  "can": {"satellite": self.satellite, "scan": self.satellite, "positioner": self.satellite, "video": True,
                          "original": True, "folders": True, "positions": self.satellite, "keys": True, "arc": self.satellite},
                  "recording": {"active": False, "error": self.last_error}, "streams": self.host.stream_count(self.number)}
        if snr is not None:
            result.update(snr=snr, min_snr=MIN_SNR, margin=round(snr - MIN_SNR, 1), rf=round(-38 + snr * 0.9, 1), ber=0.0 if lock else 1.0e-3,
                          quality=max(0, min(100, int(snr * 5))), strength=max(0, min(100, int(50 + snr * 2.4))))
        if lock is None:
            result["lock"] = None
        if self.recording:
            r = self.recording
            result["recording"] = {"active": True, "kind": r["kind"], "program": r["program"], "name": r["name"], "file": r["file"], "bytes": r["bytes"],
                                   "seconds": int(now - r["start"]), "error": self.last_error}
        return result

    # Blindscan the Belt: every satellite takes 3 seconds, one for the way and two for its transponders

    def arc_header(self):
        return {k: v for k, v in self.arc.items() if k not in ("satellites", "elapsed")}

    def tick_arc(self, seconds):
        a = self.arc
        a["elapsed"] += seconds
        at, rest = int(a["elapsed"] / 3), a["elapsed"] % 3
        for i, s in enumerate(a["satellites"]):
            s["state"] = "done" if i < at else "running" if i == at else "waiting"
        if at >= len(a["satellites"]):
            return self.end_arc("Done")
        s = a["satellites"][at]
        a.update(moving=rest < 1, percent=int(a["elapsed"] * 100 / 3 / len(a["satellites"])), message=f"Satellite {at + 1} of {len(a['satellites'])}, {s['orbital']} W: " + ("the dish moves" if rest < 1 else "searching"))
        count = 0 if rest < 1 else 1 if rest < 2 else 2
        for (frequency, pol), (rate, snr, type_, programs) in list(sorted(MULTIPLEXES.items()))[at % 2:at % 2 + count][s["count"]:]:
            if [1 for g in self.arc_ignored if g["orbital"] == s["orbital"] and g["frequency"] == frequency - 0.3]:
                s["ignored"] = 1
                continue
            services = [{"program": p["program"], "name": p["name"], "provider": p["provider"], "kind": "radio" if p["service_type"] == 2 else "tv", "scrambled": p["scrambled"],
                         "pids": [{k: x[k] for k in ("pid", "name", "kind", "language")} for x in p["pids"]]} for p in programs]
            self.arc_items.append({"satellite": at, "index": len(self.arc_items), "frequency": frequency - 0.3, "polarity": pol, "symbol_rate": rate, "type": type_, "state": "done", "lock": True, "rf": -21.0, "snr": snr,
                                   "margin": round(snr - MIN_SNR, 1), "rate": rate * 1900, "network": "DVB", "tsid": 1, "services": services, "tuner": "" if pol == "H" else self.arc_info["tuners"][1]["name"], "grab": 1,
                                   "pictures": [{"program": p["program"], "pid": p["pids"][0]["pid"], "name": p["name"], "state": "there"} for p in programs if not p["scrambled"] and p["service_type"] != 2]})
            s.update(count=s["count"] + 1, locked=s["locked"] + 1, version=s["version"] + 1)
        a["version"] += 1
        self.host.send_event(self.number, {"event": "arc", "arc": self.arc_header()})

    def end_arc(self, text):
        self.arc.update(active=False, moving=False, percent=100, message=text, version=self.arc["version"] + 1)
        self.host.send_event(self.number, {"event": "arc", "arc": self.arc_header()})

    def arc_item(self, q):
        if int(q["run"]) != self.arc["run"] or int(q["item"]) >= len(self.arc_items):
            raise Refused("not_available", "There are new results meanwhile.")
        return self.arc_items[int(q["item"])]

    def do_arc_info(self, q):
        return self.arc_info

    def do_arc_set(self, q):
        if self.arc["active"]:
            raise Refused("busy", "The scan is still running.")
        self.arc_info.update({k: q[k] for k in ("from", "to", "polarity", "peak", "speed") if k in q})
        for new in q.get("satellites", []):
            for s in self.arc_info["satellites"]:
                if (s["orbital"], s["west"]) == (new["orbital"], new["west"]):
                    s.update({k: new[k] for k in ("wanted", "skip") if k in new})
        return self.arc_info

    def do_arc_start(self, q):
        self.stop_recording_if(q)
        wanted = [s for s in self.arc_info["satellites"] if s["wanted"] and len(s["skip"]) < 2]
        if not wanted:
            raise Refused("bad_request", "Choose at least one satellite and a tuner that scans it.")
        self.arc_items = []
        self.arc = {"active": True, "moving": True, "percent": 0, "message": "", "waiting": 0, "run": self.arc["run"] + 1, "version": self.arc["version"] + 1, "elapsed": 0,
                    "satellites": [{"orbital": s["orbital"], "west": s["west"], "name": s["name"], "state": "waiting", "error": "", "peak": "", "count": 0, "locked": 0, "ignored": 0, "version": 1} for s in wanted]}

    def do_arc_stop(self, q):
        if self.arc["active"]:
            for s in self.arc["satellites"]:
                if s["state"] in ("running", "waiting"):
                    s["state"] = "stopped"
            self.end_arc("Stopped")

    def do_arc_there(self, q):
        if self.arc["active"] and self.arc["elapsed"] % 3 < 1:
            self.arc["elapsed"] += 1 - self.arc["elapsed"] % 3

    def do_arc_results(self, q):
        if "satellite" not in q:
            return {"arc": dict(self.arc_header(), satellites=self.arc["satellites"])}
        if int(q["run"]) != self.arc["run"]:
            raise Refused("not_available", "There are new results meanwhile.")
        return {"items": [{k: v for k, v in i.items() if k != "satellite"} for i in self.arc_items if i["satellite"] == q["satellite"] and not i.get("hidden")]}

    def do_arc_picture(self, q):
        item = self.arc_item(q)
        return {"jpeg": base64.b64encode(picture_of(item["pictures"][int(q["picture"])]["program"])).decode(), "width": 320, "height": 180}

    def do_arc_tune(self, q):
        self.stop_recording_if(q)
        item = self.arc_item(q)
        self.end_arc("Stopped") if self.arc["active"] else None
        if item["tuner"]:
            self.host.start_instance("1.8m Ku-H (99W)", [], False, fast=True)
            other = next(i for i in self.host.instances.values() if i.name == "1.8m Ku-H (99W)")
            other.tuning = {"frequency": round(item["frequency"]), "polarity": item["polarity"], "symbol_rate": item["symbol_rate"], "input": 1}
            other.tune_changed()
            return {"way": 1, "profile": item["tuner"]}
        self.tuning = {"frequency": round(item["frequency"]), "polarity": item["polarity"], "symbol_rate": item["symbol_rate"], "input": self.tuning["input"]}
        self.tune_changed()
        self.program, self.pid = int(q.get("program", 0)), int(q.get("pid", 0))
        return {"way": 1}

    def do_arc_ignore(self, q):
        item = self.arc_item(q)
        item["hidden"] = True
        s = self.arc["satellites"][item["satellite"]]
        s.update(count=s["count"] - 1, version=s["version"] + 1)
        self.arc["version"] += 1
        self.arc_ignored.append({"orbital": s["orbital"], "west": s["west"], "frequency": item["frequency"], "polarity": item["polarity"], "symbol_rate": item["symbol_rate"], "name": item["services"][0]["name"] if item["services"] else ""})
        self.host.send_event(self.number, {"event": "arc", "arc": self.arc_header()})

    def do_arc_ignored(self, q):
        return {"ignored": self.arc_ignored}

    def do_arc_unignore(self, q):
        self.arc_ignored = [g for g in self.arc_ignored if (g["orbital"], g["frequency"]) != (q["orbital"], q["frequency"])]

    # The commands

    def command(self, name, q):
        handler = getattr(self, "do_" + name, None)
        if handler is None:
            raise Refused("unknown_command", f"Unknown command {name}")
        if self.dialog and name not in ("status", "programs", "positioner_stop", "scan_results", "positioner_info", "arc_info", "arc_results", "arc_picture", "arc_ignored", "arc_stop"):
            raise Refused("busy", f"The window \"{self.dialog}\" is open on the PC")
        return handler(q) or {}

    def do_status(self, q):
        return {"status": self.status()}

    def do_programs(self, q):
        return {"tables_version": self.status()["tables_version"], "programs": [p for p in self.programs() for _ in range(2 if self.host.double else 1)]}

    def do_select(self, q):
        wanted = int(q["program"])
        if wanted and wanted not in [p["program"] for p in self.programs()]:
            raise Refused("bad_request", "There is no such program")
        if wanted != self.program:
            self.stream_version = secrets.token_hex(4)
        self.program, self.pid = wanted, int(q.get("pid", 0))

    def do_thumbnail(self, q):
        number = int(q["program"])
        if number == 5:
            raise Refused("not_available", "There is no picture yet")
        return {"jpeg": base64.b64encode(picture_of(number)).decode(), "width": 320, "height": 180}

    def do_epg(self, q):
        return {"events": guide(int(q["program"])) if int(q["program"]) < 9 else []}

    def do_satellites(self, q):
        return {"satellites": [{"index": i, "name": s[0], "orbital": s[1], "west": s[2], "count": len(s[3]), **({"position": self.motor[i]} if i in self.motor else {})} for i, s in enumerate(SATELLITES)]}

    def do_positioner_assign(self, q):
        i = next((i for i, s in enumerate(SATELLITES) if abs(s[1] - float(q["orbital"])) < 0.05 and s[2] == q["west"]), None)
        if i is None:
            raise Refused("bad_request", "There is no such satellite")
        if q.get("position") is None:
            self.motor.pop(i, None)
        else:
            self.motor[i] = int(q["position"])

    def do_folders(self, q):
        path = q.get("path", "D:\\Recordings")
        if path == "":
            return {"path": "", "folders": [{"name": "C:\\", "label": "System"}, {"name": "D:\\", "label": "Recordings"}]}
        if path not in FOLDERS:
            raise Refused("not_available", "There's no such folder on the PC.")
        parent = "" if path.endswith("\\") else path.rsplit("\\", 1)[0]
        return {"path": path, "parent": parent + "\\" if len(parent) == 2 else parent, "free": 1_830_000_000_000, "folders": [{"name": n} for n in FOLDERS[path]]}

    def do_key(self, q):
        key = "".join(q["key"].split())
        if len(key) not in (12, 16, 32) or any(c not in "0123456789abcdefABCDEF" for c in key):
            raise Refused("bad_request", "A key has 12 characters (0-9, A-F), 16 with the checksum bytes, or 32 for two keys.")
        b = bytes.fromhex(key)
        if len(b) != 6 and not q.get("force") and any(sum(b[i:i + 3]) & 255 != b[i + 3] for i in range(0, len(b), 4)):
            raise Refused("wrong_checksum", "The checksum bytes don't match the rest of the key, so it may have been mistyped.")

    def do_transponders(self, q):
        return {"transponders": [{"frequency": f, "polarity": p, "symbol_rate": r, "name": n, "standard": "DVB-S2"} for f, p, r, n in SATELLITES[int(q["satellite"])][3]]}

    def do_tune(self, q):
        if not self.satellite:
            raise Refused("not_supported", "This source can't be tuned")
        frequency = float(q["frequency"])
        if not 900 <= frequency <= 32000 or q["polarity"] not in ("H", "V", "L", "R"):
            raise Refused("bad_request", "The frequency is out of range")
        if q.get("standard", "") not in ("", "DVB-S", "DVB-S2"):
            raise Refused("bad_request", "There is no such standard")
        self.stop_recording_if(q)
        self.tuning = {"frequency": int(frequency) if frequency == int(frequency) else frequency, "polarity": q["polarity"], "symbol_rate": int(q["symbol_rate"]),
                       "input": int(q.get("input", self.tuning["input"]))}
        self.override = {}
        self.tune_changed()

    def do_restart(self, q):
        self.stop_recording_if(q)
        self.tune_changed()

    def stop_recording_if(self, q):
        if self.recording and not q.get("force"):
            raise Refused("recording", "A recording is running")
        self.recording = None

    def do_record(self, q):
        if self.recording:
            raise Refused("recording", "A recording is running already")
        names = {p["program"]: p for p in self.programs()}
        kind = q["kind"]
        if kind == "program":
            if int(q["program"]) not in names:
                raise Refused("bad_request", "There is no such program")
            p = names[int(q["program"])]
            name, rate = p["name"], sum(x["rate"] for x in p["pids"])
        elif kind == "all":
            name, rate = "Everything", 59_400_000
        elif kind == "pids" and q.get("pids"):
            name, rate = "PIDs " + " ".join(str(int(x)) for x in q["pids"]), 5_000_000
        else:
            raise Refused("bad_request", "Nothing to record")
        minutes = q.get("minutes")
        file = f"{q.get('name') or name + time.strftime(' %Y-%m-%d %H%M')}.ts"
        if q.get("folder"):
            if q["folder"] not in FOLDERS:
                raise Refused("failed", f"There's no folder {q['folder']} on the PC.")
            file = q["folder"].rstrip("\\") + "\\" + file
        self.recording = {"kind": kind, "program": int(q.get("program", 0)), "name": name, "file": file, "bytes": 0, "start": time.time(),
                          "until": time.time() + 60 * int(minutes) if minutes else 0, "rate": rate}
        return {"file": file}

    def do_record_stop(self, q):
        self.recording = None

    def do_scan(self, q):
        if not self.satellite:
            raise Refused("not_supported", "This source can't scan")
        self.stop_recording_if(q)
        low, high = float(q.get("from", self.scan["from"])), float(q.get("to", self.scan["to"]))
        polarity = q.get("polarity", self.scan["polarity"])
        if not low < high or polarity not in ("H", "V", "both"):
            raise Refused("bad_request", "The range is empty")
        planned = []
        for (frequency, pol), (rate, snr, type_, programs) in sorted(MULTIPLEXES.items()):
            if low <= frequency <= high and polarity in (pol, "both"):
                services = [{"program": p["program"], "name": p["name"], "provider": p["provider"], "kind": "radio" if p["service_type"] == 2 else "tv", "scrambled": p["scrambled"],
                             "pids": [{k: x[k] for k in ("pid", "name", "kind", "language")} for x in p["pids"]]} for p in programs]
                planned.append({"index": len(planned), "frequency": frequency - 0.3, "polarity": pol, "symbol_rate": rate, "type": "", "state": "found", "lock": False,
                                "later": {"type": type_, "lock": True, "rf": -21.0, "snr": snr, "margin": round(snr - MIN_SNR, 1), "rate": rate * 1900, "network": "DVB", "tsid": 1 + len(planned),
                                          "services": services}})
        planned.append({"index": len(planned), "frequency": round(high - 7.4, 1), "polarity": "V", "symbol_rate": 1200, "type": "", "state": "found", "lock": False, "later": {"snr": 4.2, "rf": -33.5}})
        self.scan = {"active": True, "phase": "search", "percent": 0, "message": "", "from": low, "to": high, "polarity": polarity, "version": self.scan["version"] + 1, "items": [],
                     "planned": planned, "elapsed": 0}

    def do_scan_stop(self, q):
        # The real one answers at once and ends when the tuner lets it
        if self.scan["active"]:
            threading.Timer(0.3, self.end_scan).start()

    def end_scan(self):
        if self.scan["active"]:
            for item in self.scan["items"]:
                if item["state"] == "checking":
                    item["state"] = "found"
            self.scan.update(active=False, phase="stopped", message="", version=self.scan["version"] + 1)
            self.host.send_event(self.number, {"event": "scan", "scan": self.scan_header()})

    def do_scan_results(self, q):
        return {"scan": dict(self.scan_header(), items=[{k: v for k, v in i.items() if k != "later"} for i in self.scan["items"]])}

    def do_scan_tune(self, q):
        self.stop_recording_if(q)
        item = self.scan["items"][int(q["index"])]
        self.end_scan()
        self.tuning = {"frequency": round(item["frequency"]), "polarity": item["polarity"], "symbol_rate": item["symbol_rate"], "input": self.tuning["input"]}
        self.tune_changed()
        if q.get("program"):
            self.program, self.pid = int(q["program"]), int(q.get("pid", 0))

    def do_positioner_info(self, q):
        result = {"max_position": 255, "latitude": 40.0, "longitude": -100.0}
        if self.last_position:
            result["last"] = self.last_position
        return result

    def do_positioner_goto(self, q):
        position = int(q["position"])
        if not 0 <= position <= 255:
            raise Refused("bad_request", "0 to 255")
        self.target = self.positions.get(position, 100.0)
        self.last_position = {"kind": "position", "position": position}

    def do_positioner_usals(self, q):
        orbital = float(q["orbital"]) * (1 if q["west"] else -1)
        if abs(orbital - 100.0) > 75:
            raise Refused("below_horizon", "This satellite is below the horizon")
        self.target = orbital
        self.last_position = {"kind": "usals", "orbital": q["orbital"], "west": q["west"]}
        return {"angle": round((orbital - 100.0) * -1.1, 1)}

    def do_positioner_step(self, q):
        steps = int(q["steps"])
        if not 1 <= steps <= 20 or q["direction"] not in ("east", "west"):
            raise Refused("bad_request", "1 to 20 steps")
        self.dish += 0.1 * steps * (1 if q["direction"] == "west" else -1)

    def do_positioner_hold(self, q):
        if q["direction"] not in ("east", "west"):
            raise Refused("bad_request", "east or west")
        now = time.time()
        first = self.moving[2] if self.moving and self.moving[0] == q["direction"] else now
        self.target = None
        self.moving = (q["direction"], now, first)

    def do_positioner_stop(self, q):    # "own" makes no difference with one device
        self.moving = self.target = None

    def do_positioner_store(self, q):
        if not q.get("confirm"):
            raise Refused("bad_request", "Not confirmed")
        self.positions[int(q["position"])] = self.dish

    def do_positioner_limit(self, q):
        if not q.get("confirm") or q["limit"] not in ("east", "west", "off"):
            raise Refused("bad_request", "Not confirmed")


# ---------------------------------------------------------------- the live stream

class Encoder:
    """mpv with a test picture; gives an MPEG transport stream in real time."""

    def __init__(self, path, quality, number, name, audio):
        width, height, kbits = QUALITIES[quality]
        font = next((f for f in ("C\\:/Windows/Fonts/arialbd.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf") if os.path.exists(f.replace("\\", ""))), None)
        text = "".join(c for c in name if c.isalnum() or c in " -.") or "Program"
        tone = 300 + 60 * (number % 10) + (audio % 5) * 25
        sound = f"sine=frequency={tone}:beep_factor=4:sample_rate=48000,volume=0.1,arealtime[out1]"
        if width:
            pattern = ["smptehdbars", "testsrc2", "smptebars"][number % 3]
            draw = f",drawtext=fontfile='{font}':text='{text}  %{{localtime\\:%H\\\\\\:%M\\\\\\:%S}}':x=(w-tw)/2:y=h*0.42:fontsize=h/11:fontcolor=white:box=1:boxcolor=black@0.7:boxborderw=12" if font else ""
            source = f"{pattern}=size={width}x{height}:rate=25{draw},realtime,format=yuv420p[out0];{sound}"
        else:
            source = f"{sound}"
        self.command = [path, "--no-config", "--no-terminal", "--load-scripts=no", "--ytdl=no", "--sid=no", "--hwdec=no", f"av://lavfi:{source}"]
        if width:
            self.command += ["--ovc=libx264", f"--ovcopts=preset=veryfast,tune=zerolatency,threads=2,b={kbits}k,maxrate={kbits}k,bufsize={kbits // 2}k,g=50,x264opts=force-cfr=0"]
        else:
            self.command[-1] = f"av://lavfi:{sound}".replace("[out1]", "[out0]")
            self.command += ["--vid=no"]
        self.command += ["--oac=aac", "--oacopts=b=128k", "--audio-channels=stereo", "--audio-samplerate=48000", "--of=mpegts", "--ofopts=pes_payload_size=0,flush_packets=1", "--o=-"]
        flags = getattr(subprocess, "BELOW_NORMAL_PRIORITY_CLASS", 0) | getattr(subprocess, "CREATE_NO_WINDOW", 0)
        self.process = subprocess.Popen(self.command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, creationflags=flags)

    def read(self):
        return self.process.stdout.read1(MAX_DATA)

    def stop(self):
        self.process.kill()
        self.process.wait()
        self.process.stdout.close()


class FakeEncoder:
    """Without mpv: tables and empty packets with a counter, enough for everything but a real player."""

    def __init__(self, kbits):
        self.running, self.count, self.kbits = True, 0, kbits

    def read(self):
        time.sleep(0.1)
        if not self.running:
            return b""
        packets = bytearray()
        for i in range(max(2, self.kbits * 100 // 8 // 188)):
            head = b"\x47\x40\x00\x10" if i == 0 else b"\x47\x01\x00\x10"
            packets += (head + struct.pack(">I", self.count)).ljust(188, b"\xff")
            self.count += 1
        return bytes(packets)

    def stop(self):
        self.running = False


class Stream(threading.Thread):
    """Sends one live stream. When the app reads too slowly the oldest data is left out up to the next tables."""

    MAX_WAITING = 3_000_000

    def __init__(self, connection, instance, quality, audio):
        super().__init__(daemon=True)
        self.connection, self.instance, self.quality, self.audio = connection, instance, quality, audio
        self.changed = threading.Event()
        self.queue, self.waiting = collections.deque(), 0
        self.ready = threading.Condition()

    def set(self, quality, audio):
        self.quality, self.audio = quality, audio
        self.changed.set()

    def choose(self):
        programs = {p["program"]: p for p in self.instance.programs()}
        if self.instance.program in programs:
            return programs[self.instance.program]
        return next((p for p in programs.values() if not p["scrambled"]), None)

    def run(self):
        threading.Thread(target=self.send_loop, daemon=True).start()
        c = self.connection
        waiting = None
        while c.alive and self.instance.number in c.host.instances:
            chosen = self.choose()
            if chosen is None or chosen["scrambled"]:
                text = "No signal" if chosen is None else "This program is scrambled"
                if waiting != text:
                    c.send({"event": "stream", "state": "waiting", "message": text})
                waiting = text
                time.sleep(0.3)
                continue
            waiting = None
            self.encode(chosen)

    def encode(self, chosen):
        c = self.connection
        self.changed.clear()
        version, quality = self.instance.stream_version, self.quality
        tracks = [{"pid": p["pid"], "name": p["name"], "language": p["language"]} for p in chosen["pids"] if p["kind"] == "audio"]
        audio = self.audio if self.audio in [t["pid"] for t in tracks] else tracks[0]["pid"] if tracks else 0
        encoder = Encoder(c.host.mpv, quality, chosen["program"], chosen["name"], audio) if c.host.mpv else FakeEncoder(QUALITIES[quality][2])
        width, height, _ = QUALITIES[quality]
        self.put({"event": "stream", "state": "start", "program": chosen["program"], "name": chosen["name"], "width": width, "height": height, **({"aspect": 1.7778} if width else {})})
        self.put({"event": "stream", "state": "audio", "audio": audio, "tracks": tracks})
        done = threading.Event()

        def watch():
            while not done.wait(0.2):
                if self.changed.is_set() or not c.alive or self.instance.stream_version != version or not self.instance.level()[1] or self.instance.number not in c.host.instances:
                    encoder.stop()
                    return

        watcher = threading.Thread(target=watch, daemon=True)
        watcher.start()
        rest = b""
        try:
            while True:
                data = encoder.read()
                if not data:
                    break
                data = rest + data
                whole = len(data) // 188 * 188
                rest = data[whole:]
                if whole:
                    self.put(data[:whole])
        except (OSError, ValueError):
            pass  # stopped by the watcher
        done.set()
        watcher.join()
        encoder.stop()

    def put(self, item):
        with self.ready:
            self.queue.append(item)
            if isinstance(item, bytes):
                self.waiting += len(item)
                if self.waiting > self.MAX_WAITING:
                    self.queue = collections.deque(x for x in self.queue if not isinstance(x, bytes))
                    self.waiting = 0
                    self.queue.append(None)
            self.ready.notify()

    def send_loop(self):
        skipping = False
        while self.connection.alive:
            with self.ready:
                if not self.queue:
                    self.ready.wait(1)
                    continue
                item = self.queue.popleft()
                if isinstance(item, bytes):
                    self.waiting -= len(item)
            if item is None:
                skipping = True
            elif isinstance(item, bytes):
                if skipping:
                    start = next((i for i in range(0, len(item), 188) if item[i + 1] & 0x5F == 0x40 and item[i + 2] == 0), None)
                    if start is None:
                        continue
                    item, skipping = item[start:], False
                self.connection.send_data(item)
            else:
                skipping = False
                self.connection.send(item)


# ---------------------------------------------------------------- one connection of the app

class Connection(threading.Thread):
    def __init__(self, host, sock, address):
        super().__init__(daemon=True)
        self.host, self.sock, self.address = host, sock, address
        self.alive = True
        self.lock = threading.Lock()
        self.logged_in = False
        self.may_move = True
        self.nonce = secrets.token_bytes(32)
        self.attached = 0
        self.stream = None
        self.last_frame = time.time()

    def run(self):
        try:
            self.sock.settimeout(LOGIN_TIME)
            self.sock = self.host.context.wrap_socket(self.sock, server_side=True)
            while self.alive:
                self.sock.settimeout(SILENCE_LIMIT if self.logged_in else LOGIN_TIME)
                self.handle(self.read_frame())
        except (OSError, ValueError, EOFError) as e:
            self.host.say(f"{self.address[0]}: connection ended ({e.__class__.__name__}: {e})")
        finally:
            self.close()

    def read(self, n):
        data = b""
        while len(data) < n:
            part = self.sock.recv(n - len(data))
            if not part:
                raise EOFError("closed")
            data += part
        return data

    def read_frame(self):
        length, kind = struct.unpack("<IB", self.read(5))
        if kind != 0x4A or length > (MAX_FROM_APP if self.logged_in else MAX_BEFORE_LOGIN):
            raise ValueError("bad frame")
        return json.loads(self.read(length).decode("utf-8"))

    def send(self, message):
        self.send_frame(b"J", json.dumps(message, ensure_ascii=False).encode("utf-8"))

    def send_data(self, data):
        for i in range(0, len(data), MAX_DATA):
            self.send_frame(b"D", data[i:i + MAX_DATA])

    def send_frame(self, kind, data):
        if time.time() < self.host.silent_until:
            return
        try:
            with self.lock:
                self.sock.sendall(struct.pack("<I", len(data)) + kind + data)
        except OSError:
            self.close()

    def close(self):
        self.alive = False
        try:
            self.sock.close()
        except OSError:
            pass
        self.host.connections.discard(self)

    def handle(self, q):
        name = q.get("cmd", "")
        number = q.get("id")
        self.host.note({k: v for k, v in q.items() if k not in ("token", "proof", "nonce")})
        delay = self.host.delays.get(name, 0)
        slow = name in ("start", "close")
        if delay or slow:
            threading.Thread(target=self.answer, args=(name, number, q, delay), daemon=True).start()
        else:
            self.answer(name, number, q, 0)

    def answer(self, name, number, q, delay):
        time.sleep(delay)
        try:
            failure = self.host.take_failure(name)
            if failure:
                if name == "attach":
                    self.attached = 0
                raise Refused(failure["error"], failure.get("message", ""), **failure.get("more", {}))
            if not self.logged_in and name not in ("hello", "pair", "auth"):
                raise ValueError("not logged in")
            result = self.command(name, q) or {}
            self.send(dict({"id": number, "ok": True}, **result))
        except Refused as e:
            self.send(dict({"id": number, "ok": False, "error": e.code, "message": e.message}, **e.more))
        except (KeyError, TypeError, IndexError) as e:
            self.send({"id": number, "ok": False, "error": "bad_request", "message": f"{e.__class__.__name__} {e}"})

    def command(self, name, q):
        handler = getattr(self, "do_" + name, None)
        if handler:
            return handler(q)
        instance = self.host.instances.get(self.attached)
        if instance is None:
            raise Refused("not_attached", "No TSReader is chosen")
        if name.startswith("positioner_") and name != "positioner_stop" and not self.may_move or name.startswith("arc_") and name not in ("arc_info", "arc_results", "arc_picture", "arc_ignored", "arc_stop") and not self.may_move:
            raise Refused("not_allowed", "This device may not move the dish")
        return instance.command(name, q)

    # Before the login

    def do_hello(self, q):
        if q.get("protocol") != 1:
            raise Refused("protocol", "Another version of the protocol", protocol=1)
        return {"protocol": 1, "nonce": base64.b64encode(self.nonce).decode(), "pairing": self.host.code_valid()}

    def do_pair(self, q):
        if not self.host.code_valid():
            raise Refused("pairing_off", "The PC doesn't show a code")
        rest = b"\x00" + self.host.fingerprint + self.nonce + base64.b64decode(q["nonce"])
        key = self.host.code.encode()
        if not hmac.compare_digest(hmac.digest(key, b"TSReaderRemote pair client v1" + rest, "sha256"), base64.b64decode(q["proof"])):
            self.host.wrong_code()
            raise Refused("wrong_code", "The code is wrong")
        token, device = secrets.token_bytes(32), secrets.token_hex(16)
        self.host.add_device(device, token, str(q.get("device", ""))[:64])
        self.logged_in = True
        self.may_move = self.host.positioner
        proof = hmac.digest(key, b"TSReaderRemote pair server v1" + rest, "sha256")
        if self.host.false_proof:
            proof = secrets.token_bytes(32)
        return {"proof": base64.b64encode(proof).decode(), "device_id": device, "token": base64.b64encode(token).decode(), "name": self.host.name, "addresses": self.host.addresses}

    def do_auth(self, q):
        known = self.host.devices.get(q["device_id"])
        if known is None or not hmac.compare_digest(known["token"], hashlib.sha256(base64.b64decode(q["token"])).hexdigest()):
            raise Refused("auth", "This device is not paired")
        self.logged_in = True
        self.may_move = self.host.positioner
        return {"name": self.host.name, "version": "2.9.1", "addresses": self.host.addresses, "positioner": self.may_move}

    # What the host answers

    def do_ping(self, q):
        return {}

    def do_profiles(self, q):
        running = {i.name: i.number for i in self.host.instances.values()}
        result = []
        for name, title, module, source, index, _, _ in PROFILES:
            p = {"name": name, "title": title, "module": module, "source": source, "index": index, "running": name in running}
            if name in running:
                p["instance"] = running[name]
            result.append(p)
        return {"profiles": result}

    def do_instances(self, q):
        return {"instances": self.host.instance_list()}

    def do_start(self, q):
        return {"instance": self.host.start_instance(q["profile"], q.get("close", []), q.get("force", False))}

    def do_close(self, q):
        self.host.close_instance(int(q["instance"]), q.get("force", False))

    def do_attach(self, q):
        number = int(q["instance"])
        if number == 0:
            self.attached = 0
            return {}
        self.attached = 0       # the real one lets go of the TSReader before, whatever happens then
        if number not in self.host.instances:
            raise Refused("not_running", "This TSReader isn't running")
        self.attached = number
        return {"status": self.host.instances[number].status()}

    # The live stream

    def do_stream(self, q):
        instance = self.host.instances.get(int(q["instance"]))
        if instance is None:
            raise Refused("not_running", "This TSReader isn't running")
        if q.get("quality", "720p") not in QUALITIES:
            raise Refused("bad_request", "Unknown quality")
        if self.host.stream_count(instance.number) >= 2:
            raise Refused("too_many", "There are two streams already")
        self.stream = Stream(self, instance, q.get("quality", "720p"), int(q.get("audio", 0)))
        threading.Timer(0.05, self.stream.start).start()
        return {}

    def do_stream_set(self, q):
        if self.stream is None:
            raise Refused("bad_request", "No stream")
        self.stream.set(q.get("quality", self.stream.quality), int(q.get("audio", self.stream.audio)))


# ---------------------------------------------------------------- the host

class Host:
    def __init__(self, options):
        self.name, self.quiet, self.positioner = options.name, options.quiet, not options.no_positioner
        self.folder = options.state or os.path.join(tempfile.gettempdir(), "tsremote-mock")
        os.makedirs(self.folder, exist_ok=True)
        self.context, self.fingerprint = self.load_certificate()
        self.devices_file = os.path.join(self.folder, "devices.json")
        self.devices = {}
        if os.path.exists(self.devices_file):
            with open(self.devices_file, encoding="utf-8") as f:
                self.devices = json.load(f)
        self.mpv = None if options.mpv == "off" else options.mpv or find_mpv()
        self.fixed_code = options.code
        self.wrong, self.code, self.code_time = 0, "", 0
        self.failures, self.delays = [], {}
        self.false_proof = False
        self.double = False
        self.silent_until = 0
        self.log = collections.deque(maxlen=2000)
        self.connections = set()
        self.instances = {}
        self.next_number = 4000
        self.guard = threading.RLock()
        self.bind, self.port = options.bind, options.port
        self.listener = None
        self.listen()
        self.addresses = [a for a in (options.advertise or f"127.0.0.1:{self.port}").split(",") if a]
        self.new_code()
        for name in options.running:
            self.start_instance(name, [], False, fast=True)

    def say(self, text):
        if not self.quiet:
            print(time.strftime("%H:%M:%S"), text, flush=True)

    def note(self, entry):
        self.log.append(dict(entry, time=round(time.time(), 3)))
        if entry.get("cmd") not in ("ping", "status", "programs", "thumbnail", "hello", "auth", "scan_results", "arc_results", "arc_picture"):
            self.say(json.dumps(entry, ensure_ascii=False))

    def load_certificate(self):
        certificate, key = os.path.join(self.folder, "certificate.pem"), os.path.join(self.folder, "key.pem")
        if not (os.path.exists(certificate) and os.path.exists(key)):
            openssl = shutil.which("openssl") or next((p for p in (r"C:\Program Files\Git\usr\bin\openssl.exe", r"C:\Program Files\Git\mingw64\bin\openssl.exe") if os.path.exists(p)), None)
            if openssl is None:
                sys.exit("openssl was not found")
            subprocess.run([openssl, "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-days", "3650", "-subj", "/CN=TSReader Remote mock",
                            "-keyout", key, "-out", certificate], check=True, capture_output=True, env=dict(os.environ, MSYS_NO_PATHCONV="1", MSYS2_ARG_CONV_EXCL="*"))
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.minimum_version = ssl.TLSVersion.TLSv1_2
        context.load_cert_chain(certificate, key)
        with open(certificate, encoding="ascii") as f:
            der = ssl.PEM_cert_to_DER_cert(f.read())
        return context, hashlib.sha256(der).digest()

    # Pairing

    def new_code(self):
        self.code = self.fixed_code or "".join(secrets.choice(CODE_LETTERS) for _ in range(12))
        self.code_time, self.wrong = time.time(), 0
        shown = "-".join(self.code[i:i + 4] for i in range(0, 12, 4))
        self.say(f"Code {shown}\n{self.link()}")

    def link(self):
        fingerprint = base64.urlsafe_b64encode(self.fingerprint).decode().rstrip("=")
        return f"tsreader://pair?v=1&c={self.code}&f={fingerprint}&p={self.port}&a={','.join(self.addresses)}&n={urllib.parse.quote(self.name)}"

    def code_valid(self):
        return bool(self.code) and time.time() - self.code_time < CODE_LIFETIME and self.wrong < 5

    def wrong_code(self):
        self.wrong += 1

    def add_device(self, device, token, name):
        self.devices[device] = {"token": hashlib.sha256(token).hexdigest(), "name": name}
        if not self.fixed_code:
            self.code = ""
        self.save_devices()

    def save_devices(self):
        with open(self.devices_file, "w", encoding="utf-8") as f:
            json.dump(self.devices, f)

    # The instances

    def instance_list(self):
        return [{"instance": i.number, "profile": i.name, "title": i.title, "state": "running", "recording": i.recording is not None} for i in self.instances.values()]

    def start_instance(self, name, close, force, fast=False):
        profile = next((p for p in PROFILES if p[0] == name), None)
        if profile is None:
            raise Refused("bad_request", "There is no such profile")
        with self.guard:
            running = next((i for i in self.instances.values() if i.name == name), None)
            if running:
                return running.number
            holders = [i for i in self.instances.values() if i.profile[2] == profile[2] and i.index == profile[4]]
            left = [i.number for i in holders if i.number not in close]
            if left:
                raise Refused("tuner_in_use", "The tuner is in use", instances=left)
            if not force and any(i.recording for i in self.instances.values() if i.number in close):
                raise Refused("recording", "A recording is running")
            for number in close:
                self.close_instance(number, True)
            if not fast:
                time.sleep(1.5)
            self.next_number += random.randrange(4, 40, 4)
            instance = Instance(self, self.next_number, profile)
            self.instances[instance.number] = instance
        self.instances_changed()
        return instance.number

    def close_instance(self, number, force):
        instance = self.instances.get(number)
        if instance is None:
            raise Refused("not_running", "This TSReader isn't running")
        if instance.recording and not force:
            raise Refused("recording", "A recording is running")
        del self.instances[number]
        for c in list(self.connections):
            if c.attached == number:
                c.attached = 0
                c.send({"event": "detached", "instance": number})
        self.instances_changed()

    def instances_changed(self):
        for c in list(self.connections):
            if c.logged_in and c.stream is None:
                c.send({"event": "instances", "instances": self.instance_list()})

    def send_event(self, number, event):
        for c in list(self.connections):
            if c.attached == number:
                c.send(event)

    def stream_count(self, number):
        return sum(1 for c in self.connections if c.stream and c.alive and c.stream.instance.number == number)

    # Errors on demand

    def take_failure(self, name):
        for failure in self.failures:
            if failure["cmd"] == name:
                failure["count"] = failure.get("count", 1) - 1
                if failure["count"] <= 0:
                    self.failures.remove(failure)
                return failure
        return None

    # Running

    def listen(self):
        listener = socket.create_server((self.bind, self.port), backlog=16)
        self.port = listener.getsockname()[1]
        self.listener = listener

        def accept():
            while True:
                try:
                    sock, address = listener.accept()
                except OSError:
                    return
                sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                connection = Connection(self, sock, address)
                self.connections.add(connection)
                connection.start()

        threading.Thread(target=accept, daemon=True).start()

    def stop_listening(self):
        self.listener.close()
        self.drop()

    def drop(self):
        for c in list(self.connections):
            c.close()

    def run(self):
        last = time.time()
        next_status = last
        while True:
            time.sleep(0.1)
            now = time.time()
            for instance in list(self.instances.values()):
                instance.tick(now - last)
            last = now
            if now < next_status:
                continue
            next_status = now + 1
            states = {n: {"event": "status", "status": i.status()} for n, i in list(self.instances.items())}
            for c in list(self.connections):
                if not c.logged_in:
                    continue
                if c.attached in states:
                    c.send(states[c.attached])
                elif int(now) % 4 == 0:
                    c.send({"event": "ping"})


class Control(threading.Thread):
    """Lines of JSON on a local port, one answer per line. {"op": ...} is one of:

    state, code, new_code          what is going on; the pairing code and link; a new code
    log, clear_log                 the commands that came in, with their times
    fail                           "cmd", "error", "message", "count", "more": the next commands of this name are refused
    delay                          "cmd", "seconds": this command is answered late
    drop, listen                   ends all connections; "on": false also refuses new ones
    silence                        "seconds": nothing is sent for a while, the connections stay
    signal                         "snr", "lock" (null: unknown); without both the simulation goes on
    dialog                         "title": a window is open on the PC, "" closes it
    close, start                   an instance ("instance") or a profile ("profile")
    record_error                   "text": an error of the recording
    forget, positioner             removes all devices; "on": whether devices may move the dish
    false_proof                    "on": the host doesn't know the code when it pairs
    addresses                      "list": the addresses the host believes to have, comma separated
    quit                           ends the mock host
    """

    def __init__(self, host, port):
        super().__init__(daemon=True)
        self.host = host
        self.server = socket.create_server(("127.0.0.1", port))
        self.port = self.server.getsockname()[1]

    def run(self):
        while True:
            sock, _ = self.server.accept()
            threading.Thread(target=self.serve, args=(sock,), daemon=True).start()

    def serve(self, sock):
        with sock, sock.makefile("rw", encoding="utf-8", newline="\n") as f:
            for line in f:
                try:
                    answer = dict({"ok": True}, **(self.do(json.loads(line)) or {}))
                except (Refused, KeyError, ValueError, TypeError, StopIteration) as e:
                    answer = {"ok": False, "error": f"{e.__class__.__name__}: {e}"}
                f.write(json.dumps(answer) + "\n")
                f.flush()

    def do(self, q):
        host, op = self.host, q["op"]
        if op == "state":
            return {"port": host.port, "code": host.code, "link": host.link(), "connections": len(host.connections), "devices": len(host.devices), "instances": host.instance_list(),
                    "streams": sum(host.stream_count(n) for n in host.instances), "dish": {n: round(i.dish, 2) for n, i in host.instances.items()}, "mpv": bool(host.mpv)}
        if op == "code":
            return {"code": host.code, "link": host.link()}
        if op == "new_code":
            host.new_code()
            return {"code": host.code, "link": host.link()}
        if op == "log":
            return {"log": list(host.log)}
        if op == "clear_log":
            host.log.clear()
        elif op == "fail":
            host.failures.append({k: v for k, v in q.items() if k != "op"})
        elif op == "delay":
            host.delays[q["cmd"]] = q["seconds"]
        elif op == "drop":
            host.drop()
        elif op == "listen":
            host.listen() if q["on"] else host.stop_listening()
        elif op == "silence":
            host.silent_until = time.time() + q["seconds"]
        elif op == "signal":
            for i in self.chosen(q):
                i.override = {k: q[k] for k in ("snr", "lock") if k in q}
        elif op == "dialog":
            for i in self.chosen(q):
                i.dialog = q["title"]
        elif op == "record_error":
            for i in self.chosen(q):
                i.last_error = q["text"]
        elif op == "close":
            host.close_instance(q["instance"], True)
        elif op == "start":
            return {"instance": host.start_instance(q["profile"], [], False, fast=True)}
        elif op == "forget":
            host.devices.clear()
            host.save_devices()
        elif op == "positioner":
            host.positioner = q["on"]
            for c in list(host.connections):
                if c.logged_in and c.stream is None and c.may_move != host.positioner:
                    c.may_move = host.positioner
                    c.send({"event": "device", "positioner": host.positioner})
        elif op == "double":
            host.double = q["on"]
        elif op == "false_proof":
            host.false_proof = q["on"]
        elif op == "addresses":
            host.addresses = q["list"].split(",")
        elif op == "quit":
            os._exit(0)
        else:
            raise ValueError("unknown op")
        return None

    def chosen(self, q):
        return [self.host.instances[q["instance"]]] if "instance" in q else list(self.host.instances.values())


def find_mpv():
    here = os.path.dirname(os.path.abspath(__file__))
    source = os.path.dirname(os.path.dirname(here))
    beside = [os.path.join(source, "mpv", "mpv.exe"), os.path.join(os.path.dirname(source), "mpv", "mpv.exe")]
    return next((p for p in beside if os.path.exists(p)), None) or shutil.which("mpv")


def main():
    parser = argparse.ArgumentParser(description="A TSReader Remote host without TSReader, for testing the app.")
    parser.add_argument("--port", type=int, default=PORT, help="0 takes a free one")
    parser.add_argument("--bind", default="127.0.0.1", help="0.0.0.0 lets real phones in the network connect")
    parser.add_argument("--name", default="Mock PC")
    parser.add_argument("--advertise", help="addresses for the QR code and the app, comma separated")
    parser.add_argument("--code", help="always this pairing code, valid any number of times")
    parser.add_argument("--state", help="folder for the certificate and the paired devices")
    parser.add_argument("--mpv", help="path of mpv, or off for a stream without pictures")
    parser.add_argument("--running", action="append", default=[], help="profile that runs from the beginning, may be given several times")
    parser.add_argument("--no-positioner", action="store_true", help="devices may not move the dish")
    parser.add_argument("--control-port", type=int, default=CONTROL_PORT)
    parser.add_argument("--ctl", help="send this line of JSON to a running mock host and show its answer")
    parser.add_argument("--quiet", action="store_true")
    options = parser.parse_args()
    if options.ctl:
        with socket.create_connection(("127.0.0.1", options.control_port), 5) as sock, sock.makefile("rw", encoding="utf-8", newline="\n") as f:
            f.write(options.ctl + "\n")
            f.flush()
            print(json.dumps(json.loads(f.readline()), indent=2))
        return
    host = Host(options)
    control = Control(host, options.control_port)
    control.start()
    print(json.dumps({"ready": True, "port": host.port, "control": control.port}), flush=True)
    try:
        host.run()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
