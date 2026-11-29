// Teachers.h - "Find a teacher": where is a teacher right now, and how do I get there?
//
//   assets/campus/teachers.json  each teacher's department, cabin and weekly timetable (see the file)
//   live status                  teachers override the timetable from their phone, PIN protected:
//                                http://<pc>:8080/staff  ("In a meeting", "On leave", ... for 1-4 h or today)
//   /find                        read-only page for students' phones: who is where, right now
//
// Where is a teacher now?   1) their live status, if it has not expired
//                           2) the timetable slot at this day and time (class, lab, meeting, ...)
//                           3) during working hours: in their cabin (expected, no class now)
//                           4) otherwise: after hours
//
// Threads: the web server calls http() from its own threads. Everything it reads is either fixed
// after load() (teachers, names, PINs) or guarded by `mx` (live statuses, events, the /where snapshot).
#pragma once
#include "Campus.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace staff {

enum Kind { CLASS, LAB, CABIN, MEETING, BUSY, CAMPUS, LEAVE, AWAY, OFF, KIND_COUNT };

inline const char* kindLabel(int k) {
    static const char* n[KIND_COUNT] = {"In class", "In a lab", "In cabin", "In a meeting", "Busy",
                                        "Elsewhere on campus", "On leave", "Out of campus", "After hours"};
    return n[(k >= 0 && k < KIND_COUNT) ? k : OFF];
}
inline const char* kindCode(int k) {      // used in teachers.json ("type") and by the status page
    static const char* c[KIND_COUNT] = {"class", "lab", "cabin", "meeting", "busy", "campus", "leave", "away", "off"};
    return c[(k >= 0 && k < KIND_COUNT) ? k : OFF];
}
inline glm::vec3 kindColour(int k) {
    switch (k) {
        case CLASS:   return {1.00f, 0.62f, 0.20f};
        case LAB:     return {0.75f, 0.50f, 1.00f};
        case CABIN:   return {0.30f, 0.85f, 0.40f};
        case MEETING:
        case BUSY:    return {0.95f, 0.35f, 0.30f};
        case CAMPUS:  return {0.35f, 0.65f, 1.00f};
        default:      return {0.60f, 0.60f, 0.62f};
    }
}
inline bool onSite(int k) { return k != LEAVE && k != AWAY && k != OFF; }

inline const char* dayName(int d) {
    static const char* n[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
    return n[((d % 7) + 7) % 7];
}
inline int parseDay(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    for (int d = 0; d < 7; ++d) {
        std::string n = dayName(d);
        for (char& c : n) c = (char)std::tolower((unsigned char)c);
        if (s.compare(0, 3, n) == 0) return d;
    }
    return -1;
}
inline int parseTime(const std::string& s) {      // "09:30" -> minutes since midnight, -1 if invalid
    int h, m;
    if (std::sscanf(s.c_str(), "%d:%d", &h, &m) == 2 && h >= 0 && h <= 24 && m >= 0 && m < 60 && h * 60 + m <= 24 * 60) return h * 60 + m;
    return -1;
}
inline std::string fmtTime(int minutes) {
    char b[8];
    std::snprintf(b, sizeof b, "%02d:%02d", (minutes / 60) % 24, minutes % 60);
    return b;
}

inline long long epochNow() { return (long long)std::time(nullptr); }
inline std::tm localTime(long long t) {
    std::time_t tt = (std::time_t)t;
    std::tm r{};
#ifdef _WIN32
    localtime_s(&r, &tt);
#else
    localtime_r(&tt, &r);
#endif
    return r;
}
inline int weekday(const std::tm& tm) { return (tm.tm_wday + 6) % 7; }        // 0 = Monday
inline int minuteOfDay(const std::tm& tm) { return tm.tm_hour * 60 + tm.tm_min; }
inline long long endOfDay(long long t) {
    std::tm tm = localTime(t);
    tm.tm_hour = 23; tm.tm_min = 59; tm.tm_sec = 59; tm.tm_isdst = -1;
    return (long long)std::mktime(&tm);
}

struct Slot { int day = 0, start = 0, end = 0, kind = CLASS; std::string course, room; int building = -1; };
struct Teacher {
    std::string id, name, designation, department, cabinRoom, pin;
    int cabin = -1;                       // building index of the cabin
    std::vector<Slot> slots;              // sorted by day, then start time
};
struct Live { int kind = CABIN; int building = -1; std::string note; long long until = 0, setAt = 0; };

// The answer to "where is this teacher now?"
struct Now {
    int kind = OFF;
    int building = -1;                    // building index, -1 = not in a known building
    std::string where;                    // "Room CS-105, CSE Department"
    std::string what;                     // course, or the teacher's own note
    std::string until;                    // "until 11:00"
    std::string next;                     // "Next: 14:00 Lab ..."
    bool live = false;                    // confirmed by the teacher (not just the timetable)
    long long liveSetAt = 0;
    int slot = -1;                        // index into Teacher::slots of the current slot, -1 if none
};

class Directory {
public:
    std::vector<Teacher> teachers;
    std::string note;
    int workStart = 9 * 60, workEnd = 17 * 60, lunchStart = -1, lunchEnd = -1;
    bool workDay[7] = {true, true, true, true, true, true, false};

    std::string placeName(int b) const { return b >= 0 && b < (int)names.size() ? names[b] : std::string(); }
    int find(const std::string& id) const {
        for (size_t i = 0; i < teachers.size(); ++i) if (teachers[i].id == id) return (int)i;
        return -1;
    }

    bool load(const std::string& path, const Campus& campus) {
        names.clear();
        for (size_t i = 0; i < campus.buildings.size(); ++i) {
            const BuildingInfo& b = campus.buildings[i];
            names.push_back(!b.shortName.empty() ? b.shortName : !b.name.empty() ? b.name : "Building " + std::to_string(i + 1));
        }
        std::ifstream f(path);
        if (!f) { std::printf("No teacher data at %s (Find a teacher is disabled)\n", path.c_str()); return false; }
        nlohmann::json j;
        try { f >> j; } catch (const std::exception& e) { std::printf("Bad teachers.json: %s\n", e.what()); return false; }
        try {
            note = j.value("note", "");
            if (j.contains("workHours")) {
                const auto& w = j["workHours"];
                if (w.contains("days")) {
                    for (bool& d : workDay) d = false;
                    for (const auto& d : w["days"]) { int k = parseDay(d.get<std::string>()); if (k >= 0) workDay[k] = true; }
                }
                int s = parseTime(w.value("start", "09:00")), e = parseTime(w.value("end", "17:00"));
                if (s >= 0 && e > s) { workStart = s; workEnd = e; }
                if (w.contains("lunch") && w["lunch"].size() == 2) {
                    int a = parseTime(w["lunch"][0].get<std::string>()), b = parseTime(w["lunch"][1].get<std::string>());
                    if (a >= 0 && b > a) { lunchStart = a; lunchEnd = b; }
                }
            }
            for (const auto& t : j["teachers"]) {
                Teacher te;
                te.id = t.value("id", "");
                te.name = t.value("name", "");
                if (te.id.empty() || te.name.empty() || find(te.id) >= 0) { std::printf("teachers.json: skipping a teacher without a unique id/name\n"); continue; }
                te.designation = t.value("designation", "");
                te.department = t.value("department", "");
                te.pin = t.value("pin", "");
                if (t.contains("cabin")) {
                    te.cabin = findBuilding(campus, t["cabin"].value("building", ""));
                    te.cabinRoom = t["cabin"].value("room", "");
                }
                for (const auto& s : t.value("timetable", nlohmann::json::array())) {
                    Slot sl;
                    sl.day = parseDay(s.value("day", ""));
                    sl.start = parseTime(s.value("start", ""));
                    sl.end = parseTime(s.value("end", ""));
                    if (sl.day < 0 || sl.start < 0 || sl.end <= sl.start) {
                        std::printf("teachers.json: %s has a timetable entry with a bad day/time, skipped\n", te.id.c_str());
                        continue;
                    }
                    std::string type = s.value("type", "class");
                    sl.kind = CLASS;
                    for (int k = 0; k < KIND_COUNT; ++k) if (type == kindCode(k)) sl.kind = k;
                    sl.course = s.value("course", "");
                    sl.room = s.value("room", "");
                    std::string bn = s.value("building", "");
                    sl.building = bn.empty() ? te.cabin : findBuilding(campus, bn);
                    te.slots.push_back(sl);
                }
                std::sort(te.slots.begin(), te.slots.end(), [](const Slot& a, const Slot& b) {
                    return a.day != b.day ? a.day < b.day : a.start < b.start; });
                teachers.push_back(te);
            }
        } catch (const std::exception& e) {
            std::printf("teachers.json: %s\n", e.what());
        }
        // the buildings a teacher can choose on the status page: named campus buildings, one per name
        places.clear();
        for (size_t i = 0; i < campus.buildings.size(); ++i) {
            const BuildingInfo& b = campus.buildings[i];
            if (!b.inCampus || b.name.empty()) continue;
            bool dup = false;
            for (int p : places) if (names[p] == names[i]) dup = true;
            if (!dup) places.push_back((int)i);
        }
        std::sort(places.begin(), places.end(), [&](int a, int b) { return names[a] < names[b]; });
        nlohmann::json info;
        info["teachers"] = nlohmann::json::array();
        for (const Teacher& t : teachers) info["teachers"].push_back({{"id", t.id}, {"name", t.name}, {"department", t.department}});
        info["places"] = nlohmann::json::array();
        for (int p : places) info["places"].push_back({{"b", p}, {"name", names[p]}});
        info["kinds"] = nlohmann::json::array();
        for (int k = 0; k < KIND_COUNT; ++k) if (k != OFF) info["kinds"].push_back({{"code", kindCode(k)}, {"label", kindLabel(k)}});
        infoJson = dump(info);
        std::printf("Loaded %zu teachers from %s\n", teachers.size(), path.c_str());
        return !teachers.empty();
    }

    // ---------------------------------------------------------------- where is teacher t?
    Now resolve(int ti, int day, int minute, long long epoch) const {
        const Teacher& t = teachers[ti];
        Now r;
        const Slot* next = nullptr;
        for (const Slot& s : t.slots) if (s.day == day && s.start > minute) { next = &s; break; }   // sorted
        if (next) r.next = "Next: " + fmtTime(next->start) + " " + (next->course.empty() ? kindLabel(next->kind) : next->course) +
                           (next->room.empty() ? "" : " (" + next->room + ")");
        else if (workDay[day]) r.next = "Nothing else on the timetable today";

        Live lv;
        if (liveStatus(ti, lv, epoch)) {
            r.kind = lv.kind; r.live = true; r.liveSetAt = lv.setAt; r.what = lv.note;
            if (onSite(lv.kind)) {
                r.building = lv.building >= 0 ? lv.building : (lv.kind == CABIN ? t.cabin : -1);
                if (r.building < 0) r.where = "On campus";
                else r.where = (r.building == t.cabin && lv.kind == CABIN && !t.cabinRoom.empty() ? t.cabinRoom + ", " : "") + placeName(r.building);
            }
            r.until = "until " + fmtTime(minuteOfDay(localTime(lv.until)));
            return r;
        }
        for (size_t k = 0; k < t.slots.size(); ++k) {
            const Slot& s = t.slots[k];
            if (s.day != day || minute < s.start || minute >= s.end) continue;
            r.kind = s.kind; r.slot = (int)k;
            r.building = s.building;
            r.where = (s.room.empty() ? "" : s.room + ", ") + placeName(s.building);
            r.what = s.course;
            r.until = "until " + fmtTime(s.end);
            return r;
        }
        if (workDay[day] && minute >= workStart && minute < workEnd) {
            if (lunchStart >= 0 && minute >= lunchStart && minute < lunchEnd) {
                r.kind = CAMPUS; r.where = "On campus"; r.what = "Lunch break"; r.until = "until " + fmtTime(lunchEnd);
                return r;
            }
            r.kind = CABIN; r.building = t.cabin;
            r.where = (t.cabinRoom.empty() ? "" : t.cabinRoom + ", ") + placeName(t.cabin);
            int end = workEnd;
            if (next && next->start < end) end = next->start;
            if (lunchStart > minute && lunchStart < end) end = lunchStart;
            r.what = "No class now: expected in the cabin";
            r.until = "free until " + fmtTime(end);
            return r;
        }
        r.kind = OFF;
        r.what = workDay[day] ? "Working hours " + fmtTime(workStart) + " - " + fmtTime(workEnd) : std::string("Not a working day");
        return r;
    }

    bool liveStatus(int ti, Live& out, long long epoch) const {
        std::lock_guard<std::mutex> l(mx);
        auto it = live.find(ti);
        if (it == live.end() || it->second.until <= epoch) return false;
        out = it->second;
        return true;
    }
    void clearLive(int ti) { std::lock_guard<std::mutex> l(mx); live.erase(ti); }
    void setLive(int ti, const Live& lv) { std::lock_guard<std::mutex> l(mx); live[ti] = lv; }

    // messages for the PC screen ("Dr X: In a meeting"), produced by the web server threads
    bool popEvent(std::string& msg) {
        std::lock_guard<std::mutex> l(mx);
        if (events.empty()) return false;
        msg = events.front(); events.pop_front();
        return true;
    }

    // Main thread, about once a second: the data /where serves. Always at the REAL clock, even when
    // the app shows a simulated time (the phones ask about now).
    void updateSnapshot() {
        long long now = epochNow();
        std::tm tm = localTime(now);
        int day = weekday(tm), minute = minuteOfDay(tm);
        nlohmann::json j;
        j["clock"] = std::string(dayName(day)) + " " + fmtTime(minute);
        j["note"] = note;
        j["teachers"] = nlohmann::json::array();
        for (size_t i = 0; i < teachers.size(); ++i) {
            const Teacher& t = teachers[i];
            Now n = resolve((int)i, day, minute, now);
            glm::vec3 c = kindColour(n.kind);
            char hex[8];
            std::snprintf(hex, sizeof hex, "#%02x%02x%02x", int(c.r * 255), int(c.g * 255), int(c.b * 255));
            j["teachers"].push_back({{"id", t.id}, {"name", t.name}, {"designation", t.designation}, {"department", t.department},
                                     {"status", kindLabel(n.kind)}, {"code", kindCode(n.kind)}, {"colour", hex},
                                     {"where", n.where}, {"what", n.what}, {"until", n.until}, {"next", n.next}, {"live", n.live}});
        }
        std::string s = dump(j);
        std::lock_guard<std::mutex> l(mx);
        snapshot = s;
    }

    // ---------------------------------------------------------------- web pages (PhoneVR::extra)
    bool http(const std::string& path, const std::string& query, std::string& type, std::string& body, int& code) {
        code = 200;
        type = "application/json";
        if (path == "/find") { type = "text/html; charset=utf-8"; body = findPage(); return true; }
        if (path == "/staff") { type = "text/html; charset=utf-8"; body = staffPage(); return true; }
        if (path == "/where") { std::lock_guard<std::mutex> l(mx); body = snapshot; return true; }
        if (path == "/staff/info") { body = infoJson; return true; }
        if (path == "/staff/set") { body = setFromWeb(query, code); return true; }
        return false;
    }

private:
    std::vector<std::string> names;       // display name of every building (copied at load)
    std::vector<int> places;              // buildings offered on the status page
    std::string infoJson;
    mutable std::mutex mx;
    std::map<int, Live> live;
    std::deque<std::string> events;
    std::map<int, std::pair<int, long long>> fails;   // wrong PINs per teacher: count, locked until
    std::string snapshot = "{\"clock\":\"\",\"teachers\":[]}";

    static std::string dump(const nlohmann::json& j) {   // never throws on bad UTF-8 from a phone
        return j.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
    }

    // by full name or short name (case-insensitive); with several matches the largest campus building
    static int findBuilding(const Campus& c, const std::string& want) {
        if (want.empty()) return -1;
        auto low = [](std::string s) { for (char& ch : s) ch = (char)std::tolower((unsigned char)ch); return s; };
        std::string w = low(want);
        int best = -1;
        for (size_t i = 0; i < c.buildings.size(); ++i) {
            const BuildingInfo& b = c.buildings[i];
            if (low(b.name) != w && low(b.shortName) != w) continue;
            if (best < 0 || (b.inCampus && !c.buildings[best].inCampus) ||
                (b.inCampus == c.buildings[best].inCampus && b.area > c.buildings[best].area)) best = (int)i;
        }
        if (best < 0) std::printf("teachers.json: no building called '%s' on the map\n", want.c_str());
        return best;
    }

    static std::string param(const std::string& q, const std::string& key) {
        size_t p = 0;
        while (p <= q.size()) {
            size_t e = q.find('&', p); if (e == std::string::npos) e = q.size();
            size_t eq = q.find('=', p);
            if (eq != std::string::npos && eq < e && q.compare(p, eq - p, key) == 0 && eq - p == key.size()) return urlDecode(q.substr(eq + 1, e - eq - 1));
            p = e + 1;
        }
        return "";
    }
    static std::string urlDecode(const std::string& s) {
        std::string r;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '+') r += ' ';
            else if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
                r += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
                i += 2;
            } else r += s[i];
        }
        return r;
    }
    static bool toInt(const std::string& s, int& out) {
        if (s.empty() || s.size() > 9) return false;
        char* end = nullptr;
        long v = std::strtol(s.c_str(), &end, 10);
        if (*end) return false;
        out = (int)v;
        return true;
    }
    static std::string cleanNote(const std::string& s) {
        std::string r;
        for (unsigned char c : s) if (c >= 0x20 && c != 0x7f) r += (char)c;
        if (r.size() > 80) {
            size_t n = 80;
            while (n > 0 && ((unsigned char)r[n] & 0xC0) == 0x80) --n;     // don't cut a UTF-8 character in half
            r.resize(n);
        }
        return r;
    }

    std::string setFromWeb(const std::string& q, int& code) {
        auto reply = [](bool ok, const std::string& msg) { nlohmann::json j; j["ok"] = ok; j["msg"] = msg; return dump(j); };
        int t = find(param(q, "id"));
        if (t < 0) { code = 400; return reply(false, "Unknown teacher"); }
        long long now = epochNow();
        {
            std::lock_guard<std::mutex> l(mx);
            auto& f = fails[t];
            if (f.second > now) { code = 429; return reply(false, "Too many wrong PINs. Wait a minute and try again."); }
            if (teachers[t].pin.empty() || param(q, "pin") != teachers[t].pin) {
                if (++f.first >= 5) { f.first = 0; f.second = now + 60; }        // 5 wrong PINs: locked for a minute
                code = 403;
                return reply(false, "Wrong PIN");
            }
            f.first = 0;
        }
        const std::string& name = teachers[t].name;
        std::string k = param(q, "k");
        if (k == "clear") {
            std::lock_guard<std::mutex> l(mx);
            live.erase(t);
            events.push_back(name + ": following the timetable again");
            return reply(true, "Cleared. Your timetable is used again.");
        }
        int kind = -1;
        for (int i = 0; i < KIND_COUNT; ++i) if (i != OFF && k == kindCode(i)) kind = i;
        if (kind < 0) { code = 400; return reply(false, "Unknown status"); }
        int b = -1, h = 0;
        if (toInt(param(q, "b"), b) && std::find(places.begin(), places.end(), b) == places.end()) b = -1;
        if (!onSite(kind)) b = -1;
        if (!toInt(param(q, "h"), h) || h < 0 || h > 12) h = 0;
        Live lv;
        lv.kind = kind; lv.building = b; lv.note = cleanNote(param(q, "n")); lv.setAt = now;
        lv.until = h > 0 ? now + h * 3600LL : endOfDay(now);
        std::string until = fmtTime(minuteOfDay(localTime(lv.until)));
        std::string where = b >= 0 ? " (" + names[b] + ")" : "";
        {
            std::lock_guard<std::mutex> l(mx);
            live[t] = lv;
            events.push_back(name + ": " + kindLabel(kind) + where + " until " + until);
        }
        return reply(true, std::string("Saved: ") + kindLabel(kind) + where + " until " + until);
    }

    static const char* style() {
        return "body{margin:0;font-family:sans-serif;background:#111820;color:#eee}"
               "header{padding:14px 16px;background:#1d2a38;position:sticky;top:0}"
               "h1{font-size:19px;margin:0 0 8px}"
               "input,select,button{width:100%;box-sizing:border-box;font-size:17px;padding:10px;border-radius:8px;border:0;margin:4px 0 10px}"
               "button{background:#3b7be0;color:#fff}button.alt{background:#45505c}"
               "label{display:block;color:#9ab;font-size:13px}"
               ".t{padding:12px 16px;border-bottom:1px solid #263240}.n{font-weight:bold;font-size:16px}"
               ".d{color:#9ab;font-size:13px}.s{margin-top:4px;font-size:15px}.m{color:#bbb;font-size:13px;margin-top:2px}"
               ".dot{display:inline-block;width:10px;height:10px;border-radius:5px;margin-right:6px}"
               "#clock,#msg{color:#9ab;font-size:13px}main{padding:12px 16px}";
    }

    static std::string findPage() {
        return std::string(R"HTML(<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Find a teacher</title><style>)HTML") + style() + R"HTML(</style></head><body>
<header><h1>Find a teacher</h1><input id="q" placeholder="Name or department" autocomplete="off"><div id="clock"></div></header>
<div id="list"></div>
<script>
let data={teachers:[]};
const q=document.getElementById('q'),list=document.getElementById('list'),clock=document.getElementById('clock');
function el(tag,cls,text){const e=document.createElement(tag);if(cls)e.className=cls;if(text!==undefined)e.textContent=text;return e;}
function render(){
 const f=q.value.toLowerCase(); list.textContent='';
 for(const t of data.teachers){
  if(f&&!(t.name+' '+t.department).toLowerCase().includes(f)) continue;
  const d=el('div','t'); d.appendChild(el('div','n',t.name)); d.appendChild(el('div','d',t.designation+', '+t.department));
  const s=el('div','s'), dot=el('span','dot'); dot.style.background=t.colour; s.appendChild(dot);
  s.appendChild(document.createTextNode(t.status+(t.where?' - '+t.where:'')+(t.live?' (confirmed by the teacher)':'')));
  d.appendChild(s);
  const m=[t.what,t.until,t.next].filter(x=>x).join(' | '); if(m) d.appendChild(el('div','m',m));
  list.appendChild(d);
 }
 clock.textContent='As of '+data.clock+'. Timetable-based unless confirmed by the teacher.';
}
async function load(){try{const r=await fetch('/where',{cache:'no-store'}); data=await r.json(); render();}
 catch(e){clock.textContent='Cannot reach the campus PC';}}
q.oninput=render; load(); setInterval(load,15000);
</script></body></html>)HTML";
    }

    static std::string staffPage() {
        return std::string(R"HTML(<!DOCTYPE html><html><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Staff status</title><style>)HTML") + style() + R"HTML(</style></head><body>
<header><h1>Staff status</h1><div id="clock">Tell students where you are. It overrides your timetable until it expires.</div></header>
<main>
<label>Teacher<select id="t"></select></label>
<label>PIN<input id="pin" type="password" inputmode="numeric" autocomplete="off"></label>
<label>Status<select id="k"></select></label>
<label>Where (optional)<select id="b"><option value="-1">My cabin / not specified</option></select></label>
<label>For<select id="h"><option value="1">1 hour</option><option value="2">2 hours</option><option value="4">4 hours</option><option value="0" selected>Rest of today</option></select></label>
<label>Note for students (optional)<input id="n" maxlength="80" placeholder="e.g. Back at 3 pm"></label>
<button id="save">Update my status</button><button id="clear" class="alt">Back to my timetable</button>
<p id="msg"></p><p id="cur" class="m"></p>
</main>
<script>
const $=id=>document.getElementById(id);
function opt(sel,value,text){const o=document.createElement('option');o.value=value;o.textContent=text;sel.appendChild(o);}
async function current(){try{const r=await fetch('/where',{cache:'no-store'}),d=await r.json();
 const t=d.teachers.find(x=>x.id===$('t').value);
 $('cur').textContent=t?'Students now see: '+t.status+(t.where?' - '+t.where:'')+(t.until?' ('+t.until+')':''):'';}catch(e){}}
async function send(k){
 const p=new URLSearchParams({id:$('t').value,pin:$('pin').value,k:k,b:$('b').value,h:$('h').value,n:$('n').value});
 $('msg').textContent='Sending...';
 try{const r=await fetch('/staff/set?'+p.toString(),{cache:'no-store'}),d=await r.json(); $('msg').textContent=d.msg;}
 catch(e){$('msg').textContent='Cannot reach the campus PC';}
 setTimeout(current,1500);}
fetch('/staff/info',{cache:'no-store'}).then(r=>r.json()).then(d=>{
 for(const t of d.teachers) opt($('t'),t.id,t.name+' ('+t.department+')');
 for(const k of d.kinds) opt($('k'),k.code,k.label);
 for(const p of d.places) opt($('b'),p.b,p.name);
 try{const s=localStorage.getItem('vcTeacher'); if(s) $('t').value=s;}catch(e){}
 current();
}).catch(()=>{$('msg').textContent='Cannot reach the campus PC';});
$('t').onchange=()=>{try{localStorage.setItem('vcTeacher',$('t').value);}catch(e){} current();};
$('save').onclick=()=>send($('k').value);
$('clear').onclick=()=>send('clear');
</script></body></html>)HTML";
    }
};

} // namespace staff
