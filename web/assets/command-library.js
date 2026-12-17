// command-library.js -- the command library (#335).
//
// Known commands for the boards a droid sends commands to, so the Commands
// page can build a command string from a form instead of from memory. Pure
// data: adding a device or a command needs no firmware change, only an edit
// here and `python3 scripts/embed_web.py`. It is served from flash, so keep
// it small.
//
// Every command comes from its project's own documentation or source, cited
// in the device's "src". Don't add a command from memory.
//
// Shape (strict JSON after "COMMAND_LIBRARY =", so test_command_library can
// read it too):
//   devices[]: {id, name, note?, src: [citations], cmds: [...]}
//   cmds[]:    {id, name, desc, t: template, p?: [params]}
//   t:         the command's text, with {key} where each parameter goes.
//              Every {key} is a parameter, and every parameter is used once.
//   defs:      {name: param, ...} parameters several of the device's commands
//              share; a command's param {k, use: name} is that one.
//   params[]:  {k: key, n: label, then one of:
//                c: [[value, label], ...]   a choice
//                min, max, w?               a whole number; w pads it with
//                                           leading zeros to w digits
//                len, ml?, chars            text: at most len characters
//                                           (at least ml, default 1), from
//                                           the regex class `chars`
//              o: 1 makes it optional: left out it adds nothing; given, it
//              adds pre + value + post. d is the value the form starts on.
//
// A template is the device's real syntax, delimiters and all: whether a
// command fits this droid's delimiter (serialdelim) is the picker's check,
// not the library's.
var COMMAND_LIBRARY = {"devices": [
{
"id": "amidala",
"name": "Maestro on Amidala's port",
"note": "A Pololu Maestro wired to Amidala's own serial port (Serial Ports page). Leave the device number out to use the one set there.",
"src": ["Amidala include/maestro_command.h (#332, #334)", "Pololu Maestro Servo Controller User's Guide (0J40), sections 5.c, 5.e, 5.f"],
"defs": {
 "dev": {"n": "Device number", "min": 0, "max": 127, "o": 1},
 "ch": {"n": "Channel", "min": 0, "max": 23, "d": 0}
},
"cmds": [
 {"id": "sub", "name": "Run subroutine", "desc": "Restarts the Maestro's script at a subroutine, optionally with a number pushed on its stack.", "t": "MA{dev},sub,{n}{par}", "p": [{"k": "dev", "use": "dev"}, {"k": "n", "n": "Subroutine", "min": 0, "max": 127, "d": 0}, {"k": "par", "n": "Parameter", "min": 0, "max": 16383, "o": 1, "pre": ","}]},
 {"id": "stop", "name": "Stop script", "desc": "Stops the running script.", "t": "MA{dev},stopScript", "p": [{"k": "dev", "use": "dev"}]},
 {"id": "home", "name": "Go home", "desc": "Sends every channel to its home position.", "t": "MA{dev},goHome", "p": [{"k": "dev", "use": "dev"}]},
 {"id": "target", "name": "Move servo", "desc": "Moves a channel to a target in quarter-microseconds (6000 = 1500 µs); 0 turns it off.", "t": "MA{dev},setTarget,{ch},{v}", "p": [{"k": "dev", "use": "dev"}, {"k": "ch", "use": "ch"}, {"k": "v", "n": "Target (¼ µs)", "min": 0, "max": 16383, "d": 6000}]},
 {"id": "speed", "name": "Servo speed", "desc": "Limits a channel's speed; 0 is unlimited.", "t": "MA{dev},setSpeed,{ch},{v}", "p": [{"k": "dev", "use": "dev"}, {"k": "ch", "use": "ch"}, {"k": "v", "n": "Speed", "min": 0, "max": 16383, "d": 0}]},
 {"id": "accel", "name": "Servo acceleration", "desc": "Limits a channel's acceleration; 0 is unlimited.", "t": "MA{dev},setAccel,{ch},{v}", "p": [{"k": "dev", "use": "dev"}, {"k": "ch", "use": "ch"}, {"k": "v", "n": "Acceleration", "min": 0, "max": 255, "d": 0}]}
]
},
{
"id": "dome",
"name": "Dome drive",
"note": "Amidala's dome commands. A button or saved command runs them on Amidala; another board can send them over the main serial port, the WCB mesh or CAN. Needs a RoboClaw dome, and nothing moves while the e-stop, a power stop or switched-off dome motors hold it.",
"src": ["Amidala include/amidala_command.h (P3.7)"],
"cmds": [
 {"id": "dome-angle", "name": "Dome to angle", "desc": "Turns the dome to an angle; 0 is the front.", "t": "AM,DOME,{a}", "p": [{"k": "a", "n": "Angle", "min": 0, "max": 359, "d": 0}]},
 {"id": "dome-turn", "name": "Turn dome by", "desc": "Turns the dome by some degrees from where it is.", "t": "AM,DOME,{s}{n}", "p": [{"k": "s", "n": "Direction", "c": [["+", "+ (angle up)"], ["-", "- (angle down)"]]}, {"k": "n", "n": "Degrees", "min": 1, "max": 359, "d": 45}]},
 {"id": "dome-front", "name": "Dome to front", "desc": "Turns the dome to the front.", "t": "AM,DOME,FRONT"},
 {"id": "dome-home", "name": "Find dome home", "desc": "Runs the homing sweep again.", "t": "AM,DOME,HOME"},
 {"id": "dome-stop", "name": "Stop dome", "desc": "Stops the dome, and random movement with it.", "t": "AM,DOME,STOP"},
 {"id": "dome-random", "name": "Random dome", "desc": "Turns random dome movement on or off.", "t": "AM,DOME,RANDOM,{v}", "p": [{"k": "v", "n": "Random", "c": [["ON", "On"], ["OFF", "Off"]]}]},
 {"id": "dome-pause", "name": "Pause dome automation", "desc": "Holds automatic dome movement while a sequence runs (30 seconds when left out).", "t": "AM,DOME,PAUSE{s}", "p": [{"k": "s", "n": "Seconds", "min": 1, "max": 300, "o": 1, "pre": ","}]},
 {"id": "dome-resume", "name": "Resume dome automation", "desc": "Ends the pause.", "t": "AM,DOME,RESUME"}
]
},
{
"id": "sounds",
"name": "Sounds",
"note": "Amidala's audio commands. A button or saved command runs them on Amidala; another board can send them over the main serial port, the WCB mesh or CAN. Volume, mute and stop work on whichever audio board is set; playing a sound by name needs Amidala's own player (full V2).",
"src": ["Amidala include/amidala_command.h (P3.7)"],
"cmds": [
 {"id": "audio-play", "name": "Play sound", "desc": "Plays a sound from Amidala's sound library now: a name (beep), a folder and name (happy/chirp), or a folder for a random sound from it (happy). Amidala's own player only (full V2).", "t": "AM,AUDIO,PLAY,{r}", "p": [{"k": "r", "n": "Sound", "len": 79, "chars": "A-Za-z0-9 _/().,'&!#+=@~-"}]},
 {"id": "audio-stop", "name": "Stop sound", "desc": "Stops what's playing.", "t": "AM,AUDIO,STOP"},
 {"id": "audio-vol", "name": "Set volume", "desc": "Sets the volume (the volume wheel's channels on an HCR). Not saved: it lasts until the next change or restart.", "t": "AM,AUDIO,VOL,{v}", "p": [{"k": "v", "n": "Volume", "min": 0, "max": 100, "d": 50}]},
 {"id": "audio-vol-step", "name": "Turn volume up or down", "desc": "Turns the volume up or down by a step, kept to 0-100.", "t": "AM,AUDIO,VOL,{s}{n}", "p": [{"k": "s", "n": "Direction", "c": [["+", "+ (up)"], ["-", "- (down)"]]}, {"k": "n", "n": "Step", "min": 1, "max": 100, "d": 10}]},
 {"id": "audio-mute", "name": "Mute", "desc": "Mutes or unmutes the sound; unmuting brings the volume back.", "t": "AM,AUDIO,MUTE,{v}", "p": [{"k": "v", "n": "Mute", "c": [["ON", "On"], ["OFF", "Off"], ["TOGGLE", "Toggle"]]}]}
]
},
{
"id": "astropixels",
"name": "AstroPixels",
"note": "AstroPixelsPlus firmware: Marcduino commands on its Serial2 header at 9600 baud.",
"src": ["github.com/reeltwo/AstroPixelsPlus README.md, MarcduinoPanel.h and MarcduinoSequence.h at 09ec5eb (2026-01-11)"],
"defs": {
 "logics": {"n": "Logics", "c": [["0", "All"], ["1", "Front"], ["2", "Rear"]]},
 "display": {"n": "Display", "c": [["1", "Top front"], ["2", "Bottom front"], ["3", "Rear"]]},
 "panels": {"n": "Panels", "c": [["00", "All"], ["01", "Group 1"], ["02", "Group 2"], ["03", "Group 3"], ["04", "Group 4"], ["05", "Group 5"], ["06", "Group 6"], ["07", "Group 7"], ["08", "Group 8"], ["09", "Group 9"], ["10", "Group 10"], ["11", "Top panels"], ["12", "Bottom panels"]]},
 "holo": {"n": "Holo", "c": [["1", "Front"], ["2", "Rear"], ["3", "Top"]]}
},
"cmds": [
 {"id": "logics", "name": "Logic display mode", "desc": "Sets the logic displays to an effect.", "t": "@{l}T{m}", "p": [{"k": "l", "use": "logics"}, {"k": "m", "n": "Mode", "c": [["1", "Normal"], ["2", "Flashing color"], ["3", "Alarm"], ["4", "Failure"], ["5", "Red alert"], ["6", "Leia"], ["11", "March"]]}]},
 {"id": "effect", "name": "Logic effect", "desc": "Runs a logic engine effect with a color, speed and length.", "t": "@APLE{l}{e}{c}{s}{n}", "p": [{"k": "l", "use": "logics"}, {"k": "e", "n": "Effect", "c": [["00", "Normal"], ["01", "Alarm"], ["02", "Failure"], ["03", "Leia"], ["04", "March"], ["05", "Single color"], ["06", "Flashing color"], ["07", "Flip flop color"], ["08", "Flip flop alt"], ["09", "Color swap"], ["10", "Rainbow"], ["11", "Red alert"], ["12", "Mic bright"], ["13", "Mic rainbow"], ["14", "Lights out"], ["15", "Display text"], ["16", "Text scrolling left"], ["17", "Text scrolling right"], ["18", "Text scrolling up"], ["19", "Roaming pixel"], ["21", "Vertical scan line"], ["22", "Fire"], ["23", "PSI color wipe"], ["99", "Random"]]}, {"k": "c", "n": "Color", "c": [["0", "Default"], ["1", "Red"], ["2", "Orange"], ["3", "Yellow"], ["4", "Green"], ["5", "Cyan"], ["6", "Blue"], ["7", "Purple"], ["8", "Magenta"], ["9", "Pink"]]}, {"k": "s", "n": "Speed", "min": 1, "max": 9, "d": 5}, {"k": "n", "n": "Seconds (00 = continuous)", "min": 0, "max": 99, "w": 2, "d": 0}]},
 {"id": "text", "name": "Logic text", "desc": "Scrolls text left across a logic display.", "t": "@{l}M{s}", "p": [{"k": "l", "use": "display"}, {"k": "s", "n": "Text", "len": 20, "chars": "A-Za-z0-9 "}]},
 {"id": "font", "name": "Logic font", "desc": "Sets a logic display's font.", "t": "@{l}P{f}", "p": [{"k": "l", "use": "display"}, {"k": "f", "n": "Font", "c": [["60", "Latin"], ["61", "Aurabesh"]]}]},
 {"id": "open", "name": "Open panels", "desc": "Opens a panel group.", "t": ":OP{g}", "p": [{"k": "g", "use": "panels"}]},
 {"id": "close", "name": "Close panels", "desc": "Closes a panel group.", "t": ":CL{g}", "p": [{"k": "g", "use": "panels"}]},
 {"id": "flutter", "name": "Flutter panels", "desc": "Flutters a panel group.", "t": ":OF{g}", "p": [{"k": "g", "n": "Panels", "c": [["00", "All"], ["01", "Group 1"], ["02", "Group 2"], ["03", "Group 3"], ["04", "Group 4"], ["05", "Group 5"], ["06", "Group 6"], ["07", "Group 7"], ["08", "Group 8"], ["09", "Group 9"], ["10", "Group 10"]]}]},
 {"id": "sequence", "name": "Sequence", "desc": "Runs a built-in Marcduino sequence.", "t": ":SE{s}", "p": [{"k": "s", "n": "Sequence", "c": [["00", "Stop"], ["01", "Scream"], ["02", "Wave"], ["03", "Smirk wave"], ["04", "Open-close wave"], ["05", "Beep cantina"], ["06", "Short circuit"], ["07", "Cantina"], ["08", "Leia message"], ["09", "Disco"], ["50", "Scream, no panels"], ["51", "Scream, panels"], ["52", "Wave, panels"], ["53", "Smirk wave, panels"], ["54", "Open wave"], ["55", "Marching ants"], ["56", "Faint"], ["57", "Rhythmic"]]}]},
 {"id": "holo", "name": "Holo light", "desc": "Turns a holoprojector's light on or off.", "t": "*{a}0{h}", "p": [{"k": "a", "n": "Light", "c": [["ON", "On"], ["OF", "Off"]]}, {"k": "h", "use": "holo"}]},
 {"id": "holo-reset", "name": "Reset holos", "desc": "Resets all holoprojectors.", "t": "*ST00"},
 {"id": "holo-random", "name": "Holo random move", "desc": "Moves a holoprojector to a random position.", "t": "*RD0{h}", "p": [{"k": "h", "use": "holo"}]},
 {"id": "holo-effect", "name": "Holo effect", "desc": "Runs a light effect on a holoprojector.", "t": "*HPS{e}0{h}", "p": [{"k": "e", "n": "Effect", "c": [["3", "Pulse"], ["6", "Rainbow"]]}, {"k": "h", "use": "holo"}]},
 {"id": "holo-position", "name": "Holo position", "desc": "Points a holoprojector at a preset position.", "t": "*HP{p}0{h}", "p": [{"k": "p", "n": "Position", "c": [["0", "Down"], ["1", "Center"], ["2", "Up"], ["3", "Left"], ["4", "Upper left"], ["5", "Lower left"], ["6", "Right"], ["7", "Upper right"], ["8", "Lower right"]]}, {"k": "h", "use": "holo"}]},
 {"id": "holo-nod", "name": "Holo nod", "desc": "Nods a holoprojector.", "t": "*HN0{h}", "p": [{"k": "h", "use": "holo"}]}
]
},
{
"id": "flthyhp",
"name": "FlthyHP holoprojectors",
"note": "Serial at 9600 baud. The optional |seconds runs a command for that long.",
"src": ["github.com/ryan-sondgeroth/FlthyHPs README.md, docs/README.md and PCA9685/FlthyHPs_v2.1.ino at aea19d8 (2026-04-07)"],
"defs": {
 "holos": {"n": "Holos", "c": [["F", "Front"], ["R", "Rear"], ["T", "Top"], ["A", "All"], ["X", "Front and rear"], ["Y", "Front and top"], ["Z", "Rear and top"]]},
 "secs": {"n": "Seconds", "min": 1, "max": 999, "o": 1, "pre": "|"},
 "color": {"n": "Color", "c": [["0", "Random"], ["1", "Red"], ["2", "Yellow"], ["3", "Green"], ["4", "Cyan"], ["5", "Blue"], ["6", "Magenta"], ["7", "Orange"], ["8", "Purple"], ["9", "White"]]}
},
"cmds": [
 {"id": "leia", "name": "Leia", "desc": "Random shades of blue, like Leia's hologram.", "t": "{d}001{t}", "p": [{"k": "d", "use": "holos"}, {"k": "t", "use": "secs"}]},
 {"id": "projector", "name": "Color projector", "desc": "Like Leia, in a color.", "t": "{d}002{c}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "c", "use": "color"}, {"k": "t", "use": "secs"}]},
 {"id": "pulse", "name": "Dim pulse", "desc": "A color slowly pulses on and off.", "t": "{d}003{c}{s}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "c", "use": "color"}, {"k": "s", "n": "Speed", "min": 0, "max": 9, "d": 5}, {"k": "t", "use": "secs"}]},
 {"id": "cycle", "name": "Cycle", "desc": "Cycles the LEDs in a color.", "t": "{d}004{c}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "c", "use": "color"}, {"k": "t", "use": "secs"}]},
 {"id": "solid", "name": "Solid color", "desc": "Sets the LEDs to one color.", "t": "{d}005{c}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "c", "use": "color"}, {"k": "t", "use": "secs"}]},
 {"id": "rainbow", "name": "Rainbow", "desc": "Runs the rainbow sequence.", "t": "{d}006{t}", "p": [{"k": "d", "use": "holos"}, {"k": "t", "use": "secs"}]},
 {"id": "short", "name": "Short circuit", "desc": "The LEDs flash, slowing over time.", "t": "{d}007{c}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "c", "use": "color"}, {"k": "t", "use": "secs"}]},
 {"id": "clear", "name": "Clear LEDs", "desc": "Clears the LEDs and sets the automatic LED twitch and the off color.", "t": "{d}0{m}", "p": [{"k": "d", "use": "holos"}, {"k": "m", "n": "Then", "c": [["96", "Auto off, no off color"], ["971", "Auto default, no off color"], ["972", "Auto random, no off color"], ["98", "Auto off, off color"], ["991", "Auto default, off color"], ["992", "Auto random, off color"]]}]},
 {"id": "position", "name": "Move to position", "desc": "Sends the holos to a preset position.", "t": "{d}101{p}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "p", "n": "Position", "c": [["0", "Down"], ["1", "Center"], ["2", "Up"], ["3", "Left"], ["4", "Upper left"], ["5", "Lower left"], ["6", "Right"], ["7", "Upper right"], ["8", "Lower right"]]}, {"k": "t", "use": "secs"}]},
 {"id": "random", "name": "Random position", "desc": "Sends the holos to a random position.", "t": "{d}104{t}", "p": [{"k": "d", "use": "holos"}, {"k": "t", "use": "secs"}]},
 {"id": "wag", "name": "Wag", "desc": "Wags the holos.", "t": "{d}10{w}{t}", "p": [{"k": "d", "use": "holos"}, {"k": "w", "n": "Direction", "c": [["5", "Left and right"], ["6", "Up and down"]]}, {"k": "t", "use": "secs"}]},
 {"id": "twitch", "name": "Auto twitch", "desc": "Turns the automatic servo twitch off or on.", "t": "{d}19{e}", "p": [{"k": "d", "use": "holos"}, {"k": "e", "n": "Twitch", "c": [["8", "Off"], ["9", "On"]]}]},
 {"id": "special", "name": "Special sequence", "desc": "Runs a combined LED and servo sequence on all holos.", "t": "S{s}", "p": [{"k": "s", "n": "Sequence", "c": [["1", "Leia mode"], ["4", "Clear, all off, no off color"], ["5", "Clear, auto default, no off color"], ["6", "Clear, auto random, no off color"], ["7", "Clear, all off, off color"], ["8", "Clear, auto default, off color"], ["9", "Clear, auto random, off color"]]}]}
]
},
{
"id": "psipro",
"name": "PSI Pro",
"note": "Maxstang's PSI Pro, JawaLite commands. Its serial runs at 2400 baud unless the sketch was built for 9600.",
"src": ["github.com/nhutchison/PSIPro README.md, version 1.7 (5e80597, 2020-12-30)"],
"cmds": [
 {"id": "mode", "name": "Pattern", "desc": "Plays a pattern, then goes back to the default one.", "t": "@{a}T{m}{t}", "p": [{"k": "a", "n": "PSIs", "c": [["0", "All"], ["4", "Front"], ["5", "Rear"]]}, {"k": "m", "n": "Pattern", "c": [["0", "Off"], ["1", "Default (swipe)"], ["2", "Flash"], ["3", "Alarm"], ["4", "Short circuit"], ["5", "Scream"], ["6", "Leia message"], ["7", "I heart U"], ["8", "Quarter panel sweep"], ["9", "Heart / pulse monitor"], ["10", "Star Wars title scroll"], ["11", "Imperial March"], ["12", "Disco ball"], ["13", "Disco ball, forever"], ["14", "Rebel symbol"], ["15", "Knight Rider"], ["16", "White, forever"], ["17", "Red, forever"], ["18", "Green, forever"], ["19", "Lightsaber battle"], ["20", "Star Wars intro"], ["21", "VU meter"], ["92", "VU meter, forever"]]}, {"k": "t", "n": "Seconds", "min": 1, "max": 99, "o": 1, "pre": "|"}]},
 {"id": "default", "name": "Default pattern", "desc": "Goes back to the default (swipe) pattern.", "t": "@0D"},
 {"id": "always", "name": "Pattern length", "desc": "Whether a pattern ends after its time or plays until the next command.", "t": "@0P{v}", "p": [{"k": "v", "n": "Patterns", "c": [["0", "End after their time"], ["1", "Play until the next command"]]}]},
 {"id": "pot", "name": "Brightness control", "desc": "Uses the brightness knob, or the brightness set by command.", "t": "@1P{v}", "p": [{"k": "v", "n": "Brightness from", "c": [["0", "The knob"], ["1", "Commands"]]}]},
 {"id": "bright", "name": "Brightness, saved", "desc": "Sets the brightness and saves it on the PSI.", "t": "@2P{v}", "p": [{"k": "v", "n": "Brightness", "min": 0, "max": 200, "d": 20}]},
 {"id": "bright-temp", "name": "Brightness, for now", "desc": "Sets the brightness without saving it; 0 goes back to the saved one.", "t": "@3P{v}", "p": [{"k": "v", "n": "Brightness", "min": 0, "max": 200, "d": 0}]}
]
},
{
"id": "wcb",
"name": "WCB",
"note": "Wireless Communication Board. Uses the WCB's default command character ';'. 'On WCB' sends the command to another WCB on the mesh.",
"src": ["github.com/greghulette/Wireless_Communication_Board-WCB wiki Command-Reference, MP3-Trigger, WLED-Control and HCR-Vocalizer pages at fa3a96b (2026-12-06), firmware v7.1.2", "MP3 Trigger tracks 1-255: SparkFun MP3 Trigger Hookup Guide V2.4, serial control protocol", "WLED presets 1-250: kno.wled.ge JSON API"],
"defs": {
 "wcb": {"n": "On WCB", "min": 1, "max": 20, "o": 1, "pre": ";W", "post": ","},
 "maestro": {"n": "Maestro", "c": [["0", "All"], ["1", "1"], ["2", "2"], ["3", "3"], ["4", "4"], ["5", "5"], ["6", "6"], ["7", "7"], ["8", "8"], ["9", "This WCB's"]]},
 "ch": {"n": "Channel", "min": 0, "max": 23, "d": 0},
 "track": {"n": "Track", "min": 1, "max": 255, "d": 1},
 "wled": {"n": "WLED", "min": 1, "max": 9, "d": 1}
},
"cmds": [
 {"id": "serial", "name": "Send to a serial port", "desc": "Sends text out one of a WCB's serial ports.", "t": "{w};S{port}{s}", "p": [{"k": "w", "use": "wcb"}, {"k": "port", "n": "Port", "min": 1, "max": 5, "d": 1}, {"k": "s", "n": "Text", "len": 60, "chars": " -~"}]},
 {"id": "seq", "name": "Stored sequence", "desc": "Runs a command sequence stored on the WCB.", "t": "{w};SEQ{key}", "p": [{"k": "w", "use": "wcb"}, {"k": "key", "n": "Name", "len": 15, "chars": "A-Za-z0-9"}]},
 {"id": "m-sub", "name": "Maestro subroutine", "desc": "Runs a Maestro script subroutine, optionally with a number pushed on its stack.", "t": ";M{m},sub,{n}{par}", "p": [{"k": "m", "use": "maestro"}, {"k": "n", "n": "Subroutine", "min": 0, "max": 127, "d": 0}, {"k": "par", "n": "Parameter", "min": 0, "max": 16383, "o": 1, "pre": ","}]},
 {"id": "m-target", "name": "Maestro move servo", "desc": "Moves a channel to a target in quarter-microseconds (6000 = 1500 µs).", "t": ";M{m},setTarget,{ch},{v}", "p": [{"k": "m", "use": "maestro"}, {"k": "ch", "use": "ch"}, {"k": "v", "n": "Target (¼ µs)", "min": 0, "max": 16383, "d": 6000}]},
 {"id": "m-speed", "name": "Maestro servo speed", "desc": "Limits a channel's speed; 0 is unlimited.", "t": ";M{m},setSpeed,{ch},{v}", "p": [{"k": "m", "use": "maestro"}, {"k": "ch", "use": "ch"}, {"k": "v", "n": "Speed", "min": 0, "max": 16383, "d": 0}]},
 {"id": "m-accel", "name": "Maestro servo acceleration", "desc": "Limits a channel's acceleration; 0 is unlimited.", "t": ";M{m},setAccel,{ch},{v}", "p": [{"k": "m", "use": "maestro"}, {"k": "ch", "use": "ch"}, {"k": "v", "n": "Acceleration", "min": 0, "max": 255, "d": 0}]},
 {"id": "m-home", "name": "Maestro go home", "desc": "Sends every channel to its home position.", "t": ";M{m},goHome", "p": [{"k": "m", "use": "maestro"}]},
 {"id": "m-stop", "name": "Maestro stop script", "desc": "Stops the running Maestro script.", "t": ";M{m},stopScript", "p": [{"k": "m", "use": "maestro"}]},
 {"id": "mp3-play", "name": "MP3 Trigger play", "desc": "Plays a track on the WCB's MP3 Trigger, by file name order.", "t": "{w};A,PLAY,{n}", "p": [{"k": "w", "use": "wcb"}, {"k": "n", "use": "track"}]},
 {"id": "mp3-stop", "name": "MP3 Trigger stop", "desc": "Stops the MP3 Trigger.", "t": "{w};A,STOP", "p": [{"k": "w", "use": "wcb"}]},
 {"id": "mp3-vol", "name": "MP3 Trigger volume", "desc": "Sets the MP3 Trigger's volume: 0 is loudest, 64 silent.", "t": "{w};A,VOL,{v}", "p": [{"k": "w", "use": "wcb"}, {"k": "v", "n": "Volume (0 loudest)", "min": 0, "max": 64, "d": 20}]},
 {"id": "dfp-folder", "name": "DFPlayer play", "desc": "Plays /folder/track.mp3 on the WCB's DFPlayer Mini.", "t": "{w};D,FOLDER,{f},{n}", "p": [{"k": "w", "use": "wcb"}, {"k": "f", "n": "Folder", "min": 1, "max": 99, "d": 1}, {"k": "n", "use": "track"}]},
 {"id": "dfp-stop", "name": "DFPlayer stop", "desc": "Stops the DFPlayer Mini.", "t": "{w};D,STOP", "p": [{"k": "w", "use": "wcb"}]},
 {"id": "dfp-vol", "name": "DFPlayer volume", "desc": "Sets the DFPlayer's volume: 0 is silent, 30 loudest.", "t": "{w};D,VOL,{v}", "p": [{"k": "w", "use": "wcb"}, {"k": "v", "n": "Volume (30 loudest)", "min": 0, "max": 30, "d": 20}]},
 {"id": "hcr-stim", "name": "HCR emotion", "desc": "Stimulates an emotion on the WCB's HCR Vocalizer.", "t": "{w};H,STIM,{e},{l}", "p": [{"k": "w", "use": "wcb"}, {"k": "e", "n": "Emotion", "c": [["H", "Happy"], ["S", "Sad"], ["M", "Mad"], ["C", "Scared"]]}, {"k": "l", "n": "Strength", "c": [["MOD", "Moderate"], ["STRONG", "Strong"]]}]},
 {"id": "hcr-overload", "name": "HCR overload", "desc": "Plays the overload (electrocution) vocalization.", "t": "{w};H,OVERLOAD", "p": [{"k": "w", "use": "wcb"}]},
 {"id": "hcr-muse", "name": "HCR muse", "desc": "Turns musing off, on, or the other way.", "t": "{w};H,MUSE,{v}", "p": [{"k": "w", "use": "wcb"}, {"k": "v", "n": "Muse", "c": [["0", "Off"], ["1", "On"], ["TOGGLE", "Toggle"]]}]},
 {"id": "hcr-play", "name": "HCR play WAV", "desc": "Plays a WAV file by number on channel A or B.", "t": "{w};H,PLAY,{ch},{n}", "p": [{"k": "w", "use": "wcb"}, {"k": "ch", "n": "Channel", "c": [["A", "A"], ["B", "B"]]}, {"k": "n", "n": "File", "min": 0, "max": 9999, "d": 0}]},
 {"id": "hcr-vol", "name": "HCR volume", "desc": "Sets a channel's volume.", "t": "{w};H,VOL,{ch},{v}", "p": [{"k": "w", "use": "wcb"}, {"k": "ch", "n": "Channel", "c": [["V", "Vocalizer"], ["A", "A"], ["B", "B"]]}, {"k": "v", "n": "Volume", "min": 0, "max": 100, "d": 80}]},
 {"id": "hcr-stop", "name": "HCR stop", "desc": "Stops all HCR audio and emotes.", "t": "{w};H,STOP", "p": [{"k": "w", "use": "wcb"}]},
 {"id": "wled-power", "name": "WLED power", "desc": "Turns a WLED node on, off, or the other way.", "t": ";L{id},{v}", "p": [{"k": "id", "use": "wled"}, {"k": "v", "n": "Power", "c": [["ON", "On"], ["OFF", "Off"], ["TOGGLE", "Toggle"]]}]},
 {"id": "wled-preset", "name": "WLED preset", "desc": "Recalls a preset made in WLED's own web page.", "t": ";L{id},PS,{n}", "p": [{"k": "id", "use": "wled"}, {"k": "n", "n": "Preset", "min": 1, "max": 250, "d": 1}]},
 {"id": "wled-bri", "name": "WLED brightness", "desc": "Sets a WLED node's brightness.", "t": ";L{id},BRI,{v}", "p": [{"k": "id", "use": "wled"}, {"k": "v", "n": "Brightness", "min": 0, "max": 255, "d": 128}]},
 {"id": "wled-color", "name": "WLED color", "desc": "Sets a WLED node to a solid color, RRGGBB in hex (RRGGBBWW for RGBW).", "t": ";L{id},COL,{v}", "p": [{"k": "id", "use": "wled"}, {"k": "v", "n": "Color (hex)", "len": 8, "ml": 6, "chars": "0-9A-Fa-f"}]}
]
}
]};
