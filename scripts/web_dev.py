#!/usr/bin/env python3
"""Local development server for the Amidala web UI.

Serves files from web/ and mocks the firmware REST API so you can preview
and iterate on the UI without flashing to hardware.

Usage:
    python3 scripts/web_dev.py          # mock a V1 board
    python3 scripts/web_dev.py --v2     # mock a V2 board
    python3 scripts/web_dev.py --v2lite # mock a V2 Lite board
Then open http://localhost:8080 in your browser.
"""

import copy
import datetime
import glob
import json
import math
import os
import re
import struct
import sys
import time
from http.server import HTTPServer, SimpleHTTPRequestHandler
from urllib.parse import urlparse, parse_qs

_HERE        = os.path.dirname(os.path.abspath(__file__))
_PROJECT_DIR = os.path.dirname(_HERE)
_WEB_DIR     = os.path.join(_PROJECT_DIR, "web")
_PORT        = 8080

# Per-board pin pools -- mirror pin_assignment.h (kAssignablePins,
# kAssignablePinLabels, kAssignablePinRoles) and params.h's defaultPinRoles()
# (RoboClaw dome build), and board.h's *_SERIAL_LABEL and _TAG / version.h's BOARD_REV.
_ANY = ["dout", "analog", "ppm", "servo", "hall"]
_SERVO_HDR = ["dout", "ppm", "servo"]
_BOARDS = {
    "v1": {
        "assignablePins": [1, 2, 3, 4, 5, 6, 39, 40, 41, 42, 47],
        "pinLabels": ["Analog A1", "Analog A2", "Servo 1", "Servo 2", "Servo 3", "Servo 4",
                      "Digital D1", "Digital D2", "Digital D3", "Digital D4", "PPMIN"],
        "pinAllowedRoles": [_ANY] * 6 + [[r for r in _ANY if r != "analog"]] * 5,
        "pinRoles": ["analog", "analog", "servo", "servo", "servo", "servo",
                     "dout", "hall", "dout", "dout", "ppm"],
        "mainSerialLabel": "Serial 0",
        "mainSerialTag": "S0",
        "serialLabels": ["Serial 1", "Serial 2"],
        "serialTags": ["S1", "S2"],
        "board": "V1",
        "board_rev": "1.2",
    },
    "v2": {
        "assignablePins": [2, 1, 7, 15, 6, 5, 4, 14],
        "pinLabels": ["Servo 1", "Servo 2", "Servo 3", "Servo 4",
                      "GP 1", "GP 2", "GP 3 / PPM", "Hall"],
        "pinAllowedRoles": [_SERVO_HDR] * 4 + [_ANY] * 3 + [["dout", "hall"]],
        "pinRoles": ["servo", "servo", "servo", "servo", "dout", "dout", "ppm", "hall"],
        "mainSerialLabel": "Serial 1",
        "mainSerialTag": "S1",
        "serialLabels": ["Serial 2", "Serial 3"],
        "serialTags": ["S2", "S3"],
        "board": "V2",
        "board_rev": "2.0",
    },
    "v2lite": {
        "assignablePins": [2, 1, 7, 15, 14],
        "pinLabels": ["Servo 1", "Servo 2", "Servo 3", "Servo 4", "Hall"],
        "pinAllowedRoles": [_SERVO_HDR] * 4 + [["dout", "hall"]],
        "pinRoles": ["servo", "servo", "servo", "servo", "hall"],
        "mainSerialLabel": "Serial 1",
        "mainSerialTag": "S1",
        "serialLabels": ["Serial 2", "Serial 3"],
        "serialTags": ["S2", "S3"],
        "board": "V2 Lite",
        "board_rev": "2.0",
    },
}
_BOARD = _BOARDS["v2lite" if "--v2lite" in sys.argv[1:]
                 else "v2" if "--v2" in sys.argv[1:] else "v1"]

# Hex-string config keys ("4A", "00000000") that must never be coerced to int
# by the generic /api/config save fallback below -- an all-digit hex value
# like "00" or "42" would otherwise parse as a base-10 int and come back from
# a later GET /api/config without its leading zero / hex meaning intact.
_HEX_KEYS = {"xbr", "xbl", "wcboct2", "wcboct3"}


# ---------------------------------------------------------------------------
# Gives every serial string without an ID (0) the next free one, like the
# firmware does after loading config.txt.
def _assign_sstr_ids(sstrs):
    nxt = max([e.get("id", 0) for e in sstrs] + [0]) + 1
    for e in sstrs:
        if not e.get("id"):
            e["id"] = nxt
            nxt += 1


def _parse_rc_aux(val):
    parts = [p.strip() for p in val.split(",")]
    if not 1 <= len(parts) <= 5:
        return None
    try:
        nums = [int(p) for p in parts]
    except ValueError:
        return None
    while len(nums) < 5:
        nums.append(0)
    m, sw, inv, t1, t2 = nums
    if not (0 <= m <= 3 and 0 <= sw <= 8 and inv in (0, 1)):
        return None
    if (t1 != 0 and not (50 <= t1 <= 950)) or (t2 != 0 and not (50 <= t2 <= 950)):
        return None
    if m == 3:
        lo = t1 if t1 else 333
        hi = t2 if t2 else 667
        if hi < lo + 80:
            return None
    return {"m": m, "sw": sw, "inv": inv, "t1": t1, "t2": t2}


# Mock config parser (test/fixtures/dev_config.txt)
# Mirrors the firmware's processConfig() so the dev server shows real data.
# ---------------------------------------------------------------------------

def _sound_action(text):
    """A Play a Sound action (include/button_sound.h) from what follows "17,":
    "0,<serialid>,<name>" or "<1|2>,<wav>[,<serialid>]". None if it's not one."""
    p = text.split(",", 2)
    try:
        src = int(p[0])
        if src == 0 and len(p) == 3 and p[2].strip():
            return {"t": 17, "x": 0, "y": 0, "r": p[2].strip()}
        if src in (1, 2) and len(p) >= 2 and 0 <= int(p[1]) <= 9999:
            return {"t": 17, "x": src, "y": int(p[1])}
    except ValueError:
        pass
    return None


def _capi_action(text):
    """A Board Command action (include/button_capi.h) from what follows "18,":
    "<serialid>,<board>,<cmd>". None if it's not one."""
    p = text.split(",", 2)
    try:
        int(p[0])
        if len(p) == 3 and p[1].strip() and p[2].strip():
            return {"t": 18, "x": 0, "b": p[1].strip(), "c": p[2].strip()}
    except ValueError:
        pass
    return None


def _seq_action(text):
    """A Run Sequence action (include/button_sequence.h) from what follows "19,":
    "<serialid>,<name>". None if it's not valid."""
    p = text.split(",", 1)
    try:
        int(p[0])
        if len(p) == 2 and p[1].strip():
            return {"t": 19, "x": 0, "n": p[1].strip()}
    except ValueError:
        pass
    return None


def _servo_toggle_action(text):
    """Parse "<serialid>,<target>" for kServoToggle (21)."""
    idx = text.find(",")
    if idx < 0:
        return None
    try:
        int(text[:idx])
    except ValueError:
        return None
    tg = text[idx + 1:].strip()
    if len(tg) < 3 or tg[1] != ":" or tg[0] not in ("g", "c", "a", "m"):
        return None
    if tg[0] == "g":
        name = tg[2:]
        if not name or len(name) > 28 or any(c < " " or c > "~" or c in '|,"\\' for c in name):
            return None
    elif tg[0] == "c":
        if not _valid_capi_servo(tg[2:]):
            return None
    elif tg[0] == "a":
        if not tg[2:].isdigit() or int(tg[2:]) > 254:
            return None
    elif tg[0] == "m":
        if not tg[2:].isdigit() or not (1 <= int(tg[2:]) <= 65535):
            return None
    return {"t": 21, "x": 0, "tg": tg}


def _seq_toggle_action(text):
    """Parse "<serialid>,<open>|<close>" for kSeqToggle (22)."""
    idx = text.find(",")
    if idx < 0:
        return None
    try:
        int(text[:idx])
    except ValueError:
        return None
    rest = text[idx + 1:].strip()
    if "|" not in rest:
        return None
    o, cl = [x.strip() for x in rest.split("|", 1)]
    if not o or not cl or len(o) >= 36 or len(cl) >= 36 or "|" in cl:
        return None
    return {"t": 22, "x": 0, "o": o, "cl": cl}


def _axis_action(text):
    """Parse "<serialid>,<BOARD>:<idx|*>:<op>[:<val>[:<speed>]]" for kAxisCmd (23)."""
    idx = text.find(",")
    if idx < 0:
        return None
    try:
        int(text[:idx])
    except ValueError:
        return None
    spec = text[idx + 1:].strip()
    parts = spec.split(":")
    if len(parts) < 3 or len(spec) >= 40 or not parts[0]:
        return None
    if parts[2] not in ("toggle", "move", "rel", "vel", "home", "stop"):
        return None
    return {"t": 23, "x": 0, "ax": spec}


def _light_action(text):
    """Parse "<serialid>,<BOARD>:<idx|*>:<op>[:<val>]" for kLightCmd (24)."""
    idx = text.find(",")
    if idx < 0:
        return None
    try:
        int(text[:idx])
    except ValueError:
        return None
    spec = text[idx + 1:].strip()
    parts = spec.split(":")
    if len(parts) < 3 or len(spec) >= 40 or not parts[0]:
        return None
    if parts[2] not in ("toggle", "power", "bright", "color", "mode"):
        return None
    return {"t": 24, "x": 0, "lt": spec}


def _web_action(value):
    """A button or gesture action from the web API's value ("type[,arg1[,arg2]]")."""
    if value.startswith("17,"):
        return _sound_action(value[3:])
    if value.startswith("18,"):
        return _capi_action(value[3:])
    if value.startswith("19,"):
        return _seq_action(value[3:])
    if value.startswith("21,"):
        return _servo_toggle_action(value[3:])
    if value.startswith("22,"):
        return _seq_toggle_action(value[3:])
    if value.startswith("23,"):
        return _axis_action(value[3:])
    if value.startswith("24,"):
        return _light_action(value[3:])
    nums = [int(x) for x in value.split(",") if x] if value and value != "0" else [0]
    t = nums[0] if nums else 0
    act = {"t": t}
    if t == 5 and len(nums) > 1:    act["x"] = nums[1]
    if t == 7 and len(nums) > 2:    act["x"] = nums[1]; act["y"] = nums[2]
    if t == 9 and len(nums) > 1:    act["x"] = nums[1]
    if t == 10 and len(nums) > 2:   act["x"] = nums[1]; act["y"] = nums[2]  # kVolumeStep
    if t == 11 and len(nums) > 1:   act["x"] = nums[1]  # kThrottleStep
    if t == 16:                     act["x"] = nums[1] if len(nums) > 1 else 0  # kDriveMode
    return act


def _parse_action(parts, offset=0):
    """Parse Action[,Arg1[,Arg2]] from a list of string parts starting at offset."""
    if offset < len(parts) and parts[offset] == "17":
        return _sound_action(",".join(parts[offset + 1:])) or {"t": 0}
    if offset < len(parts) and parts[offset] == "18":
        return _capi_action(",".join(parts[offset + 1:])) or {"t": 0}
    if offset < len(parts) and parts[offset] == "19":
        return _seq_action(",".join(parts[offset + 1:])) or {"t": 0}
    if offset < len(parts) and parts[offset] == "21":
        return _servo_toggle_action(",".join(parts[offset + 1:])) or {"t": 0}
    if offset < len(parts) and parts[offset] == "22":
        return _seq_toggle_action(",".join(parts[offset + 1:])) or {"t": 0}
    t = int(parts[offset]) if offset < len(parts) else 0
    x = int(parts[offset + 1]) if offset + 1 < len(parts) else 0
    y = int(parts[offset + 2]) if offset + 2 < len(parts) else 0
    act = {"t": t}
    if x: act["x"] = x
    if y: act["y"] = y
    return act


def _unused_binding():
    return {"u": 0, "s": 0, "src": 0, "t": 0, "a": 0, "min": 0, "max": 100, "inv": 0, "p": "", "ap": ""}


def _valid_group_target(s):
    return not s or (len(s) <= 28 and all(" " <= c <= "~" and c not in '|,"\\' for c in s))


def _valid_capi_servo(s):
    if not s:
        return True
    if ":" not in s:
        return False
    board, idx = s.split(":", 1)
    if not (1 <= len(board) <= 16) or any(c <= " " or c > "~" or c in ':,|"\\' for c in board):
        return False
    return idx.isdigit() and int(idx) <= 254


def _valid_binding_target(t, val):
    if t == 8:
        return _valid_group_target(val)
    if t == 9:
        return _valid_capi_servo(val)
    return _valid_prefix(val)


def _parse_binding(csv):
    """Parse "side,source,target,arg,min,max,invert[,prefix[,altPrefix]]" like SnipsBindings::parseBinding()."""
    parts = csv.split(",")
    try:
        s, src, t, a, lo, hi, inv = [int(x) for x in parts[:7]]
    except ValueError:
        return None
    if len(parts) > 9 or not (0 <= t <= 9):
        return None
    prefix = parts[7] if len(parts) > 7 else ""
    alt = parts[8] if len(parts) > 8 else ""
    if not (_valid_binding_target(t, prefix) and _valid_binding_target(t, alt)):
        return None
    return {"u": 1, "s": s, "src": src, "t": t, "a": a, "min": lo, "max": hi,
            "inv": 1 if inv else 0, "p": prefix, "ap": alt}


def _valid_prefix(p):
    """AnalogPercent::validPrefix(), or empty: 1-15 printable, no space/comma/quote/backslash."""
    return not p or (len(p) <= 15 and all('!' <= c <= '~' and c not in ',"\\' for c in p))


def _command_for(normal, alt, alt_held, alt_needs_normal):
    """AnalogPercent::commandFor()."""
    if alt_needs_normal and not normal:
        return ""
    return (alt or normal) if alt_held else normal


def _clashing_command(n1, a1, n2, a2, alt_needs_normal):
    """AnalogPercent::clashingCommand(): a command both would send at once, or None."""
    for held in (False, True):
        c1 = _command_for(n1, a1, held, alt_needs_normal)
        if c1 and c1 == _command_for(n2, a2, held, alt_needs_normal):
            return c1
    return None


_BIND_ONE_PER_SIDE = {1: "Drive accelerator", 2: "Dome speed", 7: "Dome flick"}


def _binding_conflict(all_bindings, index, cand):
    """SnipsBindings::conflictReason(): why cand can't sit in slot index, or None."""
    if not cand["u"] or not cand["t"]:
        return None
    t = cand["t"]
    for j, o in enumerate(all_bindings):
        if j == index or not o["u"] or not o["t"]:
            continue
        side = "left" if o["s"] else "right"
        if t == 3 and o["t"] == 3:
            return "Dome position is already set on the %s controller" % side
        if {t, o["t"]} == {3, 7}:
            return "Dome position and Dome flick would fight over the dome"
        if o["s"] == cand["s"] and t == o["t"] and t in _BIND_ONE_PER_SIDE:
            return "The %s controller already has a %s" % (side, _BIND_ONE_PER_SIDE[t])
        if t == 4 and o["t"] == 4 and cand["a"] == o["a"]:
            return "Servo channel %d is already moved by another input" % cand["a"]
        if t == 6 and o["t"] == 6:
            c = _clashing_command(cand["p"], cand["ap"], o["p"], o["ap"], False)
            if c:
                return "Another input already sends %s" % c
        if t == 8 and o["t"] == 8:
            for held in (False, True):
                c1 = _command_for(cand["p"], cand["ap"], held, False)
                c2 = _command_for(o["p"], o["ap"], held, False)
                if c1 and c2 and c1.lower() == c2.lower():
                    return "Another input already moves group %s" % c1
        if t == 9 and o["t"] == 9:
            c = _clashing_command(cand["p"], cand["ap"], o["p"], o["ap"], False)
            if c:
                return "Another input already moves servo %s" % c
    return None


def _shares_input(all_bindings, index):
    """SnipsBindings::sharesInput()."""
    b = all_bindings[index]
    if not b["u"] or not b["t"]:
        return False
    return any(j != index and o["u"] and o["t"] and o["s"] == b["s"] and o["src"] == b["src"]
               for j, o in enumerate(all_bindings))


def _config_json():
    """_config plus what buildFullConfigJson() computes: binding conflicts and
    a command both BT triggers would send."""
    out = dict(_config)
    out["can_available"] = _BOARD["board_rev"].startswith("2")
    binds = _config["snips_bindings"]
    out["snips_bindings"] = [dict(b, x=_binding_conflict(binds, i, b) or "", sh=1 if _shares_input(binds, i) else 0)
                             for i, b in enumerate(binds)]
    # Each servo channel's owner (servo_channels.h), for the default build:
    # a Roboteq PWM drive (1 left, 0 right, 2 throttle) and a RoboClaw dome.
    owners = {0: "Drive right", 1: "Drive left", 2: "Drive throttle"}
    out["servos"] = [dict(sv, o=owners[i]) if i in owners else sv for i, sv in enumerate(_config["servos"])]
    out["btpctclash"] = _clashing_command(_config["btl2pct"], _config["btl2altpct"],
                                          _config["btr2pct"], _config["btr2altpct"], True) or ""
    return out


def _make_button():
    return {"p": {"t": 0}, "l": {"t": 0}, "a": {"t": 0}, "d": {"t": 0}}


def _derive_pin_lists(cfg):
    """Recompute doutPins/analogPins from pinRoles+assignablePins (issue #133) --
    mirrors web_api.h's buildFullConfigJson(), called after any pinRoles change."""
    cfg["doutPins"] = [pin for pin, role in zip(cfg["assignablePins"], cfg["pinRoles"]) if role == "dout"]
    cfg["analogPins"] = [pin for pin, role in zip(cfg["assignablePins"], cfg["pinRoles"]) if role == "analog"]


def parse_dev_config(path):
    """Read path and return a _config dict matching buildFullConfigJson()."""
    # Firmware defaults
    cfg = {
        "volume":        50,
        "startup":       "n",
        "rndon":         "n",
        "mindelay":      60,
        "maxdelay":      120,
        "musefolder":    "",
        "liboff":        "",
        "ackon":         "n",
        "seqpausemuse":  "y",
        "goslow":        "n",
        "mix12":         "n",
        "auto":          "n",
        "serialbaud":    9600,
        "serialdelim":   58,
        "serialeol":     13,
        "i2cenable":     "n",
        "myi2c":         0,
        "wifion":        "y",
        "wifissid":      "amidala",
        "wifipassword":  "Astromech",
        "wifichannel":   1,
        "controllertype": 0,  # CONTROLLER_TYPE_XBEE
        "xbr":           "00000000",
        "xbl":           "00000000",
        "audiohw":       "hcr",
        "volumeChA":     50,
        "volumeChB":     50,
        "volumewheel":   0,
        "altvolumewheel":0,
        "snipsvolumestep":   5,
        "snipsthrottlestep": 10,
        "drivespeedpct":     100,
        "drivespeedcur":     70,
        # Drive modes (include/drive_modes.h): name,max%,speedup,slowdown.
        "drivemode1":    "Crowd,35,60,30",
        "drivemode2":    "Normal,100,1,1",
        "drivemode3":    "Smooth,100,30,15",
        "drivemodeboot": 2,
        "drivemodecur":  1,
        "startupem":     0,
        "startuplvl":    0,
        "ackem":         0,
        "acklvl":        0,
        "rcchn":         6,
        "rcd":           30,
        "rcj":           5,
        "rc_aux":        [{"m": 0, "sw": 0, "inv": 0, "t1": 0, "t2": 0} for _ in range(6)],
        "fst":           1000,
        "rvrmin":        0,
        "rvrmax":        1023,
        "rvlmin":        0,
        "rvlmax":        1023,
        "j1adjv":        0,
        "j1adjh":        0,
        "domespeed":     80,
        "domespeedhome": 50,
        "domespeedseek": 50,
        "domespeedmin":  10,
        "domedecelzone": 20,
        "domehome":      0,
        "domeflip":      "n",
        "domeimu":       "n",
        "domech6":       "n",
        "domeseekl":     90,
        "domeseekr":     90,
        "domefudge":     5,
        "domercaddr":    128,
        "domercchan":    1,
        "domercqpps":    1000,
        "domefront":     0,
        "domestall":     2000,
        "minpulse":      1000,
        "maxpulse":      2000,
        "domehw":        "roboclaw",
        "drivehw":       "roboteq-pwm",
        # Reassignable dome/drive serial ports (issue #147) -- mirrors
        # params.h's defaultSerialPorts(): RoboClaw dome defaults to Serial1,
        # driveSerialPort still gets a deterministic (if inert, since
        # roboteq-pwm needs no serial port) default of Serial2.
        "domeserialport":  "serial1",
        "driveserialport": "serial2",
        # Reassignable GPIO pin roles (issue #133) -- the board's pool
        # (_BOARDS above). assignablePins/pinLabels/pinAllowedRoles are fixed,
        # not config.txt-driven; pinRoles is the role (same order/indexing)
        # currently assigned to each -- doutPins/analogPins are derived from
        # it below (_derive_pin_lists()).
        "assignablePins": list(_BOARD["assignablePins"]),
        "pinLabels": list(_BOARD["pinLabels"]),
        "pinAllowedRoles": [list(a) for a in _BOARD["pinAllowedRoles"]],
        "pinRoles": list(_BOARD["pinRoles"]),
        "mainSerialLabel": _BOARD["mainSerialLabel"],
        "serial1Label": _BOARD["serialLabels"][0],
        "serial2Label": _BOARD["serialLabels"][1],
        "doutPins": [],
        "analogPins": [],
        "altbtn":        0,
        "mutebutton":    0,
        "altdomestick":  0,
        "flicktop":      80,
        "drivecenter":   "y",
        "flickfriction": 33,
        "sbs":         [],
        "servos":      [],
        "sstr":        [],
        "sstr_favs":   [],  # list of 1-based sstr indices that are favorites
        "sstr_hidden": [],  # list of 1-based sstr indices hidden from Droid Control
        "sstr_util":   [],  # list of 1-based sstr indices never shown on Snips as sequences
        # Snips analog bindings (include/snips_bindings.h), one per slot.
        "snips_bindings": [_unused_binding() for _ in range(6)],
        "sstr_cats":   [],  # list of {name, idx: [...]} category objects
        "estop_cmds":  [],
        "resume_cmds": [],
        "btcontrolleron": "n",
        "btaddr":      "",
        # A BT trigger's percent-command prefix (bt_gamepad.cpp); "" = button.
        "btl2pct":     "",
        "btr2pct":     "",
        "btl2altpct":  "",
        "btr2altpct":  "",
        "wcbenable":     "n",
        "wcboct2":       "00",
        "wcboct3":       "00",
        "wcbpassword":   "",
        "wcbquantity":   0,
        "wcbid":         0,
        "outboundserial":0,
        "hcrlink":       0,
        "hcrbridge":     "",
        "wcanenable":    "n",
        "wcanmode":      "gateway",
        "wcannet":       "",
        "dps1powers":    15,
        "dps2powers":    15,
        "powerlog":      "n",
        "powerloginterval": 10,
        "powerlogmaxkb": 4096,
        "can":           "n",
        "cannode":       10,
        "dpscan":        "n",
        **{"canroute%d" % i: ("30,BD:" if i == 1 else "") for i in range(1, 9)},
        # Power boards on serial (serial_assignment.h). The firmware default
        # is none; the mock's circuit 2 board is on serial slot 1, so put it
        # on Serial 2 (the RoboClaw dome holds Serial 1).
        "dpsport1":      "serial2",
        "dpsport2":      "none",
        "dpsbaud1":      115200,
        "dpsbaud2":      115200,
        # With dpsportN "wcb": the WCB port the board is on (S3, or W2S3).
        "dpswcb1":       "",
        "dpswcb2":       "",
        # A Pololu Maestro on Amidala's own serial port (issue #275).
        "maestroport":   "none",
        "maestrobaud":   9600,
        "maestrodev":    12,
        "debugmode":     "n",
        # MAX_BUTTONS (issue #204): storage is always sized for Snips's 24
        # buttons (12 per controller, including the 4 stateful step
        # buttons) regardless of controllertype, matching params.h/
        # getButtonCount() -- switching controllertype only changes which
        # slots the web UI surfaces, never how many exist.
        "buttons":  [_make_button() for _ in range(30)],
        "gestures": [],
        "gadgets_cfg": [{"type": 0, "sstr": []} for _ in range(7)],
        "sstr_user_cnt": 0,
        "periscope_seqs": {},  # slot_num -> {name, seq}
    }

    # Simple scalar keys that map directly
    _int_keys  = {"volume", "mindelay", "maxdelay", "serialbaud", "serialdelim",
                  "serialeol", "myi2c", "rcchn", "rcd", "rcj", "fst",
                  "rvrmin", "rvrmax", "rvlmin", "rvlmax", "j1adjv", "j1adjh",
                  "domespeed", "domespeedhome", "domespeedseek", "domespeedmin",
                  "domedecelzone", "domehome", "domeseekl", "domeseekr",
                  "domefudge", "domercaddr", "domercchan", "domercqpps",
                  "domefront", "domestall", "minpulse", "maxpulse",
                  "altbtn", "mutebutton", "altdomestick", "flicktop", "flickfriction",
                  "startupem", "startuplvl", "ackem", "acklvl",
                  "volumeChA", "volumeChB", "volumewheel", "altvolumewheel",
                  "snipsvolumestep", "snipsthrottlestep", "drivespeedpct", "drivemodeboot",
                  "wcbquantity", "wcbid", "outboundserial", "hcrlink", "wifichannel",
                  "dps1powers", "dps2powers", "dpsbaud1", "dpsbaud2",
                  "powerloginterval", "powerlogmaxkb", "cannode", "maestrobaud", "maestrodev"}
    _str_keys  = {"startup", "rndon", "ackon", "seqpausemuse", "goslow", "mix12", "auto",
                  "i2cenable", "wifion", "wifissid", "wifipassword", "xbr", "xbl",
                  "audiohw", "domeflip", "domeimu", "domech6",
                  "btcontrolleron", "btaddr", "btl2pct", "btr2pct", "btl2altpct", "btr2altpct", "wcbenable", "wcbpassword",
                  "wcboct2", "wcboct3", "debugmode", "powerlog", "drivecenter", "can", "dpscan",
                  "dpswcb1", "dpswcb2", "drivemode1", "drivemode2", "drivemode3", "maestroport", "musefolder", "liboff", "hcrbridge"}

    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            lines = f.readlines()
    except FileNotFoundError:
        print(f"  [web_dev] Warning: {path} not found — using default config")
        return cfg

    for raw in lines:
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith("//"):
            continue
        if "=" not in line:
            continue
        key, _, val = line.partition("=")
        key = key.strip()
        val = val.strip()

        if key.startswith("rcaux") and len(key) == 6 and key[5] in "123456":
            parsed = _parse_rc_aux(val)
            if parsed is not None:
                cfg["rc_aux"][int(key[5]) - 1] = parsed
            continue

        if key in _int_keys:
            try:
                cfg[key] = int(val)
            except ValueError:
                pass
            continue

        # pin<N>role=<type> — GPIO role reassignment (issue #133)
        m = re.match(r"^pin(\d+)role$", key)
        if m:
            pin = int(m.group(1))
            if pin in cfg["assignablePins"]:
                cfg["pinRoles"][cfg["assignablePins"].index(pin)] = val
            continue

        if key in _str_keys:
            cfg[key] = val
            continue

        # Servo: s=N,min,max,neutral,deadzone,trim,speed,reversed
        if key == "s":
            p = val.split(",")
            if len(p) >= 1:
                idx = int(p[0]) - 1
                while len(cfg["servos"]) <= idx:
                    cfg["servos"].append({"min": 0, "max": 180, "n": 90,
                                          "d": 4, "t": 0, "sp": 50, "r": 0})
                sv = cfg["servos"][idx]
                if len(p) > 1: sv["min"] = int(p[1])
                if len(p) > 2: sv["max"] = int(p[2])
                if len(p) > 3: sv["n"]   = int(p[3])
                if len(p) > 4: sv["d"]   = int(p[4])
                if len(p) > 5: sv["t"]   = int(p[5])
                if len(p) > 6: sv["sp"]  = int(p[6])
                if len(p) > 7: sv["r"]   = int(p[7])
            continue

        # Sound bank: sb=dir,numfiles[,r]  (r = random order)
        if key == "sb":
            p = val.split(",")
            if len(p) >= 2:
                cfg["sbs"].append({
                    "dir": p[0],
                    "n":   int(p[1]),
                    "r":   len(p) > 2 and p[2].strip() == "r",
                })
            continue

        # Serial string: sstr=ID|Name|command, or the older sstr=Name|command
        # (no ID: one is assigned below, as AmidalaConfig::cfg_sstr() does).
        if key == "sstr":
            sid = 0
            head, sep, rest = val.partition("|")
            if sep and head.isdigit():
                sid, val = int(head), rest
            parts = val.split("|", 1)
            name = parts[0] if len(parts) > 1 else ""
            s    = parts[1] if len(parts) > 1 else val
            cfg["sstr"].append({"id": sid, "n": name, "s": s})
            continue

        # Favorites: f=1,3,5
        if key == "f":
            cfg["sstr_favs"] = [int(x) for x in val.split(",") if x.strip().isdigit()]
            continue

        # Hidden: hidden=2,4
        if key == "hidden":
            cfg["sstr_hidden"] = [int(x) for x in val.split(",") if x.strip().isdigit()]
            continue

        # Snips analog binding: sbind=N,side,source,target,arg,min,max,invert
        if key == "sbind":
            b = _parse_binding(val.split(",", 1)[1]) if "," in val else None
            n = int(val.split(",", 1)[0]) if val.split(",", 1)[0].isdigit() else 0
            if b and 1 <= n <= 6:
                cfg["snips_bindings"][n - 1] = b
            continue

        # Utility: utility=1,4
        if key == "utility":
            cfg["sstr_util"] = [int(x) for x in val.split(",") if x.strip().isdigit()]
            continue

        # Category: cat=Name|1,3,5
        if key == "cat":
            pipe = val.find("|")
            if pipe >= 0:
                cat_name = val[:pipe]
                idx_list = [int(x) for x in val[pipe+1:].split(",") if x.strip().isdigit()]
                cfg["sstr_cats"].append({"name": cat_name, "idx": idx_list})
            continue

        # Safety broadcast commands: estopstr=cmd  resumestr=cmd
        if key == "estopstr" and val and len(cfg["estop_cmds"]) < 16:
            cfg["estop_cmds"].append(val)
            continue
        if key == "resumestr" and val and len(cfg["resume_cmds"]) < 16:
            cfg["resume_cmds"].append(val)
            continue

        # Button: b=N,Action[,Arg1[,Arg2]]
        if key in ("b", "lb", "ab"):
            p = val.split(",")
            if len(p) >= 2:
                btn_idx = int(p[0]) - 1
                if 0 <= btn_idx < len(cfg["buttons"]):
                    act = _parse_action(p, offset=1)
                    layer = {"b": "p", "lb": "l", "ab": "a"}[key]
                    cfg["buttons"][btn_idx][layer] = act
            continue

        # Gesture: g=GestureStr,Action[,Arg1[,Arg2]]
        if key == "g":
            p = val.split(",")
            if len(p) >= 2:
                seq = p[0]
                act = _parse_action(p, offset=1)
                cfg["gestures"].append(dict({"x": 0, "y": 0}, **act, seq=seq))
            continue

        # Ignored firmware-only keys: domemode, domegest, rnd, ackgest, etc.

    _assign_sstr_ids(cfg["sstr"])
    cfg["sstr_user_cnt"] = len(cfg["sstr"])
    _derive_pin_lists(cfg)
    return cfg


# ---------------------------------------------------------------------------
# Config state — loaded from test/fixtures/dev_config.txt, mutated by POST /api/config
# ---------------------------------------------------------------------------

_DEV_CONFIG = os.path.join(_PROJECT_DIR, "test", "fixtures", "dev_config.txt")
_config = parse_dev_config(_DEV_CONFIG)

# ---------------------------------------------------------------------------
# Config backup and restore (include/config/config_restore.h). The mock keeps
# config.txt and config.bak in memory, starting from test/fixtures/dev_config.txt.
# It can't run the firmware's parser, so it checks keys only: a line is
# accepted if its key (digits dropped) is one src/config/config.cpp handles.
# ---------------------------------------------------------------------------

_CONFIG_MAX_BYTES = 64 * 1024   # config_restore::kMaxBytes
_CONFIG_MAX_LINE = 255          # CONSOLE_BUFFER_SIZE - 1
_CONFIG_MAX_PROBLEMS = 20       # config_restore::kMaxProblems
_CONFIG_PROBLEM_TEXT = 47       # config_restore::kProblemTextLen - 1


def _config_cpp_keys():
    src = ""
    for path in sorted(glob.glob(os.path.join(_PROJECT_DIR, "src", "config", "*.cpp"))):
        with open(path, encoding="utf-8") as f:
            src += f.read() + "\n"
    keys = {re.sub(r"\d", "", k) for k in re.findall(r'"([A-Za-z][A-Za-z0-9_]*)="', src)}
    # Keys config.cpp hands to a parser in another header (can_routes.h,
    # drive_modes.h, its own parseCanNode()).
    return keys | {"cannode", "canroute", "drivemode"}


_CONFIG_KEYS = _config_cpp_keys()


def _check_config_text(text):
    """Mirrors config_restore::check() and buildReportJson()."""
    rep = {"tooBig": False, "outOfMemory": False, "settings": 0, "accepted": 0,
           "problemCount": 0, "problems": []}
    if len(text.encode()) > _CONFIG_MAX_BYTES:
        rep["tooBig"] = True
    else:
        for n, line in enumerate(re.split(r"\r\n|\r|\n", text), 1):
            s = line.lstrip(" \t")
            if not s or s.startswith("#"):
                continue
            rep["settings"] += 1
            why = None
            if len(line) > _CONFIG_MAX_LINE:
                why = "tooLong"
            elif not (line.startswith("gadget=") or
                      re.sub(r"\d", "", line.split("=", 1)[0]) in _CONFIG_KEYS and "=" in line):
                why = "rejected"
            if why is None:
                rep["accepted"] += 1
                continue
            rep["problemCount"] += 1
            if len(rep["problems"]) < _CONFIG_MAX_PROBLEMS:
                rep["problems"].append({"line": n, "why": why, "text": line[:_CONFIG_PROBLEM_TEXT]})
    ok_size = not rep["tooBig"] and not rep["outOfMemory"]
    rep["ok"] = ok_size and rep["settings"] > 0 and rep["problemCount"] == 0
    rep["canForce"] = ok_size and rep["accepted"] > 0
    return rep


def _load_config_text(text):
    """Reloads the mock's settings from a config.txt, as the restart would."""
    tmp = os.path.join(_PROJECT_DIR, ".pio", "web_dev_config.txt")
    os.makedirs(os.path.dirname(tmp), exist_ok=True)
    with open(tmp, "w", encoding="utf-8") as f:
        f.write(text)
    fresh = parse_dev_config(tmp)
    _config.clear()
    _config.update(fresh)


with open(_DEV_CONFIG, encoding="utf-8", errors="replace") as _f:
    _config_files = {"current": _f.read(), "previous": None}

_monitor = {
    "seq": 3,
    "lines": [
        {"t": "Monitor initialized", "c": "info"},
        {"t": f"Loaded {len(_config['sstr'])} commands from config", "c": "info"},
        {"t": "Dome driver ready @ RoboClaw 128", "c": "info"},
    ],
}

# "Updated to X" and the release notes built into the firmware (whats_new.h).
# Starts as if just updated, so the home banner and the notes show; the
# simulated OTA below sets it again. `python3 scripts/web_dev.py --no-notes`
# mocks a build without notes (any non-release build).
_SAMPLE_NOTES = """### Added
- **Backup & Restore page.** Download config.txt, or restore one: every line is checked first, and nothing changes if one isn't accepted. Restore Previous undoes it. (#317)
- **Droid Control comes first on phones.** (#322)

### Fixed
- **E-Stop stays on screen on phones.** The page header wraps instead of pushing it off the edge. (#320)
- Long `config.txt` lines are kept whole at boot. (#316)"""
def read_firmware_version(version_h_path=None):
    """Parse FIRMWARE_MAJOR/MINOR/PATCH from include/version.h."""
    path = version_h_path or os.path.join(_PROJECT_DIR, "include", "version.h")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    parts = []
    for name in ("MAJOR", "MINOR", "PATCH"):
        m = re.search(rf"#define\s+FIRMWARE_{name}\s+(\d+)", text)
        if not m:
            raise ValueError(f"FIRMWARE_{name} not found in {path}")
        parts.append(m.group(1))
    return ".".join(parts)


def _previous_version(version: str) -> str:
    major, minor, patch = (int(x) for x in version.split("."))
    if patch > 0:
        return f"{major}.{minor}.{patch - 1}"
    if minor > 0:
        return f"{major}.{minor - 1}.0"
    if major > 0:
        return f"{major - 1}.0.0"
    return "0.0.0"


def _format_build_date(d=None) -> str:
    today = d or datetime.date.today()
    return f"{today.strftime('%b')} {today.day} {today.year}"


_FW_VERSION = read_firmware_version()
_whatsnew = {"from": _previous_version(_FW_VERSION), "pending": True,
             "notes": "" if "--no-notes" in sys.argv[1:] else _SAMPLE_NOTES}

_info = {
    "version":   _FW_VERSION,
    "board": _BOARD["board"],
    "can_available": _BOARD["board_rev"].startswith("2"),
    "board_rev": _BOARD["board_rev"],
    "main_serial_label": _BOARD["mainSerialLabel"],
    "main_serial_tag": _BOARD["mainSerialTag"],
    "serial1_label": _BOARD["serialLabels"][0],
    "serial1_tag": _BOARD["serialTags"][0],
    "serial2_label": _BOARD["serialLabels"][1],
    "serial2_tag": _BOARD["serialTags"][1],
    "mcu":       "ESP32-S3 N16R8",
    "reset_reason": "watchdog",
    "reset_unexpected": True,
    "date":      _format_build_date(),
    "drive":    "roboteq-pwm",
    "dome":     "roboclaw",
    "audio":    _config.get("audiohw", "hcr"),
    "wifi_ssid":    _config.get("wifissid", "amidala"),
    "wifi_ip":      "192.168.4.1",
    "sstr_used":    len(_config["sstr"]),
    "free_heap":    290816,
    "xbee_drive":   True,
    "xbee_dome":    False,
    "snips_right_batt":     84,
    "snips_left_batt":      None,
    "snips_right_charging": False,
    "snips_left_charging":  False,
    "bt_connected": True,
    "dome_homed":   True,
    "dome_degrees": 127,
    "estop":        False,
    "dome_state":   "homed",
    "dome_hall_active":   False,
    "dome_hall_count":   3,
    "dome_homing_failed": False,
    "dome_error":         None,
    # Which role (issue #147) actually occupies each reassignable physical
    # port -- mirrors wifi_ap.cpp's handleApiInfo() for the default build
    # (RoboClaw dome on Serial1, Roboteq-PWM drive needs no serial port).
    "serial1_role": "roboclaw",
    "serial2_role": "aux",
}

# Mock for the Debugging page's log viewer (issue #199) -- there's no
# real SD card here, so a couple of canned "completed session" files stand in
# for whatever real debug_NNNNN.log files would look like.
_LOG_FILES = {
    "debug_00001.log": (
        "=== debug log session start ===\n"
        "i LOG: Amidala boot\n"
        "i LOG: WiFi AP up (amidala, 192.168.4.1)\n"
        "t > :LD00\n"
    ),
    "debug_00002.log": (
        "=== debug log session start ===\n"
        "i LOG: Amidala boot\n"
        "r " + _BOARD["mainSerialTag"] + ": BD:FLUTTER\n"
    ),
}

_bt_state = {
    "addr":     _config.get("btaddr", ""),
    "scanning": False,
    "results":  [],
}

# Mock for /api/gesture/capture/*: there's no real stick here to draw with, so
# each status poll while active reveals one more character of a canned demo
# sequence -- enough to preview the live "Drawing: ..." UI locally. Ends only
# on an explicit stop (mirrors the real flow, which waits for L3 or Done).
_capture_state = {
    "active":   False,
    "done":     False,
    "seq":      "",
    "demo":     "258A",
    "revealed": 0,
}

# Mock for /api/xbee/{query,set,status} (issue #213) -- there's no real XBee
# to round-trip an AT command with, so this simulates a short "busy" window
# (a couple of status polls) before settling into "done", enough to preview
# the connectivity page's live PAN ID / coordinator-role panel locally.
_xbee_at_state = {
    "busy_polls_remaining": 0,
    "state":       "idle",   # idle | busy | done | failed | timeout
    "cmd":         "",
    "panid":       "4133",   # mock current PAN ID, hex, unpadded like real hardware
    "coordinator": True,     # mock current CE state
    "encrypted":   False,    # mock current EE state
    "joinwindow":  "FE",     # mock current NJ (Digi's default: open 254 s after start)
    "keyhex":      "",       # mock droid copy of KY (params.xbeekey), hex
}


# Mock for /api/power (the Power page): two DroidPowerSense boards, matching
# include/power_json.h's shape. Circuit 1 is configured on CAN, circuit 2 is
# an unconfigured board on serial. Operations finish on the next poll. Preview
# alerts with GET /dev/power?scenario=ok|warning|critical|overcurrent|offline.
_DPS_PRESETS = [
    {"id": 1, "cells": 5, "full_mv": 20500, "empty_mv": 16000, "chemistry": "Li-ion", "name": "18V/20V Max tool pack"},
    {"id": 2, "cells": 6, "full_mv": 24600, "empty_mv": 19200, "chemistry": "Li-ion", "name": "FLEX 24V tool pack"},
    {"id": 3, "cells": 6, "full_mv": 24600, "empty_mv": 19800, "chemistry": "LiPo", "name": "6S LiPo"},
    {"id": 4, "cells": 7, "full_mv": 28700, "empty_mv": 22400, "chemistry": "Li-ion", "name": "7S Li-ion 24V"},
    {"id": 5, "cells": 8, "full_mv": 27200, "empty_mv": 23200, "chemistry": "LiFePO4", "name": "8S LiFePO4 24V"},
]
_DPS_PARAMS = [
    ("BATT_PRESET", False, 0, 0, 0, 5), ("BATT_CAPACITY_MAH", False, 0, 0, 0, 100000),
    ("OC_LIMIT_A", True, 40, 40, 5, 60), ("LOWBATT_ACTION", False, 1, 1, 0, 1),
    ("LOWBATT_COUNTDOWN_S", False, 30, 30, 5, 120), ("CAN_NODE_ID", False, 0, 0, 0, 125),
    ("CAN_FAST_RATE_HZ", False, 20, 20, 0, 50), ("SERIAL_BAUD", False, 115200, 115200, 9600, 1000000),
    ("SERIAL_RATE_HZ", False, 5, 5, 0, 50),
]


def _dps_circuit(cid, can_node, serial_slot, preset_id, soc, flags):
    preset = next((p for p in _DPS_PRESETS if p["id"] == preset_id), None)
    return {
        "id": cid, "seen": True, "online": True, "can_node": can_node, "serial_slot": serial_slot,
        "conflict": False, "age_ms": 200, "flags": flags, "reason": "none",
        "vbat_mv": 19400 if preset_id else 24100, "vout_mv": 19350 if preset_id else 24050,
        "ma": 6200 if cid == 2 else 1800, "soc": soc if preset_id else None,
        "preset_id": preset_id, "preset_name": preset["name"] if preset else "",
        # Circuit 1 shows a capacity the board learned (CAPACITY_LEARNED, 0x0200).
        "rest_mv": 19700 if preset_id else None, "capacity_mah": 9600 if preset_id else 0,
        "capacity_learned": bool(flags & 0x0200),
        "used_mah": 1820 if preset_id else None, "r_mohm": 42, "temp_c": 37, "countdown_ms": None,
        "powers": 15, "alert": None,
        "events": [{"age_ms": 95000, "code": 1, "arg": 1, "name": "BOOT"}],
        "catalog_complete": True, "presets": list(_DPS_PRESETS), "params_complete": True,
        "params": [{"name": n, "real": r, "value": (preset_id if n == "BATT_PRESET" else v),
                    "def": d, "min": lo, "max": hi} for (n, r, v, d, lo, hi) in _DPS_PARAMS],
        "op": {"kind": "none", "state": "idle", "detail": ""},
    }


_dps = {
    "powerstop": {"active": False, "trigger": "none", "circuit": 0, "drive_stopped": False, "dome": "running"},
    "circuits": [_dps_circuit(1, 61, None, 1, 64, 0x0201), _dps_circuit(2, None, 1, 0, None, 0x0081)],
}


# ---- Power history, peaks and log (power_recorder.h) ------------------------

def _dps_history(cid, range_s):
    """30 minutes of made-up 5 s points: a slow wander plus a few surges, with a
    gap where the board was off for a minute."""
    import math
    pts = []
    base = 1800 if cid == 1 else 5200
    for i in range(360):
        age = (359 - i) * 5000
        if age > range_s * 1000:
            continue
        if 600000 <= age < 660000:
            continue  # offline
        t = i / 12.0
        avg = int(base + 900 * math.sin(t / 3.0) + (250 * math.sin(t * 2.1)))
        spike = 0
        if i in (80, 200, 330) or (cid == 2 and i in (150, 290)):
            spike = 11000 if cid == 2 else 4200
        lo = avg - 500 - (i * 37 % 400)
        hi = avg + 600 + (i * 53 % 700) + spike
        vbat = (24100 if cid == 2 else 19700) - i * 2
        pts.append([age, lo, avg, hi, vbat, None if cid == 2 else 64 - i // 60])
    return {"circuit": cid, "bucket_ms": 5000, "points": pts, "peaks": _dps_peaks(cid)}


def _dps_peaks(cid):
    if cid == 1:
        return [
            {"age_ms": 145000, "ma": 9100, "mv": 19300, "mw": 175630,
             "cmds": [{"name": "Leia message", "before_ms": 2300}], "driving": False, "dome_moving": False},
            {"age_ms": 795000, "ma": 7300, "mv": 19500, "mw": 142350,
             "cmds": [], "driving": False, "dome_moving": True},
        ]
    return [
        {"age_ms": 345000, "ma": 18900, "mv": 24000, "mw": 453600,
         "cmds": [{"name": "Dome spin", "before_ms": 1200}, {"name": "Scream", "before_ms": 4800}],
         "driving": True, "dome_moving": True},
        {"age_ms": 1045000, "ma": 17400, "mv": 24050, "mw": 418470,
         "cmds": [{"name": "Wave", "before_ms": 3100}], "driving": True, "dome_moving": False},
        {"age_ms": 1395000, "ma": 16200, "mv": 24080, "mw": 390096,
         "cmds": [], "driving": True, "dome_moving": False},
    ]


_POWER_LOGS = {"power_00003.csv": 412000, "power_00004.csv": 96000}


def _dps_alert(c):
    f = c["flags"]
    n = c["id"]
    if not c["online"]:
        return {"level": "warn", "circuit": n, "text": f"Circuit {n}: power board offline"}
    if f & 4:
        return {"level": "danger", "circuit": n, "text": f"Circuit {n}: LM5060 fault, load is off"}
    if f & 2:
        return {"level": "danger", "circuit": n, "text": f"Circuit {n}: load cut off ({c['reason']})"}
    if f & 64:
        s = (c["countdown_ms"] or 0) // 1000
        return {"level": "danger", "circuit": n, "text": f"Circuit {n}: battery critical, cutoff in {s} s"}
    if f & 128:
        return {"level": "warn", "circuit": n, "text": f"Circuit {n}: no battery chosen, no low-battery protection"}
    if f & 32:
        return {"level": "warn", "circuit": n, "text": f"Circuit {n}: battery low"}
    return None


def _dps_snapshot():
    for c in _dps["circuits"]:
        c["powers"] = int(_config.get(f"dps{c['id']}powers", 15))
        if c["countdown_ms"]:
            c["countdown_ms"] = max(0, c["countdown_ms"] - 1000)
        c["alert"] = _dps_alert(c)
        peaks = _dps_peaks(c["id"])
        c["peak_ma"] = peaks[0]["ma"] if peaks else None
        op = c["op"]
        if op["state"] == "running":
            op["state"] = "done"
    return _dps


def _dps_worst_alert():
    worst = None
    for c in _dps["circuits"]:
        a = _dps_alert(c)
        if a and (worst is None or (a["level"] == "danger" and worst["level"] != "danger")):
            worst = a
    return worst


def _dps_event(c, name, code, arg):
    c["events"].insert(0, {"age_ms": 0, "code": code, "arg": arg, "name": name})
    del c["events"][16:]


def _dps_stop(trigger, cid):
    _dps["powerstop"] = {"active": True, "trigger": trigger, "circuit": cid,
                         "drive_stopped": True, "dome": "stopped" if trigger == "cutoff" else "parking"}


def _dps_scenario(name):
    c1, c2 = _dps["circuits"]
    c1.update({"online": True, "flags": 0x0001, "reason": "none", "countdown_ms": None, "soc": 64})
    c2.update({"online": True})
    _dps["powerstop"] = {"active": False, "trigger": "none", "circuit": 0, "drive_stopped": False, "dome": "running"}
    if name == "warning":
        c1.update({"flags": 0x0021, "soc": 9})
        _dps_event(c1, "LOW_BATT_WARNING", 3, 9)
    elif name == "critical":
        c1.update({"flags": 0x0061, "soc": 4, "countdown_ms": 30000})
        _dps_event(c1, "LOW_BATT_CRITICAL", 4, 30)
        _dps_stop("lowbatt", 1)
    elif name == "overcurrent":
        c1.update({"flags": 0x1002, "reason": "overcurrent"})
        _dps_event(c1, "OVERCURRENT_CUTOFF", 2, 52)
        _dps_stop("cutoff", 1)
    elif name == "offline":
        c2.update({"online": False, "age_ms": 12000})


# Mirrors of include/xbee_link_key.h (the Snips controller's text link key).
def _link_key_hex_from_text(text):
    text = text.rstrip(" ").upper()
    if not 1 <= len(text) <= 16 or not re.fullmatch(r"[A-Z0-9 -]+", text):
        return None
    return "".join(f"{ord(c):02X}" for c in text)


def _link_key_text_from_hex(hex_key):
    if not hex_key or len(hex_key) % 2 or len(hex_key) > 32:
        return ""
    try:
        text = bytes.fromhex(hex_key).decode("ascii")
    except ValueError:
        return ""
    if not re.fullmatch(r"[A-Z0-9 -]+", text) or text.endswith(" "):
        return ""
    return text

_CSP = ("default-src 'self'; "
        "script-src 'self' 'unsafe-inline'; "
        "style-src 'self' 'unsafe-inline'; "
        "connect-src 'self'")



# GET/POST /api/sounds (sound_json.h): the full V2 has native audio and a
# few sample sounds; V1 and V2 Lite report available:false.
_MOCK_SOUNDS = [
    ("", "ack", "wav", 35280), ("", "beep", "mp3", 8120),
    ("happy", "chirp", "mp3", 12044), ("happy", "whistle", "wav", 88200),
    ("sad", "moan", "mp3", 20480),
]
# Folders in /sounds, empty ones too (sound_library.h's folder list).
_MOCK_FOLDERS = ["happy", "mad", "sad"]
_MOCK_SOUND_DUR_MS = {"ack": 800, "happy/whistle": 2000}


def _mock_wav_bytes(dur_ms=1200, freq=520.0):
    sr = 22050
    count = max(1, int(sr * dur_ms / 1000))
    samples = bytearray()
    for i in range(count):
        env = min(1.0, i / 400.0, (count - i) / 600.0)
        v = int(14000 * env * math.sin(2.0 * math.pi * (freq + 140.0 * math.sin(i / 900.0)) * i / sr))
        samples += struct.pack("<h", max(-32767, min(32767, v)))
    data_sz = len(samples)
    hdr = struct.pack("<4sI4s4sIHHIIHH4sI",
                      b"RIFF", 36 + data_sz, b"WAVE", b"fmt ", 16,
                      1, 1, sr, sr * 2, 2, 16, b"data", data_sz)
    return hdr + bytes(samples)


_INITIAL_SEQUENCES_TXT = """# Amidala sequences (/sequences.txt)
seq=Scream & Panels
opt=home_on_stop|1
track=0|audio|Audio
track=1|anim|Dome Panels
track=2|anim|Lights & Periscope
track=3|anim|Dome Motion
loop=1000|2800|3|Beat Loop
ev=0|0|2000|audio_native|happy/whistle|whistle.wav
ev=0|2800|1000|audio_emote|0|1|HCR Happy Strong
ev=1|200|800|servo_group|Pie Panels|0|100|ease-in-out|80|Pie Wave Open
ev=1|2800|1400|servo_group|Lower Panels|0|100|ease-out|120|Lower Flutter|flutter|0|50|100|260|180
ev=1|1200|700|servo|capi|ASTRO|0|100|0|ease-out|Top Panel 1 Close
ev=1|2000|600|servo|capi|ASTRO|0|0|100|ease-in|Top Panel 1 Open
ev=2|100|2500|capi|ASTRO|DM:LEIA|ASTRO Leia
ev=3|500|1400|dome|goto|90|Dome to 90°
ev=2|3000|800|bridge|dome-front-psi|auto|4T6|20|Front PSI Leia
seq=New Blank Show
track=0|audio|Audio
track=1|anim|Animation 1
"""


_sequences_store = []
_seq_run = {"running": False, "active": "", "start_ts": 0.0, "total_ms": 0, "run_id": 0, "last_stop": ""}


def _calc_seq_wall_duration(seq):
    loops = sorted(seq.get("loops", []), key=lambda l: l["start_ms"])
    def shift_before(ms):
        return sum((l["count"] - 1) * (l["end_ms"] - l["start_ms"]) for l in loops if l["end_ms"] <= ms)
    max_end = 0
    for l in loops:
        l_end = l["start_ms"] + shift_before(l["start_ms"]) + l["count"] * (l["end_ms"] - l["start_ms"])
        if l_end > max_end:
            max_end = l_end
    for ev in seq.get("events", []):
        st = ev["start_ms"]
        in_loop = False
        ws = 0
        for l in loops:
            if l["start_ms"] <= st < l["end_ms"]:
                prior = shift_before(l["start_ms"])
                rep = 0 if ev["track"] == 0 else (l["count"] - 1) * (l["end_ms"] - l["start_ms"])
                ws = l["start_ms"] + prior + rep + (st - l["start_ms"])
                in_loop = True
                break
        if not in_loop:
            ws = st + shift_before(st)
        end = ws + ev["duration_ms"]
        if end > max_end:
            max_end = end
    return max_end


def _parse_sequences_text(text):
    seqs = []
    cur = None
    for raw in text.splitlines():
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        if s.startswith("seq="):
            name = s[4:]
            cur = {"name": name,
                   "home_on_stop": False, "relax_on_end": False,
                   "tracks": [{"index": 0, "kind": "audio", "name": "Audio"},
                              {"index": 1, "kind": "anim", "name": "Animation 1"}],
                   "loops": [],
                   "events": [], "duration_ms": 0}
            seqs.append(cur)
        elif cur and s.startswith("opt="):
            p = s[4:].split("|")
            if len(p) == 2:
                if p[0] == "home_on_stop":
                    cur["home_on_stop"] = (p[1] == "1")
                elif p[0] == "relax_on_end":
                    cur["relax_on_end"] = (p[1] == "1")
                # Legacy pause_dome / on_stop silently ignored.
        elif cur and s.startswith("track="):
            p = s[6:].split("|")
            if len(p) == 3:
                idx = int(p[0])
                while len(cur["tracks"]) <= idx:
                    ni = len(cur["tracks"])
                    cur["tracks"].append({"index": ni, "kind": "audio" if ni == 0 else "anim",
                                          "name": "Audio" if ni == 0 else f"Animation {ni}"})
                cur["tracks"][idx] = {"index": idx, "kind": p[1], "name": p[2]}
        elif cur and s.startswith("loop="):
            p = s[5:].split("|")
            if len(p) == 4:
                st, en, cnt = int(p[0]), int(p[1]), int(p[2])
                if en - st >= 100 and 2 <= cnt <= 50 and len(cur["loops"]) < 8:
                    if not any(st < l["end_ms"] and en > l["start_ms"] for l in cur["loops"]):
                        cur["loops"].append({"start_ms": st, "end_ms": en, "count": cnt, "label": p[3] or f"Loop x{cnt}"})
                        cur["loops"].sort(key=lambda l: l["start_ms"])
        elif cur and s.startswith("ev="):
            p = s[3:].split("|")
            if len(p) >= 6:
                tr, st, dur, kind = int(p[0]), int(p[1]), int(p[2]), p[3]
                ev = {"track": tr, "start_ms": st, "duration_ms": dur, "type": kind,
                      "label": p[9] if (kind == "servo_group" and len(p) >= 10) else p[-1]}
                if kind == "audio_native":
                    ev["ref"] = p[4]
                elif kind == "audio_hcr":
                    ev["ch"] = p[4]; ev["wav"] = int(p[5])
                elif kind == "audio_emote":
                    ev["emotion"] = int(p[4]); ev["level"] = int(p[5])
                    if ev["duration_ms"] == 0:
                        ev["duration_ms"] = 1000
                elif kind == "servo" and len(p) >= 11:
                    ev["servo_kind"] = p[4]; ev["board"] = p[5]; ev["id"] = int(p[6])
                    ev["start_pct"] = int(p[7]); ev["end_pct"] = int(p[8]); ev["easing"] = p[9]
                elif kind == "servo_group" and len(p) in (10, 16):
                    ev["group"] = p[4]; ev["start_pct"] = int(p[5]); ev["end_pct"] = int(p[6])
                    ev["easing"] = p[7]; ev["stagger_ms"] = int(p[8])
                    if len(p) == 16 and p[10] in ("none", "subset", "flutter"):
                        ev["rand_mode"] = p[10]
                        ev["rand_count"] = int(p[11])
                        ev["rand_min_pct"] = int(p[12])
                        ev["rand_max_pct"] = int(p[13])
                        ev["rand_stagger_max_ms"] = int(p[14])
                        ev["rand_speed_ms"] = int(p[15])
                elif kind == "dome" and len(p) >= 7:
                    ev["op"] = p[4]; ev["arg"] = int(p[5])
                elif kind == "servo_op" and len(p) >= 7:
                    ev["op"] = p[4]; ev["board"] = p[5]
                elif kind == "axis" and len(p) == 10:
                    ev["board"] = p[4]
                    ev["index"] = "*" if p[5] == "*" else int(p[5])
                    ev["op"] = p[6]
                    ev["value"] = int(p[7])
                    spd = int(p[8])
                    ev["speed"] = None if spd < 0 else spd
                elif kind == "light" and len(p) == 9:
                    ev["board"] = p[4]
                    ev["index"] = "*" if p[5] == "*" else int(p[5])
                    ev["op"] = p[6]
                    if ev["op"] == "color":
                        ev["value"] = p[7].lstrip("#").upper()
                    elif ev["op"] == "mode" and p[7].upper() == "R":
                        ev["value"] = "R"
                    else:
                        ev["value"] = int(p[7])
                elif kind == "capi" and len(p) >= 7:
                    ev["board"] = p[4]; ev["cmd"] = p[5]
                elif kind == "serial" and len(p) >= 6:
                    ev["cmd"] = "|".join(p[4:-1])
                    ev["label"] = p[-1]
                elif kind == "bridge" and len(p) >= 8:
                    # sequence_store.h: bridge|<bridge label>|<eol>|<text>|<label>
                    ev["bridge"] = p[4]; ev["eol"] = p[5]
                    ev["cmd"] = "|".join(p[6:-1])
                    ev["label"] = p[-1]
                cur["events"].append(ev)
    for seq in seqs:
        seq["duration_ms"] = _calc_seq_wall_duration(seq)
    return seqs


def _serialize_sequences_store():
    lines = ["# Amidala sequences (/sequences.txt)"]
    for s in _sequences_store:
        lines.append(f"seq={s['name']}")
        if s.get("home_on_stop"): lines.append("opt=home_on_stop|1")
        if s.get("relax_on_end"): lines.append("opt=relax_on_end|1")
        for t in s.get("tracks", []):
            lines.append(f"track={t['index']}|{t['kind']}|{t['name']}")
        for l in s.get("loops", []):
            lines.append(f"loop={l['start_ms']}|{l['end_ms']}|{l['count']}|{l['label']}")
        for e in s.get("events", []):
            base = f"ev={e['track']}|{e['start_ms']}|{e['duration_ms']}|{e['type']}|"
            lbl = e.get("label", "")
            k = e["type"]
            if k == "audio_native": lines.append(f"{base}{e['ref']}|{lbl}")
            elif k == "audio_hcr": lines.append(f"{base}{e['ch']}|{e['wav']}|{lbl}")
            elif k == "audio_emote": lines.append(f"{base}{e['emotion']}|{e['level']}|{lbl}")
            elif k == "servo": lines.append(f"{base}{e['servo_kind']}|{e['board']}|{e['id']}|{e['start_pct']}|{e['end_pct']}|{e['easing']}|{lbl}")
            elif k == "servo_group":
                sg = f"{base}{e['group']}|{e['start_pct']}|{e['end_pct']}|{e['easing']}|{e.get('stagger_ms', 0)}|{lbl}"
                if e.get("rand_mode", "none") != "none":
                    sg += (f"|{e['rand_mode']}|{e.get('rand_count', 0)}|{e.get('rand_min_pct', 0)}"
                           f"|{e.get('rand_max_pct', 100)}|{e.get('rand_stagger_max_ms', 0)}|{e.get('rand_speed_ms', 0)}")
                lines.append(sg)
            elif k == "dome": lines.append(f"{base}{e['op']}|{e['arg']}|{lbl}")
            elif k == "servo_op": lines.append(f"{base}{e['op']}|{e.get('board','*')}|{lbl}")
            elif k == "axis":
                spd = -1 if e.get("speed") is None else int(e["speed"])
                lines.append(f"{base}{e.get('board','')}|{e.get('index',0)}|{e.get('op','move')}|{int(e.get('value',0))}|{spd}|{lbl}")
            elif k == "capi": lines.append(f"{base}{e['board']}|{e['cmd']}|{lbl}")
            elif k == "bridge": lines.append(f"{base}{e['bridge']}|{e['eol']}|{e['cmd']}|{lbl}")
            else: lines.append(f"{base}{e['cmd']}|{lbl}")
    return "\n".join(lines) + "\n"


def _check_sequences_txt(text):
    if len(text.encode("utf-8", "replace")) > 512 * 1024:
        return {"ok": False, "canForce": False, "tooBig": True, "outOfMemory": False,
                "settings": 0, "accepted": 0, "problemCount": 0, "problems": []}
    settings = accepted = problem_count = 0
    problems = []
    seen_seq = False
    for line_no, raw in enumerate(text.splitlines(), 1):
        s = raw.strip()
        if not s or s.startswith("#"):
            continue
        settings += 1
        good = False
        if s.startswith("seq=") and len(s) > 4:
            seen_seq = True
            good = True
        elif seen_seq and s.startswith("opt=") and len(s[4:].split("|")) == 2:
            good = s[4:].split("|")[0] in ("pause_dome", "home_on_stop", "relax_on_end", "on_stop")
        elif seen_seq and s.startswith("track=") and len(s[6:].split("|")) == 3:
            good = True
        elif seen_seq and s.startswith("loop=") and len(s[5:].split("|")) == 4:
            lp = s[5:].split("|")
            try:
                good = int(lp[1]) - int(lp[0]) >= 100 and 2 <= int(lp[2]) <= 50
            except ValueError:
                good = False
        elif seen_seq and s.startswith("ev=") and len(s[3:].split("|")) >= 6:
            p = s[3:].split("|")
            if p[3] == "bridge":  # its text is the device's: Amidala's rules don't apply
                good = len(p) >= 8 and bool(p[4]) and p[5] in ("auto", "none", "cr", "lf", "crlf") and bool("|".join(p[6:-1]))
            elif "AM,DRIVE" not in s.upper() and "AM,SEQ" not in s.upper():
                good = p[3] in ("audio_native", "audio_hcr", "audio_emote", "servo", "servo_group", "dome", "servo_op", "axis", "capi", "serial", "light")
        if good:
            accepted += 1
        else:
            problem_count += 1
            if len(problems) < 20:
                problems.append({"line": line_no, "why": "rejected", "text": raw[:47]})
    return {"ok": settings > 0 and problem_count == 0, "canForce": accepted > 0,
            "tooBig": False, "outOfMemory": False, "settings": settings,
            "accepted": accepted, "problemCount": problem_count, "problems": problems}


def _load_sequences_txt(text):
    _sequences_store[:] = _parse_sequences_text(text)


_load_sequences_txt(_INITIAL_SEQUENCES_TXT)
_sequences_files = {"current": _INITIAL_SEQUENCES_TXT, "previous": None}


def _seq_tick():
    if not _seq_run["running"]:
        return 0
    elapsed = int((time.time() - _seq_run["start_ts"]) * 1000)
    if elapsed >= _seq_run["total_ms"]:
        _seq_run["running"] = False
        _seq_run["last_stop"] = "completed"
        return 0
    return elapsed


def _sequences_status_json():
    elapsed = _seq_tick()
    stopped = bool(_can_safety["estop"] or _dps["powerstop"]["active"])
    why = "Emergency stop is active" if _can_safety["estop"] else ("A power stop is active" if _dps["powerstop"]["active"] else "")
    if stopped and _seq_run["running"]:
        _seq_run["running"] = False
        _seq_run["last_stop"] = "estop"
        elapsed = 0
    running = _seq_run["running"]
    total = _seq_run["total_ms"] if running else 0
    pct = min(100, int((elapsed * 100) / total)) if running and total > 0 else (-1 if not running else 100)
    return {"running": running, "active": _seq_run["active"] if running else "",
            "run_id": _seq_run["run_id"], "elapsed_ms": elapsed, "total_ms": total,
            "progress_pct": pct, "last_stop": _seq_run["last_stop"],
            "stopped": stopped, "stop_reason": why}


def _sequences_json():
    st = _sequences_status_json()
    idx = [{"name": s["name"], "duration_ms": s["duration_ms"],
            "track_count": len(s.get("tracks", [])),
            "loop_count": len(s.get("loops", [])),
            "event_count": len(s.get("events", [])),
            "home_on_stop": bool(s.get("home_on_stop")),
            "relax_on_end": bool(s.get("relax_on_end"))}
           for s in _sequences_store]
    return {"running": st["running"], "active": st["active"],
            "elapsed_ms": st["elapsed_ms"], "total_ms": st["total_ms"],
            "stopped": st["stopped"], "stop_reason": st["stop_reason"],
            "sequences": idx}


# GET /api/capi (capi_hub.h): daughter boards that speak the Capabilities
# API (#361). ASTRO is registered; a roll call (POST /api/capi/find) runs for
# 1.5 s and then also finds BODY on the mesh (and, on V2, PERI on CAN).
_capi = {"rollcall_until": 0.0, "found": False,
         "registered": {"ASTRO", "PERI"} if _BOARD["board_rev"].startswith("2") else {"ASTRO"}}

_CAPI_BOARDS = [
    {"id": "ASTRO", "name": "AstroPixels Plus", "type": "ESP32", "firmware": "1.4.0+g897e185",
     "date": "2026-12-16", "status": "reporting", "link": "main", "node": None, "unsaved": False,
     "caps": [{"name": "SERVO", "version": 1, "count": 19}, {"name": "CMD", "version": 1, "count": 42},
              {"name": "SYS", "version": 1, "count": None}, {"name": "OTA", "version": 1, "count": None},
              {"name": "WIFIAP", "version": 2, "count": None}],
     "prefixes": ["DM:", ":", "*", "@", "#AP", "~RT"],
     "wifiAp": {"controllable": True, "known": True, "busy": False, "state": "off",
                "ssid": "AstroPixels-AP", "ip": "", "error": ""}},
    {"id": "BODY", "name": "Body Controller", "type": "ESP32-C3", "firmware": "2.0.0+g3d811a2",
     "date": "2026-12-15", "status": "reporting", "link": "mesh", "node": 4, "unsaved": True,
     "caps": [{"name": "SERVO", "version": 1, "count": 6}, {"name": "CMD", "version": 1, "count": 24},
              {"name": "SYS", "version": 1, "count": None}, {"name": "LIGHT", "version": 1, "count": 4},
              {"name": "WIFIAP", "version": 2, "count": None}],
     "prefixes": ["BD:"],
     "wifiAp": {"controllable": True, "known": True, "busy": False, "state": "on",
                "ssid": "BodyCtrl-AP", "ip": "192.168.4.1", "error": ""}},
]
# V2 also asks on the CAN bus (#363), and finds a board there.
if _BOARD["board_rev"].startswith("2"):
    _CAPI_BOARDS.append(
        {"id": "PERI", "name": "Periscope Lifter", "type": "ESP32-C3", "firmware": "0.3.0+g51c0a9e",
         "date": "2026-12-12", "status": "reporting", "link": "can", "node": 30, "unsaved": False,
         "caps": [{"name": "CMD", "version": 1, "count": 8}, {"name": "AXIS", "version": 1, "count": 2},
                  {"name": "LIGHT", "version": 1, "count": 3}, {"name": "TELEM", "version": 1, "count": 3},
                  {"name": "PARAM", "version": 1, "count": 4}, {"name": "CANFW", "version": 1, "count": None},
                  {"name": "WIFIAP", "version": 1, "count": None}],
         "prefixes": ["PS:"], "wifiAp": None})


def _capi_json():
    running = time.time() < _capi["rollcall_until"]
    if not running and _capi["rollcall_until"]:
        _capi["found"] = True
    boards = []
    for b in _CAPI_BOARDS:
        reg = b["id"] in _capi["registered"]
        if not reg and not _capi["found"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue  # Amidala asks on CAN only while CAN is on
        d = dict(b, registered=reg, capsRead=reg)
        if not reg:
            d.update(type="", caps=[], prefixes=[], unsaved=False, wifiAp=None, telemFaults=0, telemWarnings=0)
        else:
            t_list = _CAPI_TELEM.get(b["id"], [])
            d["telemFaults"] = sum(1 for c in t_list if c["fault"])
            d["telemWarnings"] = sum(1 for c in t_list if c["warn"])
        boards.append(d)
    by_prefix = {}
    for b in boards:
        if not (b["registered"] and b["capsRead"]):
            continue
        for px in b["prefixes"]:
            by_prefix.setdefault(px, []).append(b["id"])
    clashes = [{"prefix": px, "boards": ids} for px, ids in by_prefix.items() if len(ids) > 1]
    return {"rollcall": running, "boards": boards, "clashes": clashes}


# GET /api/capi/commands (capi_commands.h, #368): commands reported by
# registered CAPI boards that declare CMD.
_CAPI_COMMANDS = {
    "ASTRO": [
        {"index": 0, "cmd": "DM:STOP", "desc": "Stop the running sequence and close the panels", "duration_ms": None, "group": "Safety", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 1, "cmd": "DM:RESET", "desc": "Close the panels and clear an emergency stop", "duration_ms": None, "group": "Safety", "admin": True, "destructive": True, "template": False, "args": []},
        {"index": 2, "cmd": "DM:ESTOP", "desc": "Emergency stop: freeze every panel until DM:RESET", "duration_ms": None, "group": "Safety", "admin": False, "destructive": True, "template": False, "args": []},
        {"index": 3, "cmd": "DM:PIES", "desc": "Open and close the pie panels", "duration_ms": 2500, "group": "Panels", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 4, "cmd": "DM:LOWER", "desc": "Open and close the lower panels", "duration_ms": 2500, "group": "Panels", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 5, "cmd": "DM:OPENALL", "desc": "Open and close every panel", "duration_ms": 3000, "group": "Panels", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 6, "cmd": "DM:LEIA", "desc": "Leia message", "duration_ms": 12000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 7, "cmd": "DM:HEART", "desc": "Heart sequence", "duration_ms": 6000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 8, "cmd": "DM:HELLO", "desc": "Hello There wave", "duration_ms": 4000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 9, "cmd": "DM:SCREAM", "desc": "Scream", "duration_ms": 4200, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 10, "cmd": "DM:CANTINA", "desc": "Cantina dance", "duration_ms": 15000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 11, "cmd": "DM:ALARM", "desc": "Alarm", "duration_ms": 5000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 12, "cmd": "DM:DISCO", "desc": "Disco", "duration_ms": 10000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 13, "cmd": "DM:RGB:{hex}:{mode}:{secs}:{en}", "desc": "Custom dome lighting pattern", "duration_ms": None, "group": "Lights", "admin": False, "destructive": False, "template": True,
         "args": [
             {"index": 0, "name": "hex", "type": "rgb", "optional": False, "min": None, "max": None, "default": "0A84FF", "detail": ""},
             {"index": 1, "name": "mode", "type": "enum", "optional": False, "min": None, "max": None, "default": "pulse", "detail": "solid|pulse|scan"},
             {"index": 2, "name": "secs", "type": "int", "optional": False, "min": 1, "max": 60, "default": "10", "detail": "s"},
             {"index": 3, "name": "en", "type": "bool", "optional": False, "min": None, "max": None, "default": "1", "detail": ""},
         ]},
    ],
    "BODY": [
        {"index": 0, "cmd": "BD:STOP", "desc": "Stop whatever the body is doing: close every door and arm", "duration_ms": None, "group": "Safety", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 1, "cmd": "BD:ESTOP", "desc": "Emergency stop: every servo goes limp until BD:RESET", "duration_ms": None, "group": "Safety", "admin": False, "destructive": True, "template": False, "args": []},
        {"index": 2, "cmd": "BD:RESET", "desc": "Close doors and clear body emergency stop", "duration_ms": None, "group": "Safety", "admin": True, "destructive": True, "template": False, "args": []},
        {"index": 3, "cmd": "BD:WAVE", "desc": "Utility arm wave", "duration_ms": 3200, "group": "Arms", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 4, "cmd": "BD:ARMS", "desc": "Open and close both utility arms", "duration_ms": 2800, "group": "Arms", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 5, "cmd": "BD:LEIAFULL", "desc": "Full Leia body clip", "duration_ms": 34000, "group": "Sequences", "admin": False, "destructive": False, "template": False, "args": []},
    ],
    "PERI": [
        {"index": 0, "cmd": "PS:UP", "desc": "Raise the periscope", "duration_ms": 1500, "group": "Motion", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 1, "cmd": "PS:DOWN", "desc": "Lower the periscope", "duration_ms": 1500, "group": "Motion", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 2, "cmd": "PS:SCAN", "desc": "Raise and scan left-right", "duration_ms": 4500, "group": "Motion", "admin": False, "destructive": False, "template": False, "args": []},
        {"index": 3, "cmd": "PS:ROT:{deg}", "desc": "Rotate periscope to signed angle", "duration_ms": 1200, "group": "Motion", "admin": False, "destructive": False, "template": True,
         "args": [
             {"index": 0, "name": "deg", "type": "int", "optional": False, "min": -180, "max": 180, "default": "45", "detail": "deg"},
         ]},
    ],
}


def _capi_commands_json():
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "CMD" for c in b["caps"]):
            continue
        cmds = _CAPI_COMMANDS.get(b["id"], [])
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False, "truncated": False,
            "commands": cmds,
        })
    return {"boards": boards}


# GET /api/telem mock (TELEM v1)
_CAPI_TELEM = {
    "PERI": [
        {"index": 0, "group": "Power", "key": "rail_v", "label": "Rail Voltage",
         "type": "dec", "unit": "V", "value": "12.4", "fault": False, "warn": False},
        {"index": 1, "group": "Power", "key": "temp_c", "label": "Driver Temp",
         "type": "int", "unit": "C", "value": "68", "fault": False, "warn": True},
        {"index": 2, "group": "Switches", "key": "limit_top", "label": "Top Limit",
         "type": "bool", "unit": "", "value": "0", "fault": False, "warn": False},
    ],
}

# GET /api/params mock (PARAM v1)
_CAPI_PARAMS = {
    "PERI": [
        {"index": 0, "group": "Motion", "key": "max_speed", "label": "Max Speed",
         "type": "int", "readonly": False, "admin": False, "rebootRequired": False,
         "min": 10, "max": 100, "optCount": 0, "value": "80", "options": []},
        {"index": 1, "group": "Motion", "key": "auto_home", "label": "Home on Boot",
         "type": "bool", "readonly": False, "admin": False, "rebootRequired": False,
         "min": None, "max": None, "optCount": 0, "value": "1", "options": []},
        {"index": 2, "group": "Safety", "key": "mode", "label": "Drive Mode",
         "type": "enum", "readonly": False, "admin": False, "rebootRequired": True,
         "min": None, "max": None, "optCount": 3, "value": "normal", "options": ["slow", "normal", "fast"]},
        {"index": 3, "group": "System", "key": "hw_rev", "label": "Board Rev",
         "type": "str", "readonly": True, "admin": True, "rebootRequired": False,
         "min": None, "max": None, "optCount": 0, "value": "rev-b", "options": []},
    ],
}
_capi_param_seq = {"n": 1}
_capi_param_op = {}


def _telem_json():
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "TELEM" for c in b["caps"]):
            continue
        chs = _CAPI_TELEM.get(b["id"], [])
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False,
            "faults": sum(1 for c in chs if c["fault"]),
            "warnings": sum(1 for c in chs if c["warn"]),
            "channels": chs,
        })
    return {"boards": boards}


def _params_json():
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "PARAM" for c in b["caps"]):
            continue
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "unsaved": bool(b.get("unsaved", False)),
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False,
            "lastOp": _capi_param_op.get(b["id"], {"seq": 0, "ok": True, "reason": "", "error": ""}),
            "params": _CAPI_PARAMS.get(b["id"], []),
        })
    return {"boards": boards}


# GET /api/servos (servos_json.h): Amidala's own servo outputs + registered
# CAPI boards that declare SERVO.
def _mk_sv(idx, ch, grp, lbl, closed, op, spd, accel=None, panel=True, managed=False, ro=None):
    return {"index": idx, "channel": ch, "group": grp, "label": lbl,
            "closed": closed, "open": op, "speed": spd, "accel": accel,
            "panel": panel, "managed": managed, "state": "idle", "readonly": list(ro or [])}

_CAPI_SERVOS = {
    "ASTRO": [
        _mk_sv(0, "P1", "Dome/Panels", "Door 4 (P4)", 1100, 1900, 150, ro=["ACCEL", "LABEL", "GROUP"]),
        _mk_sv(1, "P2", "Dome/Panels", "Door 3 (P3)", 1100, 1900, 150, ro=["ACCEL", "LABEL", "GROUP"]),
        _mk_sv(2, "P3", "Dome/Panels", "Door 2 (P2)", 1100, 1900, 150, ro=["ACCEL"]),
        _mk_sv(3, "P4", "Dome/Panels", "Door 1 (P1)", 1100, 1900, 150, ro=["ACCEL"]),
        _mk_sv(4, "P5", "Dome/Panels", "Door 5 (P7)", 1100, 1900, 150, ro=["ACCEL"]),
        _mk_sv(5, "P6", "Dome/Panels", "Door 9 (P10)", 1100, 1900, 150, ro=["ACCEL"]),
        _mk_sv(6, "P7", "Dome/Panels", "Mini Door 2 (P11)", 1100, 1900, 150, ro=["ACCEL"]),
        _mk_sv(7, "P8", "Dome/Panels", "Mini PSI Door (P13)", 1100, 1900, 150, ro=["ACCEL"]),
        _mk_sv(8, "P9", "Dome/Pie Panels", "Pie Panel 1 (PP1)", 1050, 1850, 150, ro=["ACCEL"]),
        _mk_sv(9, "P10", "Dome/Pie Panels", "Pie Panel 2 (PP2)", 1050, 1850, 150, ro=["ACCEL"]),
        _mk_sv(10, "P11", "Dome/Pie Panels", "Pie Panel 3 (PP5)", 1050, 1850, 150, ro=["ACCEL"]),
        _mk_sv(11, "P12", "Dome/Pie Panels", "Pie Panel 4 (PP6)", 1050, 1850, 150, ro=["ACCEL"]),
        _mk_sv(12, "P13", "Dome/Pie Panels", "Dome Top Panel", 1080, 1880, 150, ro=["ACCEL"]),
        _mk_sv(13, "P17", "Dome/Holos", "Front Holo Horizontal", 1200, 1800, 150, panel=False, managed=True, ro=["ACCEL"]),
        _mk_sv(14, "P18", "Dome/Holos", "Front Holo Vertical", 1200, 1800, 150, panel=False, managed=True, ro=["ACCEL"]),
        _mk_sv(15, "P19", "Dome/Holos", "Top Holo Horizontal", 1200, 1800, 150, panel=False, managed=True, ro=["ACCEL"]),
        _mk_sv(16, "P20", "Dome/Holos", "Top Holo Vertical", 1200, 1800, 150, panel=False, managed=True, ro=["ACCEL"]),
        _mk_sv(17, "P21", "Dome/Holos", "Rear Holo Vertical", 1200, 1800, 150, panel=False, managed=True, ro=["ACCEL"]),
        _mk_sv(18, "P22", "Dome/Holos", "Rear Holo Horizontal", 1200, 1800, 150, panel=False, managed=True, ro=["ACCEL"]),
    ],
    "BODY": [
        _mk_sv(0, "M0", "Body/Doors", "Left door", 1000, 1950, 420, accel=12),
        _mk_sv(1, "M1", "Body/Doors", "Right door", 1000, 1950, 420, accel=12),
        _mk_sv(2, "M2", "Body/Doors", "CBI door", 1050, 1850, 380, accel=10),
        _mk_sv(3, "M3", "Body/Doors", "Data panel door", 1100, 1880, 380, accel=10),
        _mk_sv(4, "M4", "Body/Arms", "Bottom utility arm", 1050, 1980, 500, accel=None),
        _mk_sv(5, "M5", "Body/Arms", "Top utility arm", 1050, 1980, 500, accel=None),
    ],
}
_capi_servo_seq = {"n": 1}
_capi_servo_op = {}

# GET /api/axes mock (AXIS v1)
_CAPI_AXES = {
    "PERI": [
        {"index": 0, "group": "Head/Periscope", "label": "Lift", "unit": "pct",
         "min": 0, "max": 100, "pos": 0, "state": "idle",
         "canHome": True, "canRel": True, "canVel": False, "wraps": False, "managed": False},
        {"index": 1, "group": "Head/Periscope", "label": "Rotation", "unit": "deg",
         "min": 0, "max": 360, "pos": 0, "state": "idle",
         "canHome": True, "canRel": True, "canVel": True, "wraps": True, "managed": False},
    ],
}
_capi_axis_seq = {"n": 1}
_capi_axis_op = {}


def _axes_json():
    stopped = bool(_can_safety["estop"] or _dps["powerstop"]["active"])
    reason = "Emergency stop is active" if _can_safety["estop"] else ("Power stop is active" if _dps["powerstop"]["active"] else "")
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "AXIS" for c in b["caps"]):
            continue
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False,
            "lastOp": _capi_axis_op.get(b["id"], {"seq": 0, "ok": True, "reason": "", "error": ""}),
            "axes": _CAPI_AXES.get(b["id"], []),
        })
    return {"stopped": stopped, "stop_reason": reason, "boards": boards}


# GET /api/lights mock (LIGHT v1)
_CAPI_LIGHTS = {
    "PERI": [
        {"index": 0, "group": "Head/Periscope", "label": "Top Ring", "state": "on",
         "brightness": 80, "color": "0A84FF", "mode": 0, "modeCount": 4,
         "canPower": True, "canBright": True, "canColor": True, "canMode": True, "canRandom": True,
         "modes": [{"index": 0, "label": "Solid"}, {"index": 1, "label": "Scan"},
                   {"index": 2, "label": "Pulse"}, {"index": 3, "label": "Alert"}]},
        {"index": 1, "group": "Head/Periscope", "label": "Side Strips", "state": "on",
         "brightness": 65, "color": "FFFFFF", "mode": 1, "modeCount": 2,
         "canPower": True, "canBright": True, "canColor": True, "canMode": True, "canRandom": False,
         "modes": [{"index": 0, "label": "Steady"}, {"index": 1, "label": "Chase"}]},
        {"index": 2, "group": "Head/Periscope", "label": "Front Beacon", "state": "off",
         "brightness": 100, "color": None, "mode": None, "modeCount": 0,
         "canPower": True, "canBright": True, "canColor": False, "canMode": False, "canRandom": False,
         "modes": []},
    ],
}
_capi_light_seq = {"n": 1}
_capi_light_op = {}


def _lights_json():
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "LIGHT" for c in b["caps"]):
            continue
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False,
            "lastOp": _capi_light_op.get(b["id"], {"seq": 0, "ok": True, "reason": "", "error": ""}),
            "zones": _CAPI_LIGHTS.get(b["id"], []),
        })
    return {"boards": boards}


# GET /api/telem mock (TELEM v1)
_CAPI_TELEM = {
    "PERI": [
        {"index": 0, "group": "Power", "key": "rail_v", "label": "Rail Voltage",
         "type": "dec", "unit": "V", "value": "12.4", "fault": False, "warn": False},
        {"index": 1, "group": "Power", "key": "temp_c", "label": "Driver Temp",
         "type": "int", "unit": "C", "value": "68", "fault": False, "warn": True},
        {"index": 2, "group": "Switches", "key": "limit_top", "label": "Top Limit",
         "type": "bool", "unit": "", "value": "0", "fault": False, "warn": False},
    ],
}

# GET /api/params mock (PARAM v1)
_CAPI_PARAMS = {
    "PERI": [
        {"index": 0, "group": "Motion", "key": "max_speed", "label": "Max Speed",
         "type": "int", "readonly": False, "admin": False, "rebootRequired": False,
         "min": 10, "max": 100, "optCount": 0, "value": "80", "options": []},
        {"index": 1, "group": "Motion", "key": "auto_home", "label": "Home on Boot",
         "type": "bool", "readonly": False, "admin": False, "rebootRequired": False,
         "min": None, "max": None, "optCount": 0, "value": "1", "options": []},
        {"index": 2, "group": "Safety", "key": "mode", "label": "Drive Mode",
         "type": "enum", "readonly": False, "admin": False, "rebootRequired": True,
         "min": None, "max": None, "optCount": 3, "value": "normal", "options": ["slow", "normal", "fast"]},
        {"index": 3, "group": "System", "key": "hw_rev", "label": "Board Rev",
         "type": "str", "readonly": True, "admin": True, "rebootRequired": False,
         "min": None, "max": None, "optCount": 0, "value": "rev-b", "options": []},
    ],
}
_capi_param_seq = {"n": 1}
_capi_param_op = {}


def _telem_json():
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "TELEM" for c in b["caps"]):
            continue
        chs = _CAPI_TELEM.get(b["id"], [])
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False,
            "faults": sum(1 for c in chs if c["fault"]),
            "warnings": sum(1 for c in chs if c["warn"]),
            "channels": chs,
        })
    return {"boards": boards}


def _params_json():
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "PARAM" for c in b["caps"]):
            continue
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "unsaved": bool(b.get("unsaved", False)),
            "link": b["link"], "node": b["node"],
            "loaded": True, "loading": False,
            "lastOp": _capi_param_op.get(b["id"], {"seq": 0, "ok": True, "reason": "", "error": ""}),
            "params": _CAPI_PARAMS.get(b["id"], []),
        })
    return {"boards": boards}

# /servos.txt store mock (#359 part 2)
_servos_store = {
    "overrides": {
        ("AMIDALA", 3): {"group": "Dome/Periscope", "label": "Periscope Lift"},
    },
    "manual": [
        {"id": 1, "kind": "maestro", "board": "Maestro", "device": None,
         "channel_num": 0, "channel": "CH0", "group": "Body/Arms",
         "label": "Upper Utility Arm", "closed": 1000, "open": 2000, "speed": 500},
        {"id": 2, "kind": "other", "board": "Periscope", "device": None,
         "channel_num": 0, "channel": "S1", "group": "Dome/Periscope",
         "label": "Dish Rotate", "closed": 1100, "open": 1900, "speed": 400},
        # A MaestroCAN whose Maestro (a Mini 12) hasn't the channel.
        {"id": 4, "kind": "bridge_maestro", "board": "maestro12-7F3A", "device": None,
         "channel_num": 14, "channel": "CH14", "group": "Body/Arms",
         "label": "Interface Arm", "closed": 1000, "open": 2000, "speed": 600},
        # A Maestro behind a DroidCANBridge (on --v2, with CAN on; the
        # sample bus has two bridges labelled body-maestro).
        {"id": 3, "kind": "bridge_maestro", "board": "body-maestro", "device": None,
         "channel_num": 2, "channel": "CH2", "group": "Body/Arms",
         "label": "Gripper Arm", "closed": 1000, "open": 2000, "speed": 600},
    ],
    "groups": [
        {"name": "Pie Panels", "members": [
            {"kind": "capi", "board": "ASTRO", "id": 8, "invert": False},
            {"kind": "capi", "board": "ASTRO", "id": 9, "invert": False},
            {"kind": "capi", "board": "ASTRO", "id": 10, "invert": False},
            {"kind": "capi", "board": "ASTRO", "id": 11, "invert": False},
        ]},
        {"name": "Lower Panels", "members": [
            {"kind": "capi", "board": "ASTRO", "id": 0, "invert": False},
            {"kind": "capi", "board": "ASTRO", "id": 1, "invert": False},
            {"kind": "capi", "board": "ASTRO", "id": 2, "invert": False},
            {"kind": "capi", "board": "ASTRO", "id": 3, "invert": False},
        ]},
        {"name": "Utility Arms", "members": [
            {"kind": "capi", "board": "BODY", "id": 4, "invert": False},
            {"kind": "capi", "board": "BODY", "id": 5, "invert": False},
        ]},
        {"name": "Body Doors", "members": [
            {"kind": "capi", "board": "BODY", "id": 0, "invert": False},
            {"kind": "capi", "board": "BODY", "id": 1, "invert": False},
            {"kind": "capi", "board": "BODY", "id": 2, "invert": False},
            {"kind": "capi", "board": "BODY", "id": 3, "invert": False},
        ]},
    ],
    "next_id": 5,
}


def _fmt_member(m):
    inv = "~" if m.get("invert") else ""
    if m["kind"] == "capi":
        return f"{inv}c:{m['board']}:{m['id']}"
    if m["kind"] == "amidala":
        return f"{inv}a:{m['id']}"
    return f"{inv}m:{m['id']}"


def _parse_member_list(csv_str):
    if not csv_str:
        return None
    out = []
    seen = set()
    for raw in csv_str.split(","):
        tok = raw.strip()
        if not tok:
            return None
        inv = tok.startswith("~")
        if inv:
            tok = tok[1:]
        if tok.startswith("c:"):
            parts = tok[2:].split(":")
            if len(parts) != 2 or not parts[0] or not parts[1].isdigit():
                return None
            idx = int(parts[1])
            if idx < 0 or idx > 254:
                return None
            m = {"kind": "capi", "board": parts[0], "id": idx, "invert": inv}
            key = ("capi", parts[0], idx)
        elif tok.startswith("a:") and tok[2:].isdigit():
            idx = int(tok[2:])
            if idx < 0 or idx > 254:
                return None
            m = {"kind": "amidala", "board": "", "id": idx, "invert": inv}
            key = ("amidala", "", idx)
        elif tok.startswith("m:") and tok[2:].isdigit():
            mid = int(tok[2:])
            if mid < 1 or mid > 65535:
                return None
            m = {"kind": "manual", "board": "", "id": mid, "invert": inv}
            key = ("manual", "", mid)
        else:
            return None
        if key in seen or len(out) >= 24:
            return None
        seen.add(key)
        out.append(m)
    return out if out else None


_MAESTRO_KINDS = ("maestro", "wcb_maestro", "bridge_maestro")


# bridge_slots.h's kMaestroModels: a MaestroCAN's name gives its Maestro's size.
_MAESTROCAN_CHANNELS = {"com.punderworks.maestrocan.micro6": 6, "com.punderworks.maestrocan.mini12": 12,
                        "com.punderworks.maestrocan.mini18": 18, "com.punderworks.maestrocan.mini24": 24}


def _servo_bridges():
    """The online bridges' labels, once each ignoring case (servos_json.h's
    "bridges"), and the online labels two bridges share."""
    out, seen, dup = [], {}, set()
    net = _network_json()
    for n in net.get("nodes", []):
        b = n.get("bridge") or {}
        if not n.get("online") or b.get("info") != "known" or not b.get("label"):
            continue
        key = b["label"].lower()
        if key in seen:
            dup.add(key)
            continue
        seen[key] = True
        out.append({"label": b["label"], "maestro": b.get("profile_id") in (0, 3), "shared": False,
                    "channels": _MAESTROCAN_CHANNELS.get(n.get("name"), 0)})
    for b in out:
        b["shared"] = b["label"].lower() in dup
    return out, dup


def _serialize_servos_txt():
    lines = ["# Amidala servos (/servos.txt)"]
    for (board, idx), ov in sorted(_servos_store["overrides"].items()):
        lines.append(f"override={board}|{idx}|{ov['group']}|{ov['label']}")
    for m in _servos_store["manual"]:
        dev = "" if m["device"] is None else str(m["device"])
        ch = str(m["channel_num"]) if m["kind"] in _MAESTRO_KINDS else m["channel"]
        lines.append(f"servo={m['id']}|{m['kind']}|{m['board']}|{dev}|{ch}|{m['group']}|{m['label']}|{m['closed']}|{m['open']}|{m['speed']}")
    for g in _servos_store.get("groups", []):
        ms = ",".join(_fmt_member(m) for m in g["members"])
        lines.append(f"group={g['name']}|{ms}")
    return "\n".join(lines) + "\n"


def _check_servos_txt(text):
    if len(text.encode("utf-8", "replace")) > 64 * 1024:
        return {"ok": False, "canForce": False, "tooBig": True, "outOfMemory": False,
                "settings": 0, "accepted": 0, "problemCount": 0, "problems": []}
    settings = accepted = problem_count = 0
    problems = []
    for lineno, raw in enumerate(text.splitlines(), 1):
        s = raw.lstrip(" \t")
        if not s or s.startswith("#"):
            continue
        settings += 1
        good = False
        why = "rejected"
        if len(raw) > 384:
            why = "tooLong"
        elif raw.startswith("override="):
            parts = raw[9:].split("|")
            if len(parts) == 4 and parts[0] and parts[1].isdigit() and 0 <= int(parts[1]) <= 254 and (parts[2] or parts[3]):
                good = True
        elif raw.startswith("servo="):
            parts = raw[6:].split("|")
            if len(parts) == 10 and parts[0].isdigit() and int(parts[0]) >= 1 and parts[1] in ("maestro", "wcb_maestro", "bridge_maestro", "other") and parts[2] and parts[6]:
                if parts[7].isdigit() and parts[8].isdigit() and parts[9].isdigit():
                    good = True
        elif raw.startswith("group="):
            parts = raw[6:].split("|")
            if len(parts) == 2 and 1 <= len(parts[0]) <= 28 and _parse_member_list(parts[1]):
                good = True
        if good:
            accepted += 1
        else:
            problem_count += 1
            if len(problems) < 20:
                problems.append({"line": lineno, "why": why, "text": raw[:47]})
    return {"ok": settings > 0 and problem_count == 0, "canForce": accepted > 0,
            "tooBig": False, "outOfMemory": False, "settings": settings,
            "accepted": accepted, "problemCount": problem_count, "problems": problems}


def _load_servos_txt(text):
    _servos_store["overrides"].clear()
    _servos_store["manual"].clear()
    _servos_store["groups"] = []
    max_id = 0
    for raw in text.splitlines():
        s = raw.lstrip(" \t")
        if not s or s.startswith("#") or len(raw) > 384:
            continue
        if raw.startswith("group="):
            parts = raw[6:].split("|")
            if len(parts) == 2 and 1 <= len(parts[0]) <= 28:
                ml = _parse_member_list(parts[1])
                if ml:
                    _servos_store["groups"] = [g for g in _servos_store["groups"] if g["name"].lower() != parts[0].lower()]
                    _servos_store["groups"].append({"name": parts[0], "members": ml})
            continue
        if raw.startswith("override="):
            parts = raw[9:].split("|")
            if len(parts) == 4 and parts[0] and parts[1].isdigit() and (parts[2] or parts[3]):
                _servos_store["overrides"][(parts[0], int(parts[1]))] = {"group": parts[2], "label": parts[3]}
        elif raw.startswith("servo="):
            parts = raw[6:].split("|")
            if len(parts) == 10 and parts[0].isdigit() and parts[1] in ("maestro", "wcb_maestro", "bridge_maestro", "other") and parts[2] and parts[6]:
                sid = int(parts[0])
                max_id = max(max_id, sid)
                dev = int(parts[3]) if parts[3].isdigit() else None
                is_m = parts[1] in _MAESTRO_KINDS
                ch_num = int(parts[4]) if (is_m and parts[4].isdigit()) else 0
                ch_txt = f"CH{ch_num}" if is_m else parts[4]
                _servos_store["manual"].append({
                    "id": sid, "kind": parts[1], "board": parts[2], "device": dev,
                    "channel_num": ch_num, "channel": ch_txt, "group": parts[5],
                    "label": parts[6], "closed": int(parts[7]), "open": int(parts[8]), "speed": int(parts[9]),
                })
    _servos_store["next_id"] = max_id + 1


_servos_files = {"current": _serialize_servos_txt(), "previous": None}


def _servos_json():
    stopped = bool(_can_safety["estop"] or _dps["powerstop"]["active"])
    why = "Emergency stop is active" if _can_safety["estop"] else ("A power stop is active" if _dps["powerstop"]["active"] else "")
    owners = {0: "Drive right", 1: "Drive left", 2: "Drive throttle"}
    amidala = []
    sv_src = _config["servos"] or [{"min": 0, "max": 180, "n": 90, "d": 4, "t": 0, "sp": 50, "r": 0} for _ in range(4)]
    for i, sv in enumerate(sv_src):
        ch_lbl = "Servo %d" % (i + 1)
        ov = _servos_store["overrides"].get(("AMIDALA", i))
        lbl_ov = bool(ov and ov["label"])
        grp_ov = bool(ov and ov["group"])
        amidala.append({
            "index": i,
            "channel": ch_lbl,
            "label": ov["label"] if lbl_ov else ch_lbl,
            "group": ov["group"] if grp_ov else "Amidala/Outputs",
            "orig_label": ch_lbl,
            "orig_group": "Amidala/Outputs",
            "label_override": lbl_ov,
            "group_override": grp_ov,
            "owner": owners.get(i, ""),
            "min": sv["min"], "max": sv["max"], "n": sv["n"], "d": sv["d"],
            "t": sv["t"], "sp": sv["sp"], "r": bool(sv["r"]),
        })
    boards = []
    for b in _CAPI_BOARDS:
        if b["id"] not in _capi["registered"]:
            continue
        if b["link"] == "can" and _config.get("can") != "y":
            continue
        if not any(c["name"] == "SERVO" for c in b["caps"]):
            continue
        last_op = _capi_servo_op.get(b["id"], {"seq": 0, "ok": True, "reason": "", "error": ""})
        b_servos = []
        for s in _CAPI_SERVOS.get(b["id"], []):
            ov = _servos_store["overrides"].get((b["id"], s["index"]))
            lbl_ov = bool(ov and ov["label"])
            grp_ov = bool(ov and ov["group"])
            row = dict(s)
            row["orig_label"] = s["label"]
            row["orig_group"] = s["group"]
            row["label_override"] = lbl_ov
            row["group_override"] = grp_ov
            if lbl_ov:
                row["label"] = ov["label"]
            if grp_ov:
                row["group"] = ov["group"]
            b_servos.append(row)
        boards.append({
            "id": b["id"], "name": b["name"], "status": b["status"],
            "link": b["link"], "node": b["node"], "unsaved": b["unsaved"],
            "loaded": True, "loading": False, "lastOp": last_op,
            "servos": b_servos,
        })
    return {
        "stopped": stopped, "stop_reason": why,
        "minpulse": int(_config.get("minpulse", 1000)),
        "maxpulse": int(_config.get("maxpulse", 2000)),
        "maestro_ready": _config.get("maestroport", "none") != "none",
        "maestro_dev": int(_config.get("maestrodev", 12)),
        "wcb_ready": _config.get("wcbenable", "n") == "y",
        "has_can": _BOARD["board_rev"].startswith("2"),
        "can_ready": _BOARD["board_rev"].startswith("2") and _config.get("can") == "y",
        "bridges": _servo_bridges()[0],
        "amidala": amidala, "boards": boards, "manual": list(_servos_store["manual"]),
        "groups": list(_servos_store.get("groups", [])),
    }


# GET /api/network (network_json.h): V2 boards only. Two sample boards on
# the bus while CAN is on.
# Firmware updates over CAN (can_update.h): a staged image and a simulated
# update that walks the Updater's states on a timer.
# The CAN motion permit (can_safety.h): everything stops on an e-stop.
_can_safety = {"estop": False}
# What Amidala has sent each bridge (can_bridge_sender.h's Stats), by node.
_bridge_sent = {72: {"sent": 12, "bytes": 84, "refused": 1, "received": 9}}

_can_update = {"image": None, "target": 0, "started": 0.0, "result": "none"}


def _can_update_json():
    u = _can_update
    st, busy, sent = "idle", False, 0
    size = u["image"]["size"] if u["image"] else 0
    if u["started"]:
        t = time.time() - u["started"]
        steps = [(1, "starting"), (11, "sending"), (14, "restarting"), (15, "checking version"), (25, "confirming")]
        st = "done"
        for end, name in steps:
            if t < end:
                st = name
                break
        busy = st != "done"
        sent = size if t >= 11 else (int(size * (t - 1) / 10) if t > 1 else 0)
        if st == "done":
            u["result"] = "updated"
    return {"busy": busy, "state": st, "result": u["result"] if not busy else "none",
            "target": u["target"], "sent": sent, "size": size, "handed_off": False, "refusal": "",
            "image": u["image"]}


_wcan_key = None  # WirelessCAN key, "in flash": never in _config or a response but generate's


def _wireless_live(w, can_on):
    """What the air is doing (wireless_can_plan.h): running once CAN is on
    and the network ID and key are set, else why it waits."""
    w.update({"state": "off", "hold": "", "error": ""})
    if not w["enabled"]:
        return
    hold = ("CAN is off" if not can_on else "no network ID" if not w["net"]
            else "no network key" if not w["key_set"] else "")
    if hold:
        w["hold"] = hold
        return
    w.update({"state": "running", "mac": "7C:DF:A1:0B:22:5E",
              "stats": {"to_air": 812, "from_air": 1290, "tx_failed": 3, "rejected": 0, "dropped": 0,
                        "refused": 0, "loop_suspect": 0, "stack_free": 2680},
              "peers": [{"mac": "34:85:18:6A:01:C4", "role": "node", "node": 42, "rssi": -58,
                         "online": True, "heard_ms": 40, "lost": 0},
                        {"mac": "34:85:18:6A:0F:10", "role": "node", "node": 43, "rssi": -71,
                         "online": True, "heard_ms": 210, "lost": 12},
                        {"mac": "F4:12:FA:30:9B:02", "role": "monitor", "node": 0, "rssi": -83,
                         "online": False, "heard_ms": 65535, "lost": 0}]})


def _network_json():
    if not _BOARD["board_rev"].startswith("2"):
        return {"available": False}
    on = _config.get("can") == "y"
    node = int(_config.get("cannode", 10))
    d = {"available": True, "enabled": on, "node": node,
         "self": {"state": "online" if on else "off", "id": node if on else 0},
         "bus": {"state": "running" if on else "off"}, "nodes": [],
         "wireless": {"enabled": _config.get("wcanenable") == "y", "mode": _config.get("wcanmode", "gateway"),
                      "net": _config.get("wcannet", ""), "key_set": _wcan_key is not None,
                      "wcb": _config.get("wcbenable") == "y",
                      # the mock's WCB never "joins", so nothing waits for a restart
                      "wcb_running": False}}
    _wireless_live(d["wireless"], on)
    if on:
        d["bus"].update({"tx": 1834, "rx": 5210, "tx_failed": 0, "bus_off": 0, "tec": 0, "rec": 0})
        d["nodes"] = [
            {"id": 30, "online": True, "health": "ok", "mode": "operational", "uptime_s": 7380,
             "info": "known", "name": "com.punderworks.body", "sw": "0.3", "vcs": "9f2c11ab", "hw": "1.0"},
            {"id": 61, "online": True, "health": "warning", "mode": "operational", "uptime_s": 7395,
             "info": "known", "name": "com.punderworks.droidpowersense", "sw": "1.2", "vcs": "1a2b3c4d", "hw": "1.1"},
            {"id": 62, "online": False, "health": "ok", "mode": "operational", "uptime_s": 120,
             "info": "none"},
        ]
        # DroidCANBridge boards (can_bridges.h): two labelled, one whose
        # label clashes with another, one still being read, and one in its
        # bootloader (sw 0.0, maintenance mode). Node 50 is Vocalizer CAN,
        # which shows the bus a one-port bridge too (the droid's one vocalizer).
        bridge = {"online": True, "health": "ok", "mode": "operational", "uptime_s": 7370,
                  "info": "known", "name": "com.punderworks.droidcanbridge", "sw": "1.0", "vcs": "5696be10", "hw": "1.0"}
        for nid, b in [
            (72, {"info": "known", "label": "dome-front-psi", "profile": "PSI Pro", "profile_id": 2,
                  "baud": 2400, "format": "8N1", "host": node, "shares": 0}),
            (73, {"info": "known", "label": "body-maestro", "profile": "Maestro", "profile_id": 3,
                  "baud": 9600, "format": "8N1", "host": 0, "shares": 76}),
            (50, {"info": "known", "label": "vocalizer", "profile": "HCR Vocalizer", "profile_id": 4,
                  "baud": 9600, "format": "8N1", "host": 0, "shares": 0}),
            (75, {"info": "asking"}),
            (77, {"info": "bootloader"}),
            (76, {"info": "known", "label": "Body-Maestro", "profile": "Maestro", "profile_id": 3,
                  "baud": 9600, "format": "8N1", "host": 0, "shares": 73}),
            # MaestroCAN: a one-port bridge in 100-119, named by its Maestro's size.
            (104, {"info": "known", "label": "maestro12-7F3A", "profile": "Maestro", "profile_id": 3,
                   "baud": 9600, "format": "8N1", "host": 0, "shares": 0}),
        ]:
            if b["info"] == "known":
                st = _bridge_sent.get(nid, {"sent": 0, "bytes": 0, "refused": 0, "received": 0})
                b = dict(b, amidala=dict(st, claimed=bool(st["sent"]) or b.get("host") == node))
            n = dict(bridge, id=nid, bridge=b)
            if nid == 50:
                n.update(name="com.punderworks.vocalizercan", sw="1.0", vcs="0c4e7a21")
            if nid == 104:
                n.update(name="com.punderworks.maestrocan.mini12")
            if b["info"] == "bootloader":
                n.update(sw="0.0", mode="maintenance", health="warning", uptime_s=40)
            d["nodes"].append(n)
        d["nodes"].sort(key=lambda n: n["id"])  # network_json.h lists by ID
    img = _can_update["image"]
    for n in d["nodes"]:
        n["fits"] = bool(img and n.get("name") == img["board"] and n.get("hw", "").startswith("1."))
    d["update"] = _can_update_json()
    d["routes"] = [_config.get("canroute%d" % i, "") for i in range(1, 9)]
    if on:
        stopped = ["drive", "dome", "body", "other"] if _can_safety["estop"] else []
        d["safety"] = {"stopped": stopped, "reason": "e-stop" if stopped else "none",
                       "timeout_ms": 500, "sent": 7380, "failed": 0}
    return d


# The HCR's WAV list (GET /api/hcr/wavs, include/hcr_wavs_json.h): what a
# vocalizer v7 card might hold, read in full.
_HCR_WAVS = [
    (1, 1180, "0001 scream.wav"), (2, 2650, "0002 happy whistle.wav"),
    (3, 830, "0003 beep.wav"), (12, 4210, "0012 cantina band intro.wav"),
    (40, 65300, "0040 imperial march (long version).wav"), (41, -1, "0041 broken header.wav"),
]


def _hcr_wavs_json():
    if _config.get("audiohw") != "hcr":
        return {"available": False, "state": "idle", "truncated": False, "count": 0, "wavs": []}
    wavs = [{"n": n, "ms": ms, "name": name} for n, ms, name in _HCR_WAVS]
    return {"available": True, "state": "done", "truncated": False, "count": len(wavs), "wavs": wavs}


def _sound_upload_refusal(folder, filename, replace):
    """sound_upload.h's checks, enough to try the Sounds page's upload."""
    bad = lambda n: n.startswith(".") or re.search(r'[\x00-\x1f/\\:*?"<>|]', n) or n.endswith((".", " "))
    if folder and (bad(folder) or len(folder) > 31):
        return "Give the folder a name a card can hold."
    m = re.match(r"^(.*)\.(mp3|wav)$", filename, re.I)
    if not m:
        return "Only MP3 and WAV files can be sounds."
    if not m.group(1) or bad(m.group(1)) or len(m.group(1)) > 47:
        return "That name can't be a sound's name."
    if not replace and any(f.lower() == folder.lower() and n.lower() == m.group(1).lower()
                           for f, n, _, _ in _MOCK_SOUNDS):
        return "There's already a sound by that name."
    return None


def _folder_named(name):
    return next((f for f in _MOCK_FOLDERS if f.lower() == name.lower()), None)


def _sound_organize(path, params):
    """sound_organize.h, enough to try the Sounds page's organizing."""
    if _BOARD["board"] != "V2":
        return "This board has no audio output of its own."
    if path == "/api/sounds/folder":
        name = params.get("name", "")
        if not name or name.startswith(".") or re.search(r'[\x00-\x1f/\\:*?"<>|]', name) or len(name) > 31:
            return "That can't be a folder's name."
        if _folder_named(name):
            return "There's already a folder by that name."
        _MOCK_FOLDERS.append(name)
        print(f"  SOUND   new folder {name}")
        return None
    if path == "/api/sounds/folder/delete":
        f = _folder_named(params.get("name", ""))
        if not f:
            return "No folder by that name: rescan the card?"
        if any(s[0].lower() == f.lower() for s in _MOCK_SOUNDS):
            return "Move the folder's sounds out first."
        _MOCK_FOLDERS.remove(f)
        print(f"  SOUND   deleted folder {f}")
        return None
    ref, to = params.get("ref", ""), params.get("to", "")
    folder, _, name = ref.rpartition("/")
    i = next((k for k, s in enumerate(_MOCK_SOUNDS)
              if s[0].lower() == folder.lower() and s[1].lower() == name.lower()), None)
    if i is None:
        return "No sound by that name: rescan the card?"
    if to:
        to = _folder_named(to)
        if not to:
            return "No folder by that name: rescan the card?"
    if folder.lower() == to.lower():
        return None
    if any(s[0].lower() == to.lower() and s[1].lower() == name.lower() for s in _MOCK_SOUNDS):
        return "There's already a sound by that name there."
    _MOCK_SOUNDS[i] = (to,) + _MOCK_SOUNDS[i][1:]
    _MOCK_SOUNDS.sort(key=lambda s: (s[0].lower(), s[1].lower()))
    print(f"  SOUND   moved {ref} to {to or '/sounds'}")
    return None


def _sounds_json():
    if _BOARD["board"] != "V2":
        return {"available": False, "root": "/sounds", "count": 0, "skipped": 0, "sounds": []}
    for f, _, _, _ in _MOCK_SOUNDS:
        if f and f.lower() not in [x.lower() for x in _MOCK_FOLDERS]:
            _MOCK_FOLDERS.append(f)
    _MOCK_FOLDERS.sort(key=str.lower)
    return {"available": True, "root": "/sounds", "count": len(_MOCK_SOUNDS), "skipped": 0,
            "folders": list(_MOCK_FOLDERS),
            "sounds": [{"folder": f, "name": n, "format": fmt, "bytes": b,
                        "duration_ms": _MOCK_SOUND_DUR_MS.get((f + "/" if f else "") + n)}
                       for f, n, fmt, b in _MOCK_SOUNDS]}

class _Handler(SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=_WEB_DIR, **kwargs)

    def end_headers(self):
        self.send_header("Content-Security-Policy", _CSP)
        # The firmware inlines every asset, so it never serves a stale one;
        # here a browser would cache /assets/*.js by heuristic and run old
        # code against a new page. Always revalidate.
        self.send_header("Cache-Control", "no-cache")
        super().end_headers()

    # ------------------------------------------------------------------ GET --
    def do_GET(self):
        path = urlparse(self.path).path

        if path == "/api/sounds":
            self._json(_sounds_json())
            return
        if path == "/api/sounds/file":
            ref = parse_qs(urlparse(self.path).query).get("ref", [""])[0]
            folder, _, name = ref.rpartition("/")
            hit = next((s for s in _MOCK_SOUNDS if s[0].lower() == folder.lower() and s[1].lower() == name.lower()), None)
            if not hit:
                self._text("sound not found", status=404)
                return
            dur = _MOCK_SOUND_DUR_MS.get((hit[0] + "/" if hit[0] else "") + hit[1], 1200)
            wav = _mock_wav_bytes(dur)
            self.send_response(200)
            self.send_header("Content-Type", "audio/wav")
            self.send_header("Content-Length", str(len(wav)))
            self.end_headers()
            self.wfile.write(wav)
            return
        if path == "/api/hcr/wavs":
            self._json(_hcr_wavs_json())
            return
        if path == "/api/network":
            self._json(_network_json())
            return
        if path == "/api/capi":
            self._json(_capi_json())
            return
        if path == "/api/capi/commands":
            self._json(_capi_commands_json())
            return
        if path == "/api/servos":
            self._json(_servos_json())
            return
        if path == "/api/axes":
            self._json(_axes_json())
            return
        if path == "/api/lights":
            self._json(_lights_json())
            return
        if path == "/api/telem":
            self._json(_telem_json())
            return
        if path == "/api/params":
            self._json(_params_json())
            return

        if path == "/api/config":
            self._json(_config_json())
            return
        if path == "/api/restartcheck":
            # AmidalaController::restartBlocked(): CAN update busy, or moving
            # (the mock droid is always still).
            if _can_update_json()["busy"]:
                self._text("a board on CAN is being updated; wait until it finishes", 409)
            else:
                self._text("OK")
            return
        if path == "/api/whatsnew":
            self._json({"version": _info["version"], "from": _whatsnew["from"] if _whatsnew["pending"] else "",
                        "pending": _whatsnew["pending"], "notes": _whatsnew["notes"]})
            return
        if path == "/api/info":
            info = dict(_info)
            info["debugmode"] = _config.get("debugmode") == "y"
            info["power_seen"] = True
            info["powerstop"] = _dps["powerstop"]["active"]
            info["poweralert"] = _dps_worst_alert()
            # A power board's port reports the "power" role (wifi_ap.cpp).
            for n in ("1", "2"):
                if "serial" + n in (_config["dpsport1"], _config["dpsport2"]):
                    info["serial" + n + "_role"] = "power"
                if _config.get("maestroport") == "serial" + n:
                    info["serial" + n + "_role"] = "maestro"
            info["main_serial_role"] = "maestro" if _config.get("maestroport") == "main" else "wcb"
            if int(_config.get("controllertype", 0)) != 1:
                info["snips_right_batt"] = None
                info["snips_left_batt"] = None
                info["snips_right_charging"] = False
                info["snips_left_charging"] = False
            self._json(info)
            return
        if path == "/api/power":
            snap = dict(_dps_snapshot())
            snap["can_available"] = _BOARD["board_rev"].startswith("2")
            if snap["can_available"]:
                bus_on = _config.get("can") == "y"
                on = _config.get("dpscan") == "y"
                snap["can"] = {"enabled": on, "bus_on": bus_on, "node": int(_config.get("cannode", 10)),
                               "state": "running" if bus_on else "off",
                               "boards": sum(1 for c in snap["circuits"] if c.get("can_node") is not None) if on else 0}
            labels = dict(zip(("serial1", "serial2"), _BOARD["serialLabels"]))
            ports = [_config["dpsport1"], _config["dpsport2"]]
            # A board on another WCB ("W2S3") goes over the mesh while WCB
            # Client runs (dps_serial_link.h's viaMesh()).
            mesh = _config.get("wcbenable") == "y" and 1 <= _config.get("wcbid", 0) <= 20

            def wcb_label(route):
                if not route:
                    return "WCB (port not set)"
                return "WCB " + route + (" over the mesh" if mesh and route.upper().startswith("W") else "")
            snap["serial_ports"] = [
                wcb_label(_config["dpswcb" + str(i + 1)]) if p == "wcb" else labels.get(p)
                for i, p in enumerate(ports)]
            snap["serial_wcb"] = [p == "wcb" for p in ports]
            # Behind a WCB, power board N is circuit N (dps_serial_link.h).
            snap["circuits"] = [dict(c, serial_slot=c["id"]) if ports[c["id"] - 1] == "wcb" else c
                                for c in snap["circuits"]]
            snap["serial_problems"] = [None, None]
            self._json(snap)
            return
        if path == "/api/power/history":
            qs = parse_qs(urlparse(self.path).query)
            cid = int(qs.get("c", ["1"])[0])
            if cid not in (1, 2):
                self._text("bad circuit", 400)
                return
            self._json(_dps_history(cid, int(qs.get("range_s", ["1800"])[0])))
            return
        if path == "/api/powerlog":
            qs = parse_qs(urlparse(self.path).query)
            if "file" in qs:
                name = qs["file"][0]
                if name not in _POWER_LOGS:
                    self._text("not found", 404)
                    return
                self._text("kind,time,uptime_s,circuit,ma_min,ma_avg,ma_max,vbat_mv,soc_pct,mw,context\n"
                           "s,2026-12-09T16:40:10Z,10.0,1,1200,1800,2600,19700,64,,\n")
                return
            on = _config.get("powerlog") == "y"
            current = "power_00004.csv" if on else ""
            self._json({"enabled": on, "interval_s": int(_config.get("powerloginterval", 10)),
                        "capped": False, "clock": True, "current": current,
                        "max_bytes": int(_config.get("powerlogmaxkb", 4096)) * 1024,
                        "used_bytes": sum(_POWER_LOGS.values()),
                        "files": [{"name": n, "size": s} for n, s in sorted(_POWER_LOGS.items(), reverse=True)]})
            return
        if path == "/power/circuit":
            self.path = "/power-circuit.html" + ("?" + urlparse(self.path).query if urlparse(self.path).query else "")
            super().do_GET()
            return
        if path == "/dev/power":
            scenario = parse_qs(urlparse(self.path).query).get("scenario", ["ok"])[0]
            _dps_scenario(scenario)
            self._text(f"power scenario: {scenario}")
            return
        if path == "/api/logs":
            qs = parse_qs(urlparse(self.path).query)
            if "file" in qs:
                self._text(_LOG_FILES.get(qs["file"][0], ""),
                           status=200 if qs["file"][0] in _LOG_FILES else 404)
                return
            active = _config.get("debugmode") == "y"
            files = [{"name": n, "size": len(c)} for n, c in _LOG_FILES.items()]
            self._json({
                "active": active,
                "current": "debug_00002.log" if active else "",
                "files": files,
            })
            return
        if path == "/api/configfile":
            if _config_files["current"] is None:
                self._text("config.txt not found", status=404)
            else:
                self._text(_config_files["current"])
            return
        if path == "/api/configfile/info":
            self._json({"current": _config_files["current"] is not None,
                        "previous": _config_files["previous"] is not None})
            return
        if path == "/api/servosfile":
            if _servos_files["current"] is None:
                self._text("servos.txt not found", status=404)
            else:
                self._text(_servos_files["current"])
            return
        if path == "/api/servosfile/info":
            self._json({"current": _servos_files["current"] is not None,
                        "previous": _servos_files["previous"] is not None})
            return
        if path == "/api/sequences":
            self._json(_sequences_json())
            return
        if path == "/api/sequences/one":
            name = parse_qs(urlparse(self.path).query).get("name", [""])[0]
            seq = next((s for s in _sequences_store if s["name"].lower() == name.lower()), None)
            if not seq:
                self._text("sequence not found", 404)
            else:
                self._json(seq)
            return
        if path == "/api/sequences/status":
            self._json(_sequences_status_json())
            return
        if path == "/api/rc/channels":
            cnt = max(6, min(12, int(_config.get("rcchn", 6))))
            active = int(_config.get("controllertype", 0)) == 3
            presets = [500, 500, 500, 500, 720, 640, 120, 500, 880, 140, 500, 840]
            chs = [{"ch": i + 1, "val": presets[i] if i < len(presets) else 500,
                    "us": 600 + (presets[i] if i < len(presets) else 500)}
                   for i in range(cnt)]
            self._json({"active": active, "signal": active, "count": cnt, "channels": chs})
            return
        if path == "/api/sequencesfile":
            if _sequences_files["current"] is None:
                self._text("sequences.txt not found", status=404)
            else:
                self._text(_sequences_files["current"])
            return
        if path == "/api/sequencesfile/info":
            self._json({"current": _sequences_files["current"] is not None,
                        "previous": _sequences_files["previous"] is not None})
            return
        if path == "/api/monitor":
            self._json(_monitor)
            return
        if path == "/api/bt/status":
            self._json({
                "connected": bool(_bt_state["addr"]),
                "addr": _bt_state["addr"],
                "scanning": _bt_state["scanning"],
                "local_addr": "AA:BB:CC:DD:EE:FF",
            })
            return
        if path == "/api/bt/results":
            self._json(_bt_state["results"])
            return
        if path == "/api/gesture/capture/status":
            if _capture_state["active"] and _capture_state["revealed"] < len(_capture_state["demo"]):
                _capture_state["revealed"] += 1
                _capture_state["seq"] = _capture_state["demo"][:_capture_state["revealed"]]
            self._json({
                "active": _capture_state["active"],
                "done":   _capture_state["done"],
                "seq":    _capture_state["seq"],
            })
            return
        if path == "/api/xbee/linkkey":
            self._json({"hex": _xbee_at_state["keyhex"],
                        "text": _link_key_text_from_hex(_xbee_at_state["keyhex"])})
            return
        if path == "/api/xbee/status":
            if _xbee_at_state["state"] == "busy":
                _xbee_at_state["busy_polls_remaining"] -= 1
                if _xbee_at_state["busy_polls_remaining"] <= 0:
                    _xbee_at_state["state"] = "done"
            cmd = _xbee_at_state["cmd"]
            if cmd == "ID":
                value = _xbee_at_state["panid"]
            elif cmd == "EE":
                value = "1" if _xbee_at_state["encrypted"] else "0"
            elif cmd == "NJ":
                value = _xbee_at_state["joinwindow"]
            else:
                value = "1" if _xbee_at_state["coordinator"] else "0"
            self._json({
                "state":  _xbee_at_state["state"],
                "status": 0,
                "value":  value,
            })
            return
        if path == "/api/periscope/seqs":
            self._json(_config.get("periscope_seqs", {}))
            return
        if path == "/api/wcb/status":
            enabled    = _config.get("wcbenable") == "y"
            configured = enabled and bool(_config.get("wcbpassword")) \
                         and _config.get("wcbquantity", 0) > 0 \
                         and 1 <= _config.get("wcbid", 0) <= 20
            # Mock server has no real mesh -- simulate a clean join once
            # configured, purely so the UI has something to preview locally.
            running = configured
            joined  = configured
            self._json({
                "enabled": enabled,
                "configured": configured,
                "running": running,
                "joined": joined,
                "neighbor_count": 1 if joined else 0,
                "device_id": _config.get("wcbid", 0),
                "quantity": _config.get("wcbquantity", 0),
                "reboot_required": False,
            })
            return

        if path == "/config/general":
            self.send_response(302)
            self.send_header("Location", "/")
            self.end_headers()
            return
        if path == "/config/dome":
            self.send_response(302)
            self.send_header("Location", "/config/drive#dome")
            self.end_headers()
            return
        if path == "/config/gadgets":
            self.path = "/config/library.html"

        # Map extension-less paths to .html (e.g. /config/drive → drive.html)
        local = os.path.join(_WEB_DIR, path.lstrip("/"))
        if not os.path.exists(local) and not os.path.splitext(path)[1]:
            candidate = local + ".html"
            if os.path.exists(candidate):
                self.path = path + ".html"

        super().do_GET()

    def _sound_upload(self, raw):
        if _BOARD["board"] != "V2":
            self._text("This board has no audio output of its own.", 409)
            return
        q = parse_qs(urlparse(self.path).query)
        folder = q.get("folder", [""])[0]
        replace = q.get("replace", [""])[0] == "1"
        m = re.search(rb'filename="([^"]*)"', raw)
        filename = m.group(1).decode(errors="replace") if m else ""
        why = _sound_upload_refusal(folder, filename, replace)
        if why:
            self._text(why, 409)
            return
        name, fmt = filename.rsplit(".", 1)
        _MOCK_SOUNDS[:] = [s for s in _MOCK_SOUNDS
                           if not (s[0].lower() == folder.lower() and s[1].lower() == name.lower())]
        _MOCK_SOUNDS.append((folder, name, fmt.lower(), len(raw)))
        _MOCK_SOUNDS.sort(key=lambda s: (s[0].lower(), s[1].lower()))
        print(f"  SOUND   uploaded {folder + '/' if folder else ''}{filename} ({len(raw)} bytes)")
        time.sleep(0.6)   # long enough to see the progress bar
        self._json(_sounds_json())

    # ----------------------------------------------------------------- POST --
    def do_DELETE(self):
        parsed = urlparse(self.path)
        if parsed.path == "/api/sequences/one":
            name = parse_qs(parsed.query).get("name", [""])[0]
            idx = next((i for i, s in enumerate(_sequences_store) if s["name"].lower() == name.lower()), -1)
            if idx < 0:
                self._text("sequence not found", 404)
                return
            _sequences_store.pop(idx)
            _sequences_files["current"] = _serialize_sequences_store() if _sequences_store else None
            self._json({"ok": True})
            return
        self._text("not found", 404)

    def do_POST(self):
        global _wcan_key
        path   = urlparse(self.path).path
        length = int(self.headers.get("Content-Length", 0))
        if path == "/api/network/image":   # a binary upload
            self.rfile.read(length)
            if _can_update_json()["busy"]:
                self._text("an update is running", 409)
                return
            _can_update["image"] = {"board": "com.punderworks.droidpowersense", "hw": "1.0-1.99",
                                    "sw": "1.3.0", "vcs": "5e6f7a8b", "size": max(length - 300, 0)}
            self._text("OK")
            return
        if path == "/api/sounds/upload":   # a multipart file upload (sound_upload.h)
            self._sound_upload(self.rfile.read(length))
            return
        body   = self.rfile.read(length).decode(errors="replace")
        if path == "/api/whatsnew/seen":
            _whatsnew["pending"] = False
            self._text("OK")
            return
        if path in ("/api/configfile", "/api/configfile/previous"):
            self._config_file_post(path, body)
            return
        if path in ("/api/servosfile", "/api/servosfile/previous"):
            self._servos_file_post(path, body)
            return
        if path in ("/api/sequencesfile", "/api/sequencesfile/previous"):
            self._sequences_file_post(path, body)
            return
        if path == "/api/sequences/one":
            seqs = _parse_sequences_text(body)
            if len(seqs) != 1:
                self._text("invalid sequence", 400)
                return
            seq = seqs[0]
            replace_name = parse_qs(urlparse(self.path).query).get("replace", [""])[0]
            target = -1
            if replace_name:
                old_idx = next((i for i, s in enumerate(_sequences_store) if s["name"].lower() == replace_name.lower()), -1)
                new_idx = next((i for i, s in enumerate(_sequences_store) if s["name"].lower() == seq["name"].lower()), -1)
                if old_idx >= 0:
                    if new_idx >= 0 and new_idx != old_idx:
                        self._text("name already exists", 409)
                        return
                    target = old_idx
            if target < 0:
                existing = next((i for i, s in enumerate(_sequences_store) if s["name"].lower() == seq["name"].lower()), -1)
                if existing >= 0:
                    target = existing
                elif len(_sequences_store) < 100:
                    _sequences_store.append(seq)
                    target = len(_sequences_store) - 1
                else:
                    self._text("maximum sequences reached", 409)
                    return
            _sequences_store[target] = seq
            _sequences_files["current"] = _serialize_sequences_store()
            self._json({"ok": True})
            return
        if path == "/api/sequences/delete":
            name = parse_qs(urlparse(self.path).query).get("name", [""])[0] or parse_qs(body).get("name", [""])[0]
            idx = next((i for i, s in enumerate(_sequences_store) if s["name"].lower() == name.lower()), -1)
            if idx < 0:
                self._text("sequence not found", 404)
                return
            _sequences_store.pop(idx)
            _sequences_files["current"] = _serialize_sequences_store() if _sequences_store else None
            self._json({"ok": True})
            return
        if path == "/api/sequences":
            rep = _check_sequences_txt(body)
            if rep["tooBig"] or rep["problemCount"] > 0:
                self._json(rep, 413 if rep["tooBig"] else 400)
                return
            if rep["settings"] == 0:
                _sequences_files["current"] = None
                _sequences_store.clear()
            else:
                _sequences_files["previous"] = _sequences_files["current"]
                _sequences_files["current"] = body
                _load_sequences_txt(body)
            print("  SEQUENCES saved")
            self._json({"ok": True})
            return
        if path == "/api/sequences/preview":
            if _can_safety["estop"] or _dps["powerstop"]["active"]:
                self._text("Emergency stop is active", 409)
                return
            seqs = _parse_sequences_text(body)
            if len(seqs) != 1 or not seqs[0]["events"]:
                self._text("invalid or empty preview sequence", 400)
                return
            _seq_run.update({"running": True, "active": seqs[0]["name"],
                             "start_ts": time.time(), "total_ms": seqs[0]["duration_ms"] or 1000,
                             "run_id": (_seq_run["run_id"] + 1) & 0xFF or 1, "last_stop": ""})
            print(f"  SEQUENCE PREVIEW {seqs[0]['name']} ({seqs[0]['duration_ms']}ms)")
            self._json({"ok": True})
            return
        if path == "/api/sequences/stop":
            _seq_run["running"] = False
            _seq_run["last_stop"] = "stopped"
            print("  SEQUENCE STOP")
            self._json({"ok": True})
            return
        params = {k: v[0] for k, v in parse_qs(body).items()}
        key    = params.get("key", "")
        value  = params.get("value", "")

        if path == "/api/sequences/run":
            if _can_safety["estop"] or _dps["powerstop"]["active"]:
                self._text("Emergency stop is active", 409)
                return
            name = params.get("name") or parse_qs(urlparse(self.path).query).get("name", [""])[0]
            seq = next((s for s in _sequences_store if s["name"].lower() == name.lower()), None)
            if not seq:
                self._text("sequence not found", 404)
                return
            _seq_run.update({"running": True, "active": seq["name"],
                             "start_ts": time.time(), "total_ms": seq["duration_ms"] or 1000,
                             "run_id": (_seq_run["run_id"] + 1) & 0xFF or 1, "last_stop": ""})
            print(f"  SEQUENCE RUN {seq['name']} ({seq['duration_ms']}ms)")
            self._json({"ok": True})
            return
        if path == "/api/sounds":   # rescan
            self._json(_sounds_json())
            return
        if path in ("/api/sounds/folder", "/api/sounds/folder/delete", "/api/sounds/move"):
            why = _sound_organize(path, params)
            if why:
                self._text(why, 409)
            else:
                self._json(_sounds_json())
            return
        if path in ("/api/sounds/play", "/api/sounds/stop"):
            if _BOARD["board"] != "V2":
                self._text("This board has no audio output of its own.", 409)
                return
            if _config.get("audiohw") != "native":
                self._text("Choose Amidala's own player as the audio board first.", 409)
                return
            if path.endswith("stop"):
                print("  SOUND   stop")
                self._text("OK")
                return
            ref = params.get("ref", "")
            refs = {(f + "/" if f else "") + n for f, n, _, _ in _MOCK_SOUNDS} | {f for f, _, _, _ in _MOCK_SOUNDS if f}
            if ref not in refs:
                self._text("No sound by that name: rescan the card?", 404)
                return
            print(f"  SOUND   play {ref}")
            _monitor["lines"].append({"t": f"sound: play {ref}", "c": "info"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/hcr/wavs":   # read the list again
            print("  HCR     WAV list refresh")
            self._json(_hcr_wavs_json())
            return
        if path == "/update":
            print(f"  OTA    {length} bytes received — simulating flash")
            _whatsnew.update(**{"from": _info["version"], "pending": True})
            _info["version"] = "1.4"
            _info["date"]    = "Jun 19 2026"
            _monitor["lines"].append({"t": "OTA: flash complete (simulated)", "c": "info"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/capi/find":
            if time.time() < _capi["rollcall_until"]:
                self._text("already looking", 409)
                return
            _capi["rollcall_until"] = time.time() + 1.5
            self._text("OK")
            return
        if path in ("/api/capi/register", "/api/capi/forget", "/api/capi/reread", "/api/capi/ping"):
            bid = parse_qs(urlparse(self.path).query).get("id", [""])[0]
            known = {b["id"] for b in _capi_json()["boards"]}
            op = path.rsplit("/", 1)[1]
            if op == "register":
                if bid not in known:
                    self._text("no board with that id", 404)
                    return
                _capi["registered"].add(bid)
            elif bid not in _capi["registered"]:
                self._text("that board isn't registered", 404)
                return
            elif op == "forget":
                _capi["registered"].discard(bid)
            self._text("OK")
            return
        if path == "/api/capi/wifiap":
            qs = parse_qs(urlparse(self.path).query)
            bid = qs.get("id", [""])[0]
            on_str = qs.get("on", [""])[0]
            if on_str not in ("1", "0", "true", "false"):
                self._text("on must be 1 or 0", 400)
                return
            on = on_str in ("1", "true")
            b = next((x for x in _CAPI_BOARDS if x["id"] == bid and bid in _capi["registered"]), None)
            if not b or not b.get("wifiAp") or not b["wifiAp"].get("controllable") or b["status"] != "reporting":
                self._text("board doesn't support Wi-Fi AP control or isn't reporting", 409)
                return
            b["wifiAp"]["known"] = True
            b["wifiAp"]["state"] = "on" if on else "off"
            b["wifiAp"]["ip"] = "192.168.4.1" if on else ""
            b["wifiAp"]["error"] = ""
            self._text("OK")
            return
        if path == "/api/capi/sys":
            qs = parse_qs(urlparse(self.path).query)
            bid = qs.get("id", [""])[0]
            op = qs.get("op", [""])[0]
            if op not in ("save", "reset", "reboot", "stop"):
                self._text("unknown system command", 400)
                return
            b = next((x for x in _CAPI_BOARDS if x["id"] == bid and bid in _capi["registered"]), None)
            if not b or not any(c["name"] == "SYS" for c in b["caps"]) or b["status"] != "reporting":
                self._text("board doesn't support system commands or isn't reporting", 409)
                return
            if op == "save":
                b["unsaved"] = False
            elif op == "reset":
                b["unsaved"] = True
            elif op == "reboot" and b.get("wifiAp"):
                b["wifiAp"]["state"] = "off"
                b["wifiAp"]["ip"] = ""
            self._text("OK")
            return
        if path.startswith("/api/axes/"):
            op = path.rsplit("/", 1)[1]
            form = parse_qs(body, keep_blank_values=True) if body else {}
            def arg(k, d=""):
                return form.get(k, parse_qs(urlparse(self.path).query, keep_blank_values=True).get(k, [d]))[0]
            bid = arg("board")
            if bid not in _capi["registered"] or bid not in _CAPI_AXES:
                self._text("board isn't ready", 409)
                return
            if op == "refresh":
                self._json({"ok": True})
                return
            if op in ("move", "rel", "home") and (_can_safety["estop"] or _dps["powerstop"]["active"]):
                self._text("Emergency stop is active", 409)
                return
            if op == "vel" and int(arg("speed", "0")) != 0 and (_can_safety["estop"] or _dps["powerstop"]["active"]):
                self._text("Emergency stop is active", 409)
                return
            seq = _capi_axis_seq["n"]; _capi_axis_seq["n"] += 1
            axes = _CAPI_AXES[bid]
            idx_s = arg("index", "*")
            targets = axes if idx_s == "*" else [a for a in axes if a["index"] == int(idx_s)]
            if not targets:
                self._text("invalid axis index", 400)
                return
            for a in targets:
                if op == "move":
                    val = max(a["min"], min(a["max"], int(arg("target", "0"))))
                    a["pos"] = val; a["state"] = "moving"
                elif op == "rel":
                    nxt = (a["pos"] or 0) + int(arg("delta", "0"))
                    if a["wraps"] and a["max"] > a["min"]:
                        span = a["max"] - a["min"]
                        nxt = a["min"] + ((nxt - a["min"]) % span)
                    else:
                        nxt = max(a["min"], min(a["max"], nxt))
                    a["pos"] = nxt; a["state"] = "moving"
                elif op == "vel":
                    a["state"] = "idle" if int(arg("speed", "0")) == 0 else "spinning"
                elif op == "home" and a["canHome"] and not a["managed"]:
                    a["pos"] = a["min"]; a["state"] = "homing"
                elif op == "stop":
                    a["state"] = "idle"
            _capi_axis_op[bid] = {"seq": seq, "ok": True, "reason": "", "error": ""}
            self._json({"ok": True, "seq": seq})
            return
        if path.startswith("/api/lights/"):
            op = path.rsplit("/", 1)[1]
            form = parse_qs(body, keep_blank_values=True) if body else {}
            def arg(k, d=""):
                return form.get(k, parse_qs(urlparse(self.path).query, keep_blank_values=True).get(k, [d]))[0]
            bid = arg("board")
            if bid not in _capi["registered"] or bid not in _CAPI_LIGHTS:
                self._text("board isn't ready", 409)
                return
            if op == "refresh":
                self._json({"ok": True})
                return
            seq = _capi_light_seq["n"]; _capi_light_seq["n"] += 1
            zones = _CAPI_LIGHTS[bid]
            idx_s = arg("index", "*")
            targets = zones if idx_s == "*" else [z for z in zones if z["index"] == int(idx_s)]
            if not targets:
                self._text("invalid zone index", 400)
                return
            for z in targets:
                if op == "power":
                    z["state"] = "on" if int(arg("on", "1")) else "off"
                elif op == "bright":
                    z["brightness"] = max(0, min(100, int(arg("value", "100"))))
                    if z["brightness"] > 0 and z["state"] == "off":
                        z["state"] = "on"
                elif op == "color":
                    z["color"] = arg("color", "FFFFFF").lstrip("#").upper()[:6]
                elif op == "mode":
                    ms = arg("mode", "0")
                    if ms.upper() == "R":
                        z["mode"] = (int(z["mode"] or 0) + 1) % max(1, z["modeCount"])
                    else:
                        z["mode"] = int(ms)
                    if z["state"] == "off":
                        z["state"] = "on"
            _capi_light_op[bid] = {"seq": seq, "ok": True, "reason": "", "error": ""}
            self._json({"ok": True, "seq": seq})
            return
        if path == "/api/telem/poll":
            self._json({"ok": True})
            return
        if path.startswith("/api/params/"):
            op = path.rsplit("/", 1)[1]
            form = parse_qs(body, keep_blank_values=True) if body else {}
            def arg(k, d=""):
                return form.get(k, parse_qs(urlparse(self.path).query, keep_blank_values=True).get(k, [d]))[0]
            bid = arg("board")
            if bid not in _capi["registered"] or bid not in _CAPI_PARAMS:
                self._text("board isn't ready", 409)
                return
            if op == "refresh":
                self._json({"ok": True})
                return
            seq = _capi_param_seq["n"]; _capi_param_seq["n"] += 1
            bobj = next((b for b in _CAPI_BOARDS if b["id"] == bid), None)
            if op == "set":
                idx = int(arg("index", "0"))
                p = next((x for x in _CAPI_PARAMS[bid] if x["index"] == idx), None)
                if not p or p["readonly"]:
                    self._text("parameter is read-only", 409)
                    return
                p["value"] = arg("value", "")[:16]
                if bobj:
                    bobj["unsaved"] = True
            elif op == "save":
                if bobj:
                    bobj["unsaved"] = False
            elif op == "reset":
                if bobj:
                    bobj["unsaved"] = True
            _capi_param_op[bid] = {"seq": seq, "ok": True, "reason": "", "error": ""}
            self._json({"ok": True, "seq": seq})
            return
        if path.startswith("/api/servos/"):
            op = path.rsplit("/", 1)[1]
            form = parse_qs(body, keep_blank_values=True) if body else {}
            def arg(k, d=""):
                return form.get(k, parse_qs(urlparse(self.path).query, keep_blank_values=True).get(k, [d]))[0]
            if op in ("move", "home") and (_can_safety["estop"] or _dps["powerstop"]["active"]):
                self._text("Emergency stop is active", 409)
                return
            if op == "move" and arg("source") == "group":
                gname = arg("name").strip()
                hit = next((g for g in _servos_store.get("groups", []) if g["name"].lower() == gname.lower()), None)
                if not hit:
                    self._text("servo group not found", 404)
                    return
                self._json({"ok": True})
                return
            if op == "move" and arg("source") == "manual":
                sid = int(arg("id", "0"))
                m = next((x for x in _servos_store["manual"] if x["id"] == sid), None)
                if not m:
                    self._text("manual servo not found", 404)
                    return
                if m["kind"] == "other":
                    self._text("no live link for this manual servo", 409)
                    return
                if m["kind"] == "maestro" and _config.get("maestroport", "none") == "none":
                    self._text("Maestro serial port is not configured or ready", 409)
                    return
                if m["kind"] == "wcb_maestro" and _config.get("wcbenable", "n") != "y":
                    self._text("WCB mesh is not enabled or ready", 409)
                    return
                if m["kind"] == "bridge_maestro":
                    # can_bridge_sender.h's refusals
                    if not _BOARD["board_rev"].startswith("2"):
                        self._text("a Maestro behind a bridge needs CAN (V2)", 409)
                        return
                    if _config.get("can") != "y":
                        self._text("not sent: CAN is off", 409)
                        return
                    found, dup = _servo_bridges()
                    hit = next((b for b in found if b["label"].lower() == m["board"].lower()), None)
                    if not hit:
                        self._text("not sent: no bridge on the bus has that label", 409)
                        return
                    if m["board"].lower() in dup:
                        self._text("not sent: two bridges have that label", 409)
                        return
                    if not hit["maestro"]:
                        self._text("not sent: that bridge isn't set up for a Maestro", 409)
                        return
                    if hit["channels"] and m["channel_num"] >= hit["channels"]:
                        self._text("not sent: that Maestro doesn't have that channel", 409)
                        return
                self._json({"ok": True})
                return
            if op == "override":
                board = arg("board").strip()
                idx = int(arg("index", "-1"))
                if not board or idx < 0 or idx > 254:
                    self._text("invalid board or servo index", 400)
                    return
                key = (board, idx)
                if arg("clear") == "1":
                    _servos_store["overrides"].pop(key, None)
                else:
                    cur = _servos_store["overrides"].get(key, {"group": "", "label": ""})
                    grp = arg("group", cur["group"]).strip() if "group" in form else cur["group"]
                    lbl = arg("label", cur["label"]).strip() if "label" in form else cur["label"]
                    if not grp and not lbl:
                        _servos_store["overrides"].pop(key, None)
                    else:
                        _servos_store["overrides"][key] = {"group": grp, "label": lbl}
                _servos_files["current"] = _serialize_servos_txt()
                self._json({"ok": True})
                return
            if op == "manual":
                sid = int(arg("id", "0") or "0")
                kind = arg("kind").strip()
                board = arg("board").strip() or ("Maestro" if kind == "maestro" else "WCB Maestro" if kind == "wcb_maestro" else "")
                if kind not in _MAESTRO_KINDS + ("other",):
                    self._text("kind must be maestro, wcb_maestro, bridge_maestro, or other", 400)
                    return
                if len(board) > (32 if kind == "bridge_maestro" else 16):
                    self._text("bridge label too long (32 characters at most)" if kind == "bridge_maestro"
                               else "board name too long", 400)
                    return
                dev_raw = arg("device").strip()
                dev = int(dev_raw) if dev_raw else None
                ch_raw = arg("channel").strip()
                is_m = kind in _MAESTRO_KINDS
                ch_num = int(ch_raw) if (is_m and ch_raw.isdigit()) else 0
                ch_txt = f"CH{ch_num}" if is_m else ch_raw
                hit = next((b for b in _servo_bridges()[0] if kind == "bridge_maestro"
                            and not b["shared"] and b["label"].lower() == board.lower()), None)
                if hit and hit["channels"] and ch_num >= hit["channels"]:
                    self._text("the Maestro on %s has channels 0 to %d" % (board, hit["channels"] - 1), 400)
                    return
                entry = {
                    "id": sid, "kind": kind, "board": board, "device": dev,
                    "channel_num": ch_num, "channel": ch_txt,
                    "group": arg("group").strip(), "label": arg("label").strip(),
                    "closed": int(arg("closed", "1000")), "open": int(arg("open", "2000")),
                    "speed": int(arg("speed", "500")),
                }
                if not entry["label"] or not entry["board"] or not ch_txt:
                    self._text("invalid servo values", 400)
                    return
                if sid == 0:
                    entry["id"] = _servos_store["next_id"]
                    _servos_store["next_id"] += 1
                    _servos_store["manual"].append(entry)
                else:
                    idx_m = next((i for i, x in enumerate(_servos_store["manual"]) if x["id"] == sid), None)
                    if idx_m is None:
                        self._text("manual servo not found", 404)
                        return
                    _servos_store["manual"][idx_m] = entry
                _servos_files["current"] = _serialize_servos_txt()
                self._json({"ok": True, "id": entry["id"]})
                return
            if path == "/api/servos/group/delete":
                gname = arg("name").strip()
                groups = _servos_store.get("groups", [])
                kept = [g for g in groups if g["name"].lower() != gname.lower()]
                if len(kept) == len(groups):
                    self._text("servo group not found", 404)
                    return
                _servos_store["groups"] = kept
                _servos_files["current"] = _serialize_servos_txt()
                self._json({"ok": True})
                return
            if op == "group":
                gname = arg("name").strip()
                replace = arg("replace").strip()
                ml = _parse_member_list(arg("members").strip())
                if not gname or len(gname) > 28 or any(c in gname for c in '|,"\\'):
                    self._text("invalid group name", 400)
                    return
                if not ml:
                    self._text("invalid member list", 400)
                    return
                groups = _servos_store.setdefault("groups", [])
                if replace and replace.lower() != gname.lower():
                    if any(g["name"].lower() == gname.lower() for g in groups):
                        self._text("group name already exists", 409)
                        return
                    old = next((i for i, g in enumerate(groups) if g["name"].lower() == replace.lower()), None)
                    if old is not None:
                        groups[old] = {"name": gname, "members": ml}
                    else:
                        groups.append({"name": gname, "members": ml})
                else:
                    ex = next((i for i, g in enumerate(groups) if g["name"].lower() == gname.lower()), None)
                    if ex is not None:
                        groups[ex] = {"name": gname, "members": ml}
                    else:
                        if len(groups) >= 32:
                            self._text("group limit reached", 409)
                            return
                        groups.append({"name": gname, "members": ml})
                _servos_files["current"] = _serialize_servos_txt()
                self._json({"ok": True})
                return
            if path == "/api/servos/manual/delete":
                sid = int(arg("id", "0") or "0")
                before = len(_servos_store["manual"])
                _servos_store["manual"] = [x for x in _servos_store["manual"] if x["id"] != sid]
                if len(_servos_store["manual"]) == before:
                    self._text("manual servo not found", 404)
                    return
                _servos_files["current"] = _serialize_servos_txt()
                self._json({"ok": True})
                return
            if op == "move" and arg("source") == "amidala":
                idx = int(arg("index", "-1"))
                if idx in (0, 1, 2):
                    self._text("channel is reserved by drive or dome", 409)
                    return
                self._json({"ok": True})
                return
            bid = arg("board")
            b = next((x for x in _CAPI_BOARDS if x["id"] == bid and bid in _capi["registered"]), None)
            if not b:
                self._text("board isn't ready", 409)
                return
            if op == "refresh":
                self._json({"ok": True})
                return
            seq = _capi_servo_seq["n"]
            _capi_servo_seq["n"] += 1
            if op == "move":
                idx = int(arg("index", "-1"))
                sv = next((s for s in _CAPI_SERVOS.get(bid, []) if s["index"] == idx), None)
                if sv and sv["managed"]:
                    self._text("managed servos can't be moved from here", 409)
                    return
                _capi_servo_op[bid] = {"seq": seq, "ok": True, "error": ""}
            elif op == "set":
                idx = int(arg("index", "-1"))
                field = arg("field").upper()
                val = arg("value")
                sv = next((s for s in _CAPI_SERVOS.get(bid, []) if s["index"] == idx), None)
                if not sv:
                    _capi_servo_op[bid] = {"seq": seq, "ok": False, "reason": "index", "error": "invalid servo index"}
                elif field in sv.get("readonly", []):
                    _capi_servo_op[bid] = {"seq": seq, "ok": False, "reason": "readonly", "error": "read-only on this board"}
                else:
                    if field == "CLOSED": sv["closed"] = int(val)
                    elif field == "OPEN": sv["open"] = int(val)
                    elif field == "SPEED": sv["speed"] = int(val)
                    elif field == "ACCEL": sv["accel"] = int(val) if val != "" else None
                    elif field == "LABEL": sv["label"] = val
                    elif field == "GROUP": sv["group"] = val
                    b["unsaved"] = True
                    _capi_servo_op[bid] = {"seq": seq, "ok": True, "reason": "", "error": ""}
            elif op == "save":
                b["unsaved"] = False
                _capi_servo_op[bid] = {"seq": seq, "ok": True, "reason": "", "error": ""}
            else:
                _capi_servo_op[bid] = {"seq": seq, "ok": True, "reason": "", "error": ""}
            self._json({"ok": True, "seq": seq})
            return
        if path == "/api/network/wireless/generate":
            import secrets
            what = (parse_qs(body, keep_blank_values=True) if body else {}).get("what", [""])[0]
            if what == "net":
                n = 0
                while n == 0:
                    n = secrets.randbits(32)
                _config["wcannet"] = "0x%08X" % n
                self._json({"net": _config["wcannet"]})
                return
            if what == "key":
                _wcan_key = secrets.token_hex(16).upper()
                self._json({"key": _wcan_key})
                return
            self._text("what=net or what=key", 400)
            return
        if path == "/api/network/bridge/send":
            form = parse_qs(body, keep_blank_values=True) if body else {}
            label = form.get("label", [""])[0].strip()
            text = form.get("text", [""])[0]
            if not label or len(label) > 32:
                self._text("a bridge's label is 1 to 32 characters", 400)
                return
            if not text or len(text) > 79:
                self._text("text is 1 to 79 characters", 400)
                return
            if any(ord(c) < 0x20 for c in text):
                self._text("the text can't hold control characters", 400)
                return
            # can_bridge_sender.h's checks, in its order
            if _can_safety["estop"]:
                self._text("not sent: the e-stop is on", 409)
                return
            if _config.get("can") != "y":
                self._text("not sent: CAN is off", 409)
                return
            hits = [n for n in _network_json().get("nodes", [])
                    if n.get("online") and (n.get("bridge") or {}).get("info") == "known"
                    and n["bridge"].get("label", "").lower() == label.lower()]
            if not hits:
                self._text("not sent: no bridge on the bus has that label", 409)
                return
            if len(hits) > 1:
                self._text("not sent: two bridges have that label", 409)
                return
            st = _bridge_sent.setdefault(hits[0]["id"], {"sent": 0, "bytes": 0, "refused": 0, "received": 0})
            eol = 0 if hits[0]["bridge"].get("profile_id") in (3, 4) else 1
            st["sent"] += 1
            st["bytes"] += len(text) + eol
            self._text("OK")
            return
        if path == "/api/network/clear":
            if _can_update_json()["busy"]:
                self._text("an update is running", 409)
                return
            _can_update["image"] = None
            self._text("OK")
            return
        if path == "/api/network/update":
            node = int(parse_qs(urlparse(self.path).query).get("node", ["0"])[0])
            if _can_update_json()["busy"]:
                self._text("another update is running", 409)
                return
            if not _can_update["image"]:
                self._text("no app descriptor in the image", 409)
                return
            _can_update.update(target=node, started=time.time(), result="none")
            self._text("OK")
            return
        if path == "/api/reboot" and _can_update_json()["busy"]:
            self._text("a board on CAN is being updated; wait until it finishes", 409)
            return
        if path == "/update" and _can_update_json()["busy"]:
            self._text("a board on CAN is being updated; wait until it finishes", 409)
            return
        if path == "/api/reboot":
            print("  REBOOT (simulated -- dev server stays up)")
            _monitor["lines"].append({"t": "RESTART requested via web UI", "c": "info"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/estop":
            _can_safety["estop"] = True
            print("  ESTOP!")
            _monitor["lines"].append({"t": "! EMERGENCY STOP", "c": "info"})
            for cmd in _config.get("estop_cmds", []):
                _monitor["lines"].append({"t": cmd, "c": "tx"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/powerlog":
            op = params.get("op", "")
            if op == "delete":
                if _POWER_LOGS.pop(params.get("file", ""), None) is None:
                    self._text("not found", 404)
                    return
            elif op == "deleteall":
                _POWER_LOGS.clear()
            elif op != "resetpeaks":
                self._text("unknown op", 400)
                return
            self._text("OK")
            return
        if path == "/api/power":
            cid = int(params.get("circuit", "0") or 0)
            op = params.get("op", "")
            c = next((x for x in _dps["circuits"] if x["id"] == cid), None)
            if c is None:
                self._text("bad circuit", 400)
                return
            if not c["online"]:
                c["op"] = {"kind": op, "state": "failed", "detail": "board offline"}
                self._text("board offline", 503)
                return
            if op == "refresh":
                self._text("OK")
                return
            if op == "save":
                pid = int(params.get("preset", "0"))
                preset = next((p for p in _DPS_PRESETS if p["id"] == pid), None)
                c["preset_id"] = pid
                c["preset_name"] = preset["name"] if preset else ""
                c["flags"] = (c["flags"] & ~0x80) | (0 if pid else 0x80)
                c["soc"] = 71 if pid else None
                if params.get("capacity", "") != "":
                    # A set capacity wins; 0 goes back to learning (none learned yet).
                    c["capacity_mah"] = int(params["capacity"])
                    c["capacity_learned"] = False
                    c["flags"] &= ~0x0200
                _dps_event(c, "PRESET_CHANGED", 11, pid)
                c["op"] = {"kind": "save", "state": "running", "detail": "saved and confirmed"}
            elif op == "setparam":
                # dps_serial_link.h's paramRefusal(): a WCB port's baud is the WCB's.
                if params.get("name", "").upper() == "SERIAL_BAUD" and _config.get("dpsport%d" % cid) == "wcb":
                    self._text("this board is behind a WCB, whose port Amidala can't move to a new baud", 409)
                    return
                if params.get("name") == "CAN_NODE_ID":
                    # power_model.h's nodeIdClash(): 0 means the default, 60 + circuit.
                    v = int(float(params.get("value", "0")))
                    v = v or 60 + cid
                    if _config.get("can") == "y" and v == int(_config.get("cannode", 0)):
                        self._text("Amidala uses that node ID", 409)
                        return
                    other = next((x for x in _dps["circuits"] if x["id"] != cid), None)
                    if other and other.get("can_node") == v:
                        self._text("the other power board uses that node ID", 409)
                        return
                for p in c["params"]:
                    if p["name"] == params.get("name"):
                        p["value"] = float(params.get("value", "0"))
                c["op"] = {"kind": "setparam", "state": "running", "detail": "saved"}
            elif op == "cutoff":
                c["flags"] = (c["flags"] & ~0xF001) | 0x3002
                c["reason"] = "command"
                _dps_event(c, "COMMAND_CUTOFF", 7, 0)
                _dps_stop("cutoff", cid)
                c["op"] = {"kind": "cutoff", "state": "running", "detail": "ok"}
            elif op == "defaults":
                for p in c["params"]:
                    p["value"] = p["def"]
                c["preset_id"], c["preset_name"], c["capacity_mah"], c["soc"] = 0, "", 0, None
                c["capacity_learned"] = False
                c["flags"] &= ~0x0200
                c["flags"] |= 0x80
                c["op"] = {"kind": "defaults", "state": "running", "detail": "defaults restored"}
            elif op == "reboot":
                _dps_event(c, "BOOT", 1, 1)
                c["op"] = {"kind": "restart", "state": "running", "detail": "restarting"}
            elif op == "restore":
                c["flags"] = (c["flags"] & ~0xF006) | 0x0001
                _dps_event(c, "RESTORED", 10, 3)
                c["reason"] = "none"
                c["op"] = {"kind": "restore", "state": "running", "detail": "ok"}
            else:
                self._text("unknown op", 400)
                return
            self._text("OK")
            return
        if path == "/api/resume":
            _can_safety["estop"] = False
            print("  RESUME")
            _dps["powerstop"] = {"active": False, "trigger": "none", "circuit": 0,
                                 "drive_stopped": False, "dome": "running"}
            _monitor["lines"].append({"t": "RESUME", "c": "info"})
            for cmd in _config.get("resume_cmds", []):
                _monitor["lines"].append({"t": cmd, "c": "tx"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/monitor":
            cmd = params.get("cmd", "")
            print(f"  SERIAL  {cmd!r}")
            _monitor["lines"].append({"t": "> " + cmd, "c": "tx"})
            _monitor["lines"].append({"t": "  (echoed by dev server)", "c": "info"})
            _monitor["seq"] += 1
            if len(_monitor["lines"]) > 256:
                _monitor["lines"] = _monitor["lines"][-256:]
            self._text("OK")
            return
        if path == "/api/bt/scan":
            print("  BT      scan started")
            _bt_state["scanning"] = True
            _bt_state["results"] = [
                {"addr": "AA:BB:CC:DD:EE:01", "name": "Xbox Wireless Controller", "rssi": -62},
                {"addr": "AA:BB:CC:DD:EE:02", "name": "8BitDo Pro 2",             "rssi": -74},
                {"addr": "AA:BB:CC:DD:EE:03", "name": "",                         "rssi": -81},
            ]
            _bt_state["scanning"] = False
            self._json({"ok": True})
            return
        if path == "/api/bt/pair":
            addr = params.get("addr", "")
            print(f"  BT      pair {addr!r}")
            _bt_state["addr"] = addr
            _config["btaddr"] = addr
            _monitor["lines"].append({"t": f"BT: pairing with {addr}", "c": "info"})
            _monitor["seq"] += 1
            self._json({"ok": True})
            return
        if path == "/api/bt/forget":
            print("  BT      forget")
            _bt_state["addr"] = ""
            _config["btaddr"] = ""
            _monitor["lines"].append({"t": "BT: cleared pairing", "c": "info"})
            _monitor["seq"] += 1
            self._json({"ok": True})
            return
        if path == "/api/gesture/capture/start":
            if _capture_state["active"]:
                self._text("capture already in progress", status=409)
                return
            print("  GESTURE capture start")
            _capture_state["active"] = True
            _capture_state["done"] = False
            _capture_state["seq"] = ""
            _capture_state["revealed"] = 0
            self._json({"ok": True})
            return
        if path == "/api/gesture/capture/stop":
            print(f"  GESTURE capture stop (seq={_capture_state['seq']!r})")
            _capture_state["active"] = False
            _capture_state["done"] = True
            self._json({"ok": True})
            return
        if path == "/api/xbee/query":
            if _xbee_at_state["state"] == "busy":
                self._text("an XBee AT command is already in progress", status=409)
                return
            cmd = params.get("cmd", "")
            print(f"  XBEE    query {cmd!r}")
            _xbee_at_state["cmd"] = cmd
            _xbee_at_state["state"] = "busy"
            _xbee_at_state["busy_polls_remaining"] = 2
            self._json({"ok": True})
            return
        if path == "/api/xbee/set":
            if _xbee_at_state["state"] == "busy":
                self._text("an XBee AT command is already in progress", status=409)
                return
            cmd = params.get("cmd", "")
            value = params.get("value", "")
            if cmd == "KY":
                # Same rules as the firmware's handleApiXbeeSet(): typed text
                # (text=) or raw hex (value=). Never echo the key.
                if "value" not in params:
                    value = _link_key_hex_from_text(params.get("text", ""))
                    if value is None:
                        self._text("link key must be 1-16 characters: A-Z, 0-9, space or dash", status=400)
                        return
                elif not re.fullmatch(r"[0-9A-Fa-f]{1,32}", value) or not value.strip("0"):
                    self._text("link key must be 1-32 hex digits, not all zeros", status=400)
                    return
                _xbee_at_state["keyhex"] = value.upper()
                print("  XBEE    set 'KY'=<link key>")
            else:
                print(f"  XBEE    set {cmd!r}={value!r}")
            if cmd == "ID":
                _xbee_at_state["panid"] = value.lstrip("0") or "0"
            elif cmd == "CE":
                _xbee_at_state["coordinator"] = value == "1"
            elif cmd == "EE":
                _xbee_at_state["encrypted"] = value == "1"
            elif cmd == "NJ":
                _xbee_at_state["joinwindow"] = value.upper().lstrip("0") or "0"
            _xbee_at_state["cmd"] = cmd
            _xbee_at_state["state"] = "busy"
            _xbee_at_state["busy_polls_remaining"] = 3  # SET + WR takes a tick longer
            self._json({"ok": True})
            return
        if path == "/api/dome":
            cmd = params.get("cmd", "")
            print(f"  DOME    {cmd!r}")
            _monitor["lines"].append({"t": "dome=" + cmd, "c": "tx"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/gadget-cmd":
            cmd = params.get("cmd", "")
            print(f"  GADGET  {cmd!r}")
            # Amidala's own commands (AM,...) run on Amidala, not sent out
            # (include/amidala_command.h); the mock just logs them.
            delim = chr(_config.get("serialdelim", 58))
            pieces = [p for p in cmd.split(delim) if p]
            for p in pieces:
                if p[:3].upper() == "AM,":
                    _monitor["lines"].append({"t": "Amidala: " + p, "c": "info"})
                    _monitor["seq"] += 1
            rest = delim.join(p for p in pieces if p[:3].upper() != "AM,")
            if rest:
                _monitor["lines"].append({"t": "> " + rest, "c": "tx"})
                _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/periscope/seqs":
            self._json(_config.get("periscope_seqs", {}))
            return
        if path == "/api/periscope/seq":
            slot = params.get("slot", "")
            name = params.get("name", "")
            seq  = params.get("seq", "")
            if not slot.isdigit() or not seq:
                self._text("slot and seq required", 400)
                return
            n = int(slot)
            if not (0 <= n <= 100):
                self._text("slot must be 0-100", 400)
                return
            cmd = f"#PS{n}:{seq}"
            print(f"  PERISCP store seq {n}: {seq!r}")
            _monitor["lines"].append({"t": "> " + cmd, "c": "tx"})
            _monitor["seq"] += 1
            _config["periscope_seqs"][str(n)] = {"name": name, "seq": seq}
            self._json({"ok": True})
            return
        if path == "/api/periscope/seq/delete":
            slot = params.get("slot", "")
            if not slot.isdigit():
                self._text("slot required", 400)
                return
            n = int(slot)
            cmd = f"#PD{n}"
            print(f"  PERISCP delete seq {n}")
            _monitor["lines"].append({"t": "> " + cmd, "c": "tx"})
            _monitor["seq"] += 1
            _config["periscope_seqs"].pop(str(n), None)
            self._json({"ok": True})
            return
        if path == "/api/serial":
            idx = int(params.get("idx", 0))
            sstr = _config.get("sstr", [])
            if 1 <= idx <= len(sstr):
                s = sstr[idx - 1]
                print(f"  SERIAL  idx={idx} name={s['n']!r} str={s['s']!r}")
                _monitor["lines"].append({"t": "> " + s["s"], "c": "tx"})
                _monitor["seq"] += 1
                self._text("OK")
            else:
                self._text("idx out of range", 400)
            return
        if path == "/api/hcr":
            cmd = params.get("cmd", "")
            if cmd == "muse":
                print("  HCR     muse toggle")
                _monitor["lines"].append({"t": "HCR: muse toggle", "c": "tx"})
            elif cmd == "emote":
                emo = int(params.get("emotion", 0))
                lvl = int(params.get("level", 0))
                print(f"  HCR     emote={emo} level={lvl}")
                _monitor["lines"].append({"t": f"HCR: emote={emo} level={lvl}", "c": "tx"})
            elif cmd in ("play", "stop"):
                if _config.get("audiohw") != "hcr":
                    self._text("The audio board isn't an HCR.", 409)
                    return
                ch = params.get("ch", "")
                n = params.get("n", "")
                if ch not in ("A", "B") or (cmd == "play" and not (n.isdigit() and int(n) <= 9999)):
                    self._text("Pick channel A or B and a WAV number 0-9999.", 400)
                    return
                what = f"play WAV {int(n):04d} on {ch}" if cmd == "play" else f"stop channel {ch}"
                print(f"  HCR     {what}")
                _monitor["lines"].append({"t": f"HCR: {what}", "c": "tx"})
            else:
                self._text("unknown cmd", 400)
                return
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path == "/api/volume":
            vol = int(params.get("vol", 50))
            ch  = int(params.get("ch",  0))
            ch_names = {0: "global", 1: "voice", 2: "ch-A", 3: "ch-B", 4: "ch-A+B"}
            print(f"  VOLUME  {ch_names.get(ch, ch)}={vol}")
            _monitor["lines"].append({"t": f"vol: {ch_names.get(ch, ch)}={vol}", "c": "info"})
            _monitor["seq"] += 1
            self._text("OK")
            return
        if path != "/api/config":
            self._text("Not Found", 404)
            return

        # Amidala's own player: full V2 only (AMIDALA_HAS_NATIVE_AUDIO).
        if key == "audiohw" and value == "native" and _BOARD["board"] != "V2":
            self._text("This board has no audio output of its own: use an HCR.", 400)
            return

        # WirelessCAN (wireless_can_settings.h). The key goes to "flash"
        # (_wcan_key), never into _config, and is never sent back.
        if key == "wcankey":
            if value == "":
                _wcan_key = None
            elif not re.fullmatch(r"[0-9A-Fa-f]{32}", value) or int(value, 16) == 0:
                self._text("the key is exactly 32 hex digits, not all zeros", 400)
                return
            else:
                _wcan_key = value.upper()
            self._text("OK")
            return
        if key == "wcannet":
            v = value[2:] if value[:2].lower() == "0x" else value
            if not re.fullmatch(r"[0-9A-Fa-f]{1,8}", v) or int(v, 16) == 0:
                self._text("the network ID is 1-8 hex digits, not 0 (e.g. 0x1A2B3C4D)", 400)
                return
            _config["wcannet"] = "0x%08X" % int(v, 16)
            self._text("OK")
            return
        if key == "wcanmode" and value not in ("monitor", "node", "gateway"):
            self._text("unknown setting: wcanmode", 400)
            return
        # Turning one of WCB / WirelessCAN on turns the other off.
        if key in ("wcanenable", "wcbenable") and value == "y":
            _config["wcbenable" if key == "wcanenable" else "wcanenable"] = "n"

        # core.h's canNodeIsBridges(): 50 is Vocalizer CAN's, 70-99 DroidCANBridge's block, 100-119 MaestroCAN's.
        if key == "cannode" and value.strip().isdigit() and (int(value) == 50 or 70 <= int(value) <= 119):
            self._text("50, 70-99 and 100-119 are for Vocalizer CAN, DroidCANBridge and MaestroCAN boards", 409)
            return

        # liboff — disabled Command Library device IDs (comma-separated [a-z0-9-])
        if key == "liboff":
            if len(value) >= 128 or not re.match(r"^[a-z0-9,-]*$", value):
                self._text("invalid liboff value", 400)
                return
            _config["liboff"] = value
            self._text("OK")
            return

        # gadget_N_type — set gadget type
        if key.startswith("gadget_") and key.endswith("_type"):
            idx = int(key[7:-5])
            if 0 <= idx < len(_config["gadgets_cfg"]):
                _config["gadgets_cfg"][idx]["type"] = int(value)
                print(f"  GADGET  [{idx}] type={value}")
            self._text("OK")
            return

        # gadget_N_sstr — set gadget serial string list
        if key.startswith("gadget_") and key.endswith("_sstr"):
            idx = int(key[7:-5])
            if 0 <= idx < len(_config["gadgets_cfg"]):
                parts = [int(x) for x in value.split(",") if x.strip().isdigit() and int(x) > 0]
                _config["gadgets_cfg"][idx]["sstr"] = parts
                print(f"  GADGET  [{idx}] sstr={parts}")
            self._text("OK")
            return

        print(f"  CONFIG  {key} = {value!r}")

        # pin<N>role=<type> — pin role reassignment (issue #133)
        m = re.match(r"^pin(\d+)role$", key)
        if m:
            pin = int(m.group(1))
            if pin in _config["assignablePins"]:
                roles = _config["pinRoles"]
                i = _config["assignablePins"].index(pin)
                if value not in _config["pinAllowedRoles"][i]:
                    self._text("not supported by this header's circuit", 400)
                    return
                if value == "hall":
                    # Mirrors pin_assignment.h's applyPinRoleChange(): there's
                    # one hall input, so assigning Hall MOVES it -- whichever
                    # pin held it is demoted to Digital Out.
                    for j, r in enumerate(roles):
                        if j != i and r == "hall":
                            roles[j] = "dout"
                roles[i] = value
                _derive_pin_lists(_config)
            self._text("OK")
            return

        # domeserialport / driveserialport — mirrors serial_assignment.h's
        # A drive mode the firmware's parser (drive_modes.h) would reject.
        if re.match(r"^drivemode[1-3]$", key):
            p = value.split(",")
            ok = (len(p) == 4 and 1 <= len(p[0]) <= 12 and all(" " <= c <= "~" and c not in '"\\' for c in p[0])
                  and all(x.isdigit() for x in p[1:]) and 1 <= int(p[1]) <= 100
                  and 1 <= int(p[2]) <= 100 and 1 <= int(p[3]) <= 100) if len(p) == 4 else False
            if not ok:
                self._text("use name,top speed %,speed-up smoothing,slow-down smoothing (name up to 12 characters; 1-100 each)", 400)
                return

        # applySerialPortChange(): with both subsystems using a serial link,
        # picking the other one's port SWAPS the two.
        if key in ("domeserialport", "driveserialport") and value in ("serial1", "serial2"):
            dome_active = _config.get("domehw") in ("roboclaw", "saber")
            drive_active = _config.get("drivehw") in ("sabertooth", "roboteq-serial", "roboteq-pwm-serial")
            other = "driveserialport" if key == "domeserialport" else "domeserialport"
            # A power board's port isn't available (validateMotorPortAgainstDps()).
            if value in (_config["dpsport1"], _config["dpsport2"]):
                self._text("port already used by a power board", 400)
                return
            if value == _config.get("maestroport"):
                self._text("port already used by the Maestro", 400)
                return
            if dome_active and drive_active and _config[other] == value and _config[key] != value:
                _config[other] = _config[key]
            _config[key] = value
            self._text("OK")
            return

        # dpsport1 / dpsport2 — mirrors serial_assignment.h's
        # validateDpsPortChange(): no swapping, a held port is unavailable.
        if key in ("dpsport1", "dpsport2"):
            if value not in ("none", "serial1", "serial2", "wcb"):
                self._text("unrecognized port", 400)
                return
            # Not behind a WCB while the Maestro has the main port.
            if value == "wcb" and _config.get("maestroport") == "main" and _config[key] != "wcb":
                self._text("the main serial port is the Maestro's", 400)
                return
            # Behind a WCB the board holds no port of its own.
            if value not in ("none", "wcb"):
                dome_active = _config.get("domehw") in ("roboclaw", "saber")
                drive_active = _config.get("drivehw") in ("sabertooth", "roboteq-serial", "roboteq-pwm-serial")
                if (dome_active and _config["domeserialport"] == value) or \
                   (drive_active and _config["driveserialport"] == value):
                    self._text("port already used by the dome or drive", 400)
                    return
                other = "dpsport2" if key == "dpsport1" else "dpsport1"
                if _config[other] == value:
                    self._text("port already used by the other power board", 400)
                    return
                if _config.get("maestroport") == value:
                    self._text("port already used by the Maestro", 400)
                    return
            _config[key] = value
            self._text("OK")
            return

        # audiohw — HCR needs the main port (serial_assignment.h's validateHcrAudio()).
        if key == "audiohw" and value == "hcr" and _config.get("maestroport") == "main":
            self._text("the main serial port is the Maestro's: move the Maestro first", 400)
            return

        # maestroport — mirrors serial_assignment.h's validateMaestroPortChange():
        # gives way to the dome/drive links and the power boards, and takes the
        # main port only while HCR audio and power boards behind a WCB don't
        # need it.
        if key == "maestroport":
            if value not in ("none", "serial1", "serial2", "main"):
                self._text("unrecognized port", 400)
                return
            if value == "main":
                if _config.get("audiohw") == "hcr":
                    self._text("the main serial port is the HCR's: set audio to none first", 400)
                    return
                if "wcb" in (_config["dpsport1"], _config["dpsport2"]):
                    self._text("a power board behind a WCB uses the main serial port", 400)
                    return
            elif value != "none":
                dome_active = _config.get("domehw") in ("roboclaw", "saber")
                drive_active = _config.get("drivehw") in ("sabertooth", "roboteq-serial", "roboteq-pwm-serial")
                if (dome_active and _config["domeserialport"] == value) or \
                   (drive_active and _config["driveserialport"] == value):
                    self._text("port already used by the dome or drive", 400)
                    return
                if value in (_config["dpsport1"], _config["dpsport2"]):
                    self._text("port already used by a power board", 400)
                    return
            _config[key] = value
            self._text("OK")
            return

        # btl2pct / btr2pct — AnalogPercent::validPrefix(), or empty.
        if key in ("btl2pct", "btr2pct", "btl2altpct", "btr2altpct"):
            if not _valid_prefix(value):
                self._text("up to 15 characters, no spaces, commas, quotes or backslashes", 400)
                return
            # The two triggers mustn't send one command at once (wifi_ap.cpp).
            mine, other = ("l2", "r2") if "l2" in key else ("r2", "l2")
            normal = value if "alt" not in key else _config["bt%spct" % mine]
            alt = value if "alt" in key else _config["bt%saltpct" % mine]
            clash = _clashing_command(normal, alt, _config["bt%spct" % other], _config["bt%saltpct" % other], True)
            if clash:
                self._text("The other trigger already sends " + clash, 409)
                return
            _config[key] = value
            self._text("OK")
            return

        # dpswcb1 / dpswcb2 — dps_wcb_route.h's parseWcbRoute(): S1-S5, or
        # W<1-20>S<1-5>, either case; empty clears it.
        if key in ("dpswcb1", "dpswcb2"):
            m = re.fullmatch(r"(?:[Ww](\d{1,3}))?[Ss]([1-5])", value)
            if value and (not m or (m.group(1) and not 1 <= int(m.group(1)) <= 20)):
                self._text("rejected", 400)
                return
            _config[key] = value.upper()
            self._text("OK")
            return

        # s=N,min,max,n,d,t,speed,reversed — servo channel config
        if key == "s":
            parts = value.split(",")
            if len(parts) >= 2:
                idx = int(parts[0]) - 1
                if 0 <= idx < len(_config["servos"]):
                    sv = _config["servos"][idx]
                    if len(parts) > 1: sv["min"] = int(parts[1])
                    if len(parts) > 2: sv["max"] = int(parts[2])
                    if len(parts) > 3: sv["n"]   = int(parts[3])
                    if len(parts) > 4: sv["d"]   = int(parts[4])
                    if len(parts) > 5: sv["t"]   = int(parts[5])
                    if len(parts) > 6: sv["sp"]  = int(parts[6])
                    if len(parts) > 7: sv["r"]   = int(parts[7])
        # sb_del_N — delete sound bank at index N
        if key.startswith("sb_del_"):
            idx = int(key[7:])
            if 0 <= idx < len(_config["sbs"]):
                _config["sbs"].pop(idx)
            self._text("OK")
            return
        # sb_N — update or append sound bank at index N; value: DIR,numfiles,[s|r]
        if key.startswith("sb_") and key[3:].isdigit():
            idx = int(key[3:])
            parts = value.split(",", 2)
            if len(parts) == 3:
                entry = {"dir": parts[0], "n": int(parts[1]), "r": parts[2] == "r"}
                if idx == len(_config["sbs"]):
                    _config["sbs"].append(entry)
                elif 0 <= idx < len(_config["sbs"]):
                    _config["sbs"][idx] = entry
            self._text("OK")
            return
        # btn_N_press / btn_N_long / btn_N_alt — update button layer action
        if key.startswith("btn_"):
            parts = key.split("_")  # ["btn", N, "press"|"long"|"alt"]
            if len(parts) == 3:
                n   = int(parts[1]) - 1
                lyr = {"press": "p", "long": "l", "alt": "a", "double": "d"}.get(parts[2])
                if 0 <= n < len(_config["buttons"]) and lyr:
                    if value == "altbtn":
                        _config["altbtn"] = n + 1
                        _config["buttons"][n]["p"] = {"t": 0}
                    elif value == "mutebutton":
                        _config["mutebutton"] = n + 1
                        _config["buttons"][n]["p"] = {"t": 0}
                    else:
                        act = _web_action(value)
                        if act is None:
                            self._text("That isn't a sound a button can play.", 409)
                            return
                        _config["buttons"][n][lyr] = act
            self._text("OK")
            return

        # gesture_del_N — delete gesture at index N
        if key.startswith("gesture_del_"):
            idx = int(key[12:])
            if 0 <= idx < len(_config["gestures"]):
                _config["gestures"].pop(idx)
            self._text("OK")
            return

        # gesture_add — append gesture; value: "SEQ,type[,p1[,p2]]"
        if key == "gesture_add":
            parts = value.split(",", 1)
            seq   = parts[0]
            act   = _web_action(parts[1] if len(parts) > 1 else "0")
            if act is None:
                self._text("That isn't a sound a button can play.", 409)
                return
            _config["gestures"].append(dict({"x": 0, "y": 0}, **act, seq=seq))
            self._text("OK")
            return

        # gesture_N — update gesture at index N; value: "SEQ,type[,p1[,p2]]"
        if key.startswith("gesture_") and key[8:].isdigit():
            idx   = int(key[8:])
            parts = value.split(",", 1)
            seq   = parts[0]
            act   = _web_action(parts[1] if len(parts) > 1 else "0")
            if act is None:
                self._text("That isn't a sound a button can play.", 409)
                return
            if 0 <= idx < len(_config["gestures"]):
                _config["gestures"][idx] = dict({"x": 0, "y": 0}, **act, seq=seq)
            self._text("OK")
            return

        # sstr_del_N — delete serial string at index N
        if key.startswith("sstr_del_"):
            idx = int(key[9:])
            if 0 <= idx < len(_config["sstr"]):
                _config["sstr"].pop(idx)
                _config["sstr_user_cnt"] = len(_config["sstr"])
        # sstr_favs — replace full favorites list; value: "1,3,5"
        elif key == "sstr_favs":
            _config["sstr_favs"] = [int(x) for x in value.split(",") if x.strip().isdigit()]
        # sstr_hidden — replace full hidden list; value: "2,4"
        elif key == "sstr_hidden":
            _config["sstr_hidden"] = [int(x) for x in value.split(",") if x.strip().isdigit()]
        # sbind_N — Snips analog binding N (0-based); empty removes it
        elif key.startswith("sbind_"):
            idx = int(key[6:])
            if 0 <= idx < 6:
                parsed = _parse_binding(value) if value else _unused_binding()
                if parsed is None:
                    self._text("invalid binding", 400)
                    return
                reason = _binding_conflict(_config["snips_bindings"], idx, parsed)
                if reason:
                    self._text(reason, 409)
                    return
                _config["snips_bindings"][idx] = parsed
        # sstr_util — replace full utility list; value: "1,4"
        elif key == "sstr_util":
            _config["sstr_util"] = [int(x) for x in value.split(",") if x.strip().isdigit()]
        # sstr_cat_del_N — delete category at index N
        elif key.startswith("sstr_cat_del_"):
            idx = int(key[13:])
            cats = _config["sstr_cats"]
            if 0 <= idx < len(cats):
                cats.pop(idx)
        # sstr_cat_add — append category; sstr_cat_N — update category at index N
        # value format: "Name|1,3,5"
        elif key == "sstr_cat_add" or (key.startswith("sstr_cat_") and key[9:].isdigit()):
            cats = _config["sstr_cats"]
            pipe = value.find("|")
            if pipe >= 0:
                cat_name = value[:pipe]
                idx_list = [int(x) for x in value[pipe+1:].split(",") if x.strip().isdigit()]
                entry = {"name": cat_name, "idx": idx_list}
                if key == "sstr_cat_add":
                    cats.append(entry)
                else:
                    idx = int(key[9:])
                    if idx == len(cats):
                        cats.append(entry)
                    elif 0 <= idx < len(cats):
                        cats[idx] = entry
        # sstr_N — update or append serial string at index N; value: "Name|str"
        elif key.startswith("sstr_") and (key[5:].isdigit() or key == "sstr_add"):
            parts = value.split("|", 1)
            name  = parts[0] if len(parts) > 0 else ""
            s     = parts[1] if len(parts) > 1 else value
            entry = {"n": name, "s": s}
            if key != "sstr_add" and key[5:].isdigit() and int(key[5:]) < len(_config["sstr"]):
                entry["id"] = _config["sstr"][int(key[5:])].get("id", 0)  # an edit keeps its ID
            else:
                entry["id"] = max([e.get("id", 0) for e in _config["sstr"]] + [0]) + 1
            if key == "sstr_add":
                _config["sstr"].append(entry)
                _config["sstr_user_cnt"] = len(_config["sstr"])
            else:
                idx = int(key[5:])
                if idx == len(_config["sstr"]):
                    _config["sstr"].append(entry)
                    _config["sstr_user_cnt"] = len(_config["sstr"])
                elif 0 <= idx < len(_config["sstr"]):
                    _config["sstr"][idx] = entry
        # estopstr_del_N / estopstr_N / estopstr_add
        elif key.startswith("estopstr_del_"):
            idx = int(key[13:])
            if 0 <= idx < len(_config["estop_cmds"]):
                _config["estop_cmds"].pop(idx)
        elif key == "estopstr_add":
            if value and len(_config["estop_cmds"]) < 16:
                _config["estop_cmds"].append(value)
        elif key.startswith("estopstr_") and key[9:].isdigit():
            idx = int(key[9:])
            if 0 <= idx < len(_config["estop_cmds"]) and value:
                _config["estop_cmds"][idx] = value
        # resumestr_del_N / resumestr_N / resumestr_add
        elif key.startswith("resumestr_del_"):
            idx = int(key[14:])
            if 0 <= idx < len(_config["resume_cmds"]):
                _config["resume_cmds"].pop(idx)
        elif key == "resumestr_add":
            if value and len(_config["resume_cmds"]) < 16:
                _config["resume_cmds"].append(value)
        elif key.startswith("resumestr_") and key[10:].isdigit():
            idx = int(key[10:])
            if 0 <= idx < len(_config["resume_cmds"]) and value:
                _config["resume_cmds"][idx] = value
        elif key.startswith("rcaux"):
            if len(key) != 6 or key[5] not in "123456":
                self._text("invalid RC aux index", 400)
                return
            parsed = _parse_rc_aux(value)
            if parsed is None:
                self._text("invalid RC aux switch config", 400)
                return
            _config["rc_aux"][int(key[5]) - 1] = parsed
            self._text("OK")
            return
        elif key == "rcchn":
            try:
                cnt = int(value)
            except ValueError:
                self._text("rcchn must be 6-12", 400)
                return
            if not (6 <= cnt <= 12):
                self._text("rcchn must be 6-12", 400)
                return
            _config["rcchn"] = cnt
            self._text("OK")
            return
        elif key in _config:
            if key in _HEX_KEYS:
                _config[key] = value
            else:
                try:
                    _config[key] = int(value)
                except ValueError:
                    _config[key] = value
        else:
            print(f"           (unknown key — not stored)")

        self._text("OK")

    # ------------------------------------------------------------ helpers ---
    def _config_file_post(self, path, body):
        """POST /api/configfile (restore) and /api/configfile/previous."""
        if _can_update_json()["busy"]:
            self._text("a board on CAN is being updated; wait until it finishes", 409)
            return
        if path == "/api/configfile/previous":
            if _config_files["previous"] is None:
                self._text("there's no previous config to restore", 404)
                return
            _config_files["current"], _config_files["previous"] = (
                _config_files["previous"], _config_files["current"])
            _load_config_text(_config_files["current"])
            print("  CONFIG previous config.txt restored (simulated restart)")
            self._text("OK")
            return
        rep = _check_config_text(body)
        force = parse_qs(urlparse(self.path).query).get("force", [""])[0] == "1"
        if not (rep["ok"] or (force and rep["canForce"])):
            self._json(rep, 413 if rep["tooBig"] else 400)
            return
        _config_files["previous"] = _config_files["current"]
        _config_files["current"] = body
        _load_config_text(body)
        print(f"  CONFIG restored {len(body)} bytes (simulated restart)")
        self._json(rep)

    def _servos_file_post(self, path, body):
        """POST /api/servosfile (restore) and /api/servosfile/previous."""
        if path == "/api/servosfile/previous":
            if _servos_files["previous"] is None:
                self._text("there's no previous servos.txt to restore", 404)
                return
            _servos_files["current"], _servos_files["previous"] = (
                _servos_files["previous"], _servos_files["current"])
            _load_servos_txt(_servos_files["current"])
            self._text("OK")
            return
        rep = _check_servos_txt(body)
        force = parse_qs(urlparse(self.path).query).get("force", [""])[0] == "1"
        if not (rep["ok"] or (force and rep["canForce"])):
            self._json(rep, 413 if rep["tooBig"] else 400)
            return
        _servos_files["previous"] = _servos_files["current"]
        _servos_files["current"] = body
        _load_servos_txt(body)
        self._json(rep)

    def _sequences_file_post(self, path, body):
        """POST /api/sequencesfile (restore) and /api/sequencesfile/previous."""
        if path == "/api/sequencesfile/previous":
            if _sequences_files["previous"] is None:
                self._text("there's no previous sequences.txt to restore", 404)
                return
            _sequences_files["current"], _sequences_files["previous"] = (
                _sequences_files["previous"], _sequences_files["current"])
            _load_sequences_txt(_sequences_files["current"])
            self._text("OK")
            return
        rep = _check_sequences_txt(body)
        force = parse_qs(urlparse(self.path).query).get("force", [""])[0] == "1"
        if not (rep["ok"] or (force and rep["canForce"])):
            self._json(rep, 413 if rep["tooBig"] else 400)
            return
        _sequences_files["previous"] = _sequences_files["current"]
        _sequences_files["current"] = body
        _load_sequences_txt(body)
        self._json(rep)

    def _json(self, data: dict, status: int = 200) -> None:
        body = json.dumps(data).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(body)

    def _text(self, text: str, status: int = 200) -> None:
        body = text.encode()
        self.send_response(status)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, fmt, *args):
        # Only log non-200 responses to keep the console clean
        if len(args) >= 2 and args[1] != "200":
            super().log_message(fmt, *args)


def build_demo_seed() -> dict:
    """Export a self-contained V2 Full showcase seed for the static live demo (#355).

    Draws directly from web_dev.py's mock tables so the static browser mock
    and local dev server stay in sync without duplicating mock data.
    """
    board = copy.deepcopy(_BOARDS["v2"])
    cfg = parse_dev_config(_DEV_CONFIG)
    cfg.update({
        "assignablePins":  list(board["assignablePins"]),
        "pinLabels":       list(board["pinLabels"]),
        "pinAllowedRoles": copy.deepcopy(board["pinAllowedRoles"]),
        "pinRoles":        list(board["pinRoles"]),
        "mainSerialLabel": board["mainSerialLabel"],
        "serial1Label": board["serialLabels"][0],
        "serial2Label": board["serialLabels"][1],
        "controllertype":  1,          # Snips paired controllers
        "audiohw":         "native",   # V2 onboard audio player
        "can":             "y",
        "cannode":         10,
        "dpscan":          "y",
        "dpsport1":        "none",
        "dpsport2":        "wcb",
        "dpswcb2":         "S3",
        "wcbenable":       "y",
        "wcbid":           1,
        "wcbquantity":     4,
        "maestroport":     "serial2",
        "i2cenable":       "n",
        "rcchn":           10,
        "rc_aux": [
            {"m": 1, "sw": 8, "inv": 0, "t1": 0, "t2": 0},
            {"m": 2, "sw": 4, "inv": 0, "t1": 0, "t2": 0},
            {"m": 3, "sw": 1, "inv": 0, "t1": 333, "t2": 667},
            {"m": 0, "sw": 0, "inv": 0, "t1": 0, "t2": 0},
            {"m": 0, "sw": 0, "inv": 0, "t1": 0, "t2": 0},
            {"m": 0, "sw": 0, "inv": 0, "t1": 0, "t2": 0},
        ],
    })
    _derive_pin_lists(cfg)

    # Rich sample Snips controls so Buttons/Droid Control showcase sequences,
    # native sounds, commands, safety, and analog triggers right away.
    btns = cfg["buttons"]
    btns[0]["p"] = {"t": 19, "n": "Scream & Panels"}
    btns[0]["l"] = {"t": 17, "x": 0, "y": 0, "r": "happy/whistle"}
    btns[1]["p"] = {"t": 17, "x": 0, "y": 0, "r": "happy/chirp"}
    btns[2]["p"] = {"t": 18, "x": 0, "b": "ASTRO", "c": "DM:PIES"}
    btns[3]["p"] = {"t": 21, "x": 0, "tg": "g:Utility Arms"}
    btns[6]["p"] = {"t": 0}  # Alt hold on Right Bumper (btn 7)
    btns[6]["l"] = {"t": 12} # Long press -> E-stop / Resume
    btns[8]["p"] = {"t": 17, "x": 0, "y": 0, "r": "ack"}
    btns[9]["p"] = {"t": 9, "x": 0}
    btns[24]["p"] = {"t": 0}
    btns[25]["p"] = {"t": 17, "x": 0, "y": 0, "r": "beep"}
    if not (cfg["snips_bindings"][0]["u"]):
        cfg["snips_bindings"][0] = {"u": 1, "s": 0, "src": 0, "t": 8, "a": 0, "min": 0, "max": 100, "inv": 0, "p": "Pie Panels", "ap": "Lower Panels"}
    if not (cfg["snips_bindings"][1]["u"]):
        cfg["snips_bindings"][1] = {"u": 1, "s": 1, "src": 0, "t": 5, "a": 0, "min": 0, "max": 100, "inv": 0, "p": "", "ap": ""}

    capi_boards = [b for b in copy.deepcopy(_CAPI_BOARDS) if b["id"] != "PERI"]
    capi_boards.append({
        "id": "PERI", "name": "Periscope Lifter", "type": "ESP32-C3", "firmware": "0.3.0+g51c0a9e",
        "date": "2026-12-12", "status": "reporting", "link": "can", "node": 30, "unsaved": False,
        "caps": [{"name": "CMD", "version": 1, "count": 8}, {"name": "CANFW", "version": 1, "count": None}],
        "prefixes": ["PS:"],
    })

    sounds = []
    for f, n, fmt, sz in _MOCK_SOUNDS:
        ref = f"{f}/{n}" if f else n
        sounds.append({
            "folder": f, "name": n, "format": fmt, "size": sz,
            "duration_ms": _MOCK_SOUND_DUR_MS.get(ref, 1200),
        })

    info = dict(_info)
    info.update({
        "board":             board["board"],
        "board_rev":         board["board_rev"],
        "can_available":     True,
        "main_serial_label": board["mainSerialLabel"],
        "main_serial_tag":   board["mainSerialTag"],
        "serial1_label": board["serialLabels"][0],
        "serial1_tag": board["serialTags"][0],
        "serial2_label": board["serialLabels"][1],
        "serial2_tag": board["serialTags"][1],
        "reset_reason":      "power on",
        "reset_unexpected":  False,
        "estop":             False,
        "dome_state":        "homed",
        "dome_hall_active":  False,
        "dome_hall_count":  3,
        "dome_homing_failed": False,
        "dome_error":        None,
        "audio":             cfg["audiohw"],
        "sstr_used":         len(cfg["sstr"]),
        "serial1_role":      "roboclaw",
        "serial2_role":      "maestro",
        "main_serial_role":  "wcb",
        "xbee_drive":        True,
        "xbee_dome":         True,
        "snips_right_batt":     84,
        "snips_left_batt":      76,
        "snips_right_charging": False,
        "snips_left_charging":  False,
        "bt_connected":      False,
        "debugmode":         False,
        "power_seen":        True,
        "powerstop":         False,
        "poweralert":        None,
    })

    dps_state = copy.deepcopy(_dps)
    c2 = dps_state["circuits"][1]
    c2.update({
        "flags": 0x0201,
        "soc": 82,
        "preset_id": 2,
        "preset_name": _DPS_PRESETS[1]["name"],
        "vbat_mv": 24100,
        "vout_mv": 24050,
        "rest_mv": 24250,
        "capacity_mah": 12000,
        "capacity_learned": True,
        "used_mah": 2160,
        "alert": None,
    })
    for p in c2["params"]:
        if p["name"] == "BATT_PRESET":
            p["value"] = 2

    return {
        "board":          board,
        "info":           info,
        "config":         cfg,
        "configText":     _config_files["current"],
        "whatsnew":       {"from": _whatsnew["from"], "pending": False, "notes": _SAMPLE_NOTES},
        "sounds":         sounds,
        "folders":        list(_MOCK_FOLDERS),
        "hcrWavs":        [{"n": n, "ms": ms, "name": name} for n, ms, name in _HCR_WAVS],
        "sequencesText":  _INITIAL_SEQUENCES_TXT.replace(
            "ev=0|2800|1000|audio_emote|0|1|HCR Happy Strong",
            "ev=0|2800|1200|audio_native|happy/chirp|chirp.wav",
        ),
        "capiBoards":     capi_boards,
        "capiCommands":   copy.deepcopy(_CAPI_COMMANDS),
        "capiServos":     copy.deepcopy(_CAPI_SERVOS),
        "capiAxes":       copy.deepcopy(_CAPI_AXES),
        "capiLights":     copy.deepcopy(_CAPI_LIGHTS),
        "capiTelem":      copy.deepcopy(_CAPI_TELEM),
        "capiParams":     copy.deepcopy(_CAPI_PARAMS),
        "capiRegistered": ["ASTRO", "BODY", "PERI"],
        "servosStore": {
            "overrides": [{"board": b, "index": idx, **ov} for (b, idx), ov in sorted(_servos_store["overrides"].items())],
            "manual":    copy.deepcopy(_servos_store["manual"]),
            "groups":    copy.deepcopy(_servos_store.get("groups", [])),
            "next_id":   _servos_store["next_id"],
        },
        "dpsPresets":     copy.deepcopy(_DPS_PRESETS),
        "dps":            dps_state,
        "dpsPeaks":       {"1": _dps_peaks(1), "2": _dps_peaks(2)},
        "powerLogs":      dict(_POWER_LOGS),
        "logFiles":       dict(_LOG_FILES),
        "xbee":           dict(_xbee_at_state),
        "bt":             dict(_bt_state),
        "monitorLines": [
            {"t": "Monitor initialized", "c": "info"},
            {"t": f"Loaded {len(cfg['sstr'])} commands from config", "c": "info"},
            {"t": "CAN bus running @ 1 Mbit/s (node 10)", "c": "info"},
            {"t": "Dome driver ready @ RoboClaw 128", "c": "info"},
        ],
    }


if __name__ == "__main__":
    print(f"Amidala web UI  —  dev server")
    print(f"  Serving : {_WEB_DIR}")
    print(f"  Open    : http://localhost:{_PORT}")
    print(f"  Stop    : Ctrl+C\n")
    httpd = HTTPServer(("", _PORT), _Handler)
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\nStopped.")
