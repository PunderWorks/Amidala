// Checks web/assets/command-library.js, the command library (#335):
// its shape, and that every template,
// filled in with each parameter's limits, makes a command Amidala can store
// and send.
//
// The library is data for the web UI. It is strict JSON after
// "COMMAND_LIBRARY =", so this reads it with a small JSON reader of its own
// rather than adding a dependency to the native tests.

#include <unity.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "servos/maestro_command.h"
#include "console/amidala_command.h"

// ---- A small JSON reader -----------------------------------------------------

struct Json {
    enum Type { kNull, kBool, kNumber, kString, kArray, kObject } type = kNull;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json *get(const char *key) const {
        for (const auto &kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

struct JsonReader {
    const char *p;
    std::string error;

    void ws() { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++; }
    bool fail(const char *what) {
        if (error.empty()) error = what;
        return false;
    }

    bool string(std::string &out) {
        if (*p != '"') return fail("expected a string");
        p++;
        while (*p && *p != '"') {
            if (*p == '\\') {
                p++;
                switch (*p) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                default: return fail("unsupported escape");
                }
                p++;
            } else {
                out += *p++;
            }
        }
        if (*p != '"') return fail("unterminated string");
        p++;
        return true;
    }

    bool value(Json &v) {
        ws();
        if (*p == '{') {
            v.type = Json::kObject;
            p++;
            ws();
            if (*p == '}') { p++; return true; }
            for (;;) {
                ws();
                std::string key;
                if (!string(key)) return false;
                ws();
                if (*p++ != ':') return fail("expected ':'");
                Json child;
                if (!value(child)) return false;
                v.obj.push_back({key, child});
                ws();
                if (*p == ',') { p++; continue; }
                if (*p == '}') { p++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (*p == '[') {
            v.type = Json::kArray;
            p++;
            ws();
            if (*p == ']') { p++; return true; }
            for (;;) {
                Json child;
                if (!value(child)) return false;
                v.arr.push_back(child);
                ws();
                if (*p == ',') { p++; continue; }
                if (*p == ']') { p++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (*p == '"') { v.type = Json::kString; return string(v.str); }
        if (strncmp(p, "true", 4) == 0) { v.type = Json::kBool; v.b = true; p += 4; return true; }
        if (strncmp(p, "false", 5) == 0) { v.type = Json::kBool; p += 5; return true; }
        if (strncmp(p, "null", 4) == 0) { p += 4; return true; }
        if (*p == '-' || (*p >= '0' && *p <= '9')) {
            char *end;
            v.type = Json::kNumber;
            v.num = strtod(p, &end);
            p = end;
            return true;
        }
        return fail("unexpected character");
    }
};

// ---- Loading the library -----------------------------------------------------

static std::string readFile(const char *path) {
    std::string out;
    FILE *f = fopen(path, "rb");
    if (!f) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

static std::string sSource;
static Json sLib;
static std::string sLoadError;

static void loadLibrary() {
    sSource = readFile("web/assets/command-library.js");
    if (sSource.empty()) sSource = readFile("../web/assets/command-library.js");
    if (sSource.empty()) { sLoadError = "web/assets/command-library.js must be readable"; return; }
    const char *marker = "var COMMAND_LIBRARY = ";
    size_t at = sSource.find(marker);
    if (at == std::string::npos) { sLoadError = "no 'var COMMAND_LIBRARY = '"; return; }
    JsonReader r{sSource.c_str() + at + strlen(marker), ""};
    if (!r.value(sLib)) { sLoadError = "JSON: " + r.error; return; }
    r.ws();
    if (*r.p != ';') sLoadError = "expected ';' after the JSON";
}

// ---- The format's rules ------------------------------------------------------

static bool printableAscii(const std::string &s) {
    for (unsigned char c : s)
        if (c < 0x20 || c > 0x7E) return false;
    return true;
}

// The characters a text parameter's `chars` class allows, e.g. "A-Za-z0-9 ".
static std::string expandClass(const std::string &cls) {
    std::string out;
    for (size_t i = 0; i < cls.size(); i++) {
        if (i + 2 < cls.size() && cls[i + 1] == '-') {
            for (int c = (unsigned char)cls[i]; c <= (unsigned char)cls[i + 2]; c++) out += (char)c;
            i += 2;
        } else {
            out += cls[i];
        }
    }
    return out;
}

// A parameter with any `use` resolved against its device's defs.
struct Param {
    std::string key, label;
    std::vector<std::string> choices;  // a choice
    bool isNumber = false;
    long min = 0, max = 0, width = 0;  // a number
    bool isText = false;
    long len = 0, minLen = 1;          // text
    std::string chars;
    bool optional = false;
    std::string pre, post;
};

static std::string sProblem;  // the first thing wrong, for the failure message

static bool problem(const std::string &where, const std::string &what) {
    if (sProblem.empty()) sProblem = where + ": " + what;
    return false;
}

static bool number(const Json *j, long *out) {
    if (!j || j->type != Json::kNumber || j->num != (double)(long)j->num) return false;
    *out = (long)j->num;
    return true;
}

static bool readParam(const Json &raw, const Json *defs, const std::string &where, Param &out) {
    const Json *k = raw.get("k");
    if (!k || k->type != Json::kString || k->str.empty()) return problem(where, "a parameter without k");
    out.key = k->str;
    const Json *body = &raw;
    if (const Json *use = raw.get("use")) {
        const Json *def = defs ? defs->get(use->str.c_str()) : nullptr;
        if (!def) return problem(where, "no def named " + use->str);
        if (raw.obj.size() != 2) return problem(where, "a 'use' parameter has only k and use");
        body = def;
    }
    const Json *n = body->get("n");
    if (!n || n->type != Json::kString || n->str.empty()) return problem(where + " {" + out.key + "}", "no label n");
    out.label = n->str;
    int kinds = 0;
    if (const Json *c = body->get("c")) {
        kinds++;
        if (c->type != Json::kArray || c->arr.empty()) return problem(where, "an empty choice");
        std::set<std::string> seen;
        for (const Json &opt : c->arr) {
            if (opt.type != Json::kArray || opt.arr.size() != 2 || opt.arr[0].type != Json::kString ||
                opt.arr[1].type != Json::kString || opt.arr[0].str.empty() || opt.arr[1].str.empty())
                return problem(where, "a choice is [value, label]");
            if (!printableAscii(opt.arr[0].str)) return problem(where, "a choice value isn't printable ASCII");
            if (!seen.insert(opt.arr[0].str).second) return problem(where, "choice " + opt.arr[0].str + " twice");
            out.choices.push_back(opt.arr[0].str);
        }
    }
    if (body->get("min") || body->get("max")) {
        kinds++;
        out.isNumber = true;
        if (!number(body->get("min"), &out.min) || !number(body->get("max"), &out.max) || out.min > out.max)
            return problem(where, "a number needs whole min <= max");
        if (body->get("w") && !number(body->get("w"), &out.width)) return problem(where, "bad w");
        if (out.width && (long)std::to_string(out.max).size() > out.width)
            return problem(where, "w is narrower than max");
    }
    if (body->get("len")) {
        kinds++;
        out.isText = true;
        if (!number(body->get("len"), &out.len) || out.len < 1) return problem(where, "bad len");
        if (body->get("ml") && !number(body->get("ml"), &out.minLen)) return problem(where, "bad ml");
        if (out.minLen < 1 || out.minLen > out.len) return problem(where, "ml must be 1..len");
        const Json *chars = body->get("chars");
        if (!chars || chars->type != Json::kString || chars->str.empty()) return problem(where, "text needs chars");
        out.chars = expandClass(chars->str);
        if (!printableAscii(out.chars)) return problem(where, "chars must be printable ASCII");
    }
    if (kinds != 1) return problem(where + " {" + out.key + "}", "a parameter is exactly one of choice, number or text");
    if (const Json *o = body->get("o")) {
        long v;
        if (!number(o, &v) || v != 1) return problem(where, "o is 1 or absent");
        out.optional = true;
    }
    if (const Json *pre = body->get("pre")) out.pre = pre->str;
    if (const Json *post = body->get("post")) out.post = post->str;
    if ((!out.pre.empty() || !out.post.empty()) && !out.optional) return problem(where, "pre/post only on an optional");
    if (const Json *d = body->get("d")) {
        long v;
        if (!out.isNumber || !number(d, &v) || v < out.min || v > out.max)
            return problem(where + " {" + out.key + "}", "d must be a number in range");
    }
    return true;
}

// The values worth trying for one parameter: every choice, a number's limits,
// the shortest and longest text from its first and last allowed characters,
// and, if optional, leaving it out (an empty string here).
static std::vector<std::string> valuesOf(const Param &p, bool *hasAbsent) {
    std::vector<std::string> out = p.choices;
    char buf[32];
    if (p.isNumber) {
        snprintf(buf, sizeof(buf), "%0*ld", (int)p.width, p.min);
        out.push_back(buf);
        snprintf(buf, sizeof(buf), "%0*ld", (int)p.width, p.max);
        out.push_back(buf);
    }
    if (p.isText) {
        out.push_back(std::string((size_t)p.minLen, p.chars.front()));
        out.push_back(std::string((size_t)p.len, p.chars.back()));
    }
    *hasAbsent = p.optional;
    return out;
}

// Fills `tmpl`; a parameter missing from `values` is left out (optional).
static std::string fill(const std::string &tmpl, const std::vector<Param> &params,
                        const std::map<std::string, std::string> &values) {
    std::string out;
    for (size_t i = 0; i < tmpl.size(); i++) {
        if (tmpl[i] != '{') { out += tmpl[i]; continue; }
        size_t end = tmpl.find('}', i);
        std::string key = tmpl.substr(i + 1, end - i - 1);
        i = end;
        for (const Param &p : params) {
            if (p.key != key) continue;
            auto v = values.find(key);
            if (v != values.end()) out += (p.optional ? p.pre : "") + v->second + (p.optional ? p.post : "");
        }
    }
    return out;
}

// What makes a filled-in command one Amidala can store and send.
// `device`: "amidala" (Amidala's MA, Maestro commands) and "self" (Amidala's
// own AM, commands) must also pass Amidala's own parsers.
static bool commandOk(const std::string &where, const std::string &cmd, const std::string &device) {
    if (cmd.empty()) return problem(where, "an empty command");
    // SerialString::str is char[100].
    if (cmd.size() > 99) return problem(where, "longer than 99 characters: " + cmd);
    if (!printableAscii(cmd)) return problem(where, "not printable ASCII (no CR/LF): " + cmd);
    if (device == "dome" || device == "sounds" || device == "sequences" || device == "i2c" ||
        device == "bridges") {
        amcmd::Command c;
        if (!amcmd::isMine(cmd.c_str()) || amcmd::parse(cmd.c_str(), &c).result != amcmd::Result::kOk)
            return problem(where, "Amidala's own command parser refuses " + cmd);
    }
    if (device == "amidala") {
        maestro::Packet packet;
        if (maestro::parse(cmd.c_str(), maestro::kDefaultDevice, &packet) != maestro::Parse::kOk)
            return problem(where, "Amidala's Maestro parser refuses " + cmd);
    }
    return true;
}

struct Checked {
    int devices = 0, commands = 0, filled = 0;
};

static bool checkLibrary(Checked &count) {
    const Json *devices = sLib.get("devices");
    if (!devices || devices->type != Json::kArray || devices->arr.empty()) return problem("library", "no devices");
    std::set<std::string> deviceIds;
    for (const Json &dev : devices->arr) {
        const Json *id = dev.get("id");
        const Json *name = dev.get("name");
        const Json *src = dev.get("src");
        const Json *cmds = dev.get("cmds");
        if (!id || id->str.empty() || !name || name->str.empty()) return problem("library", "a device without id or name");
        std::string where = id->str;
        if (!deviceIds.insert(id->str).second) return problem(where, "device id used twice");
        // Every command set cites where it came from.
        if (!src || src->type != Json::kArray || src->arr.empty() || src->arr[0].str.empty())
            return problem(where, "no src");
        if (!cmds || cmds->type != Json::kArray || cmds->arr.empty()) return problem(where, "no cmds");
        const Json *defs = dev.get("defs");
        std::set<std::string> cmdIds;
        for (const Json &cmd : cmds->arr) {
            const Json *cid = cmd.get("id");
            const Json *t = cmd.get("t");
            if (!cid || cid->str.empty()) return problem(where, "a command without id");
            std::string cw = where + "/" + cid->str;
            if (!cmdIds.insert(cid->str).second) return problem(cw, "command id used twice");
            if (!cmd.get("name") || cmd.get("name")->str.empty()) return problem(cw, "no name");
            if (!cmd.get("desc") || cmd.get("desc")->str.empty()) return problem(cw, "no desc");
            if (!t || t->str.empty() || !printableAscii(t->str)) return problem(cw, "t must be printable ASCII");
            std::vector<Param> params;
            if (const Json *ps = cmd.get("p")) {
                for (const Json &raw : ps->arr) {
                    Param p;
                    if (!readParam(raw, defs, cw, p)) return false;
                    for (const Param &q : params)
                        if (q.key == p.key) return problem(cw, "parameter " + p.key + " twice");
                    params.push_back(p);
                }
            }
            // Every {key} is a parameter, used once; every parameter is used.
            std::map<std::string, int> uses;
            for (size_t i = 0; i < t->str.size(); i++) {
                if (t->str[i] == '}') return problem(cw, "a stray '}' in t");
                if (t->str[i] != '{') continue;
                size_t end = t->str.find('}', i);
                if (end == std::string::npos) return problem(cw, "an unclosed '{' in t");
                uses[t->str.substr(i + 1, end - i - 1)]++;
                i = end;
            }
            for (const auto &u : uses) {
                bool known = false;
                for (const Param &p : params) known = known || p.key == u.first;
                if (!known) return problem(cw, "{" + u.first + "} isn't a parameter");
                if (u.second != 1) return problem(cw, "{" + u.first + "} used more than once");
            }
            for (const Param &p : params)
                if (!uses.count(p.key)) return problem(cw, "parameter " + p.key + " isn't in t");

            // Fill it in: everything at its first value (optionals left out),
            // everything at its last, and each value of each parameter with
            // the rest at their last (the longest).
            const std::string &device = id->str;
            std::vector<std::vector<std::string>> vals;
            std::vector<bool> absent;
            for (const Param &p : params) {
                bool a;
                vals.push_back(valuesOf(p, &a));
                absent.push_back(a);
            }
            std::map<std::string, std::string> low, high;
            for (size_t i = 0; i < params.size(); i++) {
                if (!absent[i]) low[params[i].key] = vals[i].front();
                high[params[i].key] = vals[i].back();
            }
            if (!commandOk(cw, fill(t->str, params, low), device)) return false;
            if (!commandOk(cw, fill(t->str, params, high), device)) return false;
            count.filled += 2;
            for (size_t i = 0; i < params.size(); i++) {
                for (const std::string &v : vals[i]) {
                    std::map<std::string, std::string> one = high;
                    one[params[i].key] = v;
                    if (!commandOk(cw, fill(t->str, params, one), device)) return false;
                    count.filled++;
                }
                if (absent[i]) {
                    std::map<std::string, std::string> one = high;
                    one.erase(params[i].key);
                    if (!commandOk(cw, fill(t->str, params, one), device)) return false;
                    count.filled++;
                }
            }
            count.commands++;
        }
        count.devices++;
    }
    return true;
}

// ---- Tests -------------------------------------------------------------------

void setUp() {}
void tearDown() {}

void test_library_loads() {
    TEST_ASSERT_TRUE_MESSAGE(sLoadError.empty(), sLoadError.c_str());
}

void test_every_command_fills_in_to_a_valid_command() {
    TEST_ASSERT_TRUE_MESSAGE(sLoadError.empty(), sLoadError.c_str());
    Checked count;
    sProblem.clear();
    bool ok = checkLibrary(count);
    TEST_ASSERT_TRUE_MESSAGE(ok, sProblem.c_str());
    // The devices P3.1, P3.7, #351 and sequence porting asked for, and DroidCANBridge, so a bad edit can't quietly drop one.
    TEST_ASSERT_EQUAL(13, count.devices);
    TEST_ASSERT_TRUE(count.commands >= 50);
    TEST_ASSERT_TRUE(count.filled > count.commands * 3);
}

// It is served gzipped from flash (~6 KB compressed; ~26.8 KB uncompressed).
void test_library_stays_small() {
    TEST_ASSERT_TRUE_MESSAGE(sSource.size() < 32 * 1024, "command-library.js is over 32 KB");
}

// The checker itself catches what it should.
void test_checker_catches_mistakes() {
    struct Case { const char *json; const char *expect; };
    const Case cases[] = {
        {"{\"devices\":[{\"id\":\"x\",\"name\":\"X\",\"src\":[\"s\"],\"cmds\":[{\"id\":\"a\",\"name\":\"A\",\"desc\":\"d\",\"t\":\"A{n}\"}]}]}",
         "isn't a parameter"},
        {"{\"devices\":[{\"id\":\"x\",\"name\":\"X\",\"src\":[\"s\"],\"cmds\":[{\"id\":\"a\",\"name\":\"A\",\"desc\":\"d\",\"t\":\"A\",\"p\":[{\"k\":\"n\",\"n\":\"N\",\"min\":0,\"max\":9}]}]}]}",
         "isn't in t"},
        {"{\"devices\":[{\"id\":\"x\",\"name\":\"X\",\"src\":[\"s\"],\"cmds\":[{\"id\":\"a\",\"name\":\"A\",\"desc\":\"d\",\"t\":\"A{s}\",\"p\":[{\"k\":\"s\",\"n\":\"S\",\"len\":120,\"chars\":\"a-z\"}]}]}]}",
         "longer than 99"},
        {"{\"devices\":[{\"id\":\"x\",\"name\":\"X\",\"src\":[],\"cmds\":[{\"id\":\"a\",\"name\":\"A\",\"desc\":\"d\",\"t\":\"A\"}]}]}",
         "no src"},
        {"{\"devices\":[{\"id\":\"x\",\"name\":\"X\",\"src\":[\"s\"],\"cmds\":[{\"id\":\"a\",\"name\":\"A\",\"desc\":\"d\",\"t\":\"A{n}\",\"p\":[{\"k\":\"n\",\"n\":\"N\",\"min\":0,\"max\":100,\"w\":2}]}]}]}",
         "w is narrower"},
        {"{\"devices\":[{\"id\":\"amidala\",\"name\":\"X\",\"src\":[\"s\"],\"cmds\":[{\"id\":\"a\",\"name\":\"A\",\"desc\":\"d\",\"t\":\"MA,sub,{n}\",\"p\":[{\"k\":\"n\",\"n\":\"N\",\"min\":0,\"max\":128}]}]}]}",
         "Maestro parser refuses"},
    };
    Json saved = sLib;
    for (const Case &c : cases) {
        sLib = Json();
        JsonReader r{c.json, ""};
        TEST_ASSERT_TRUE(r.value(sLib));
        Checked count;
        sProblem.clear();
        TEST_ASSERT_FALSE(checkLibrary(count));
        TEST_ASSERT_TRUE_MESSAGE(sProblem.find(c.expect) != std::string::npos, sProblem.c_str());
    }
    sLib = saved;
}

int main(int, char **) {
    loadLibrary();
    UNITY_BEGIN();
    RUN_TEST(test_library_loads);
    RUN_TEST(test_every_command_fills_in_to_a_valid_command);
    RUN_TEST(test_library_stays_small);
    RUN_TEST(test_checker_catches_mistakes);
    return UNITY_END();
}
