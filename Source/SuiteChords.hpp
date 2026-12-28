// SPDX-License-Identifier: CC0-1.0
/*
 * SuiteChords.hpp: the chord playing now, shared between the suite's pieces on one computer without the host.
 *
 * Why: the suite's chords travel as SysEx on a track (packages/protocol), and some hosts drop SysEx between plug-ins
 * (Bitwig, checked 2026-12-28 with tools/clap-chords-check). So a piece that plays a progression (GloriArp, Progression
 * Studio) also leaves the chord it plays now in the suite library folder, where any piece can read it (Cushion keeps it
 * in its takes; Swoop follows it), whichever host or format they run in, in one process or several:
 *
 *   <library>/chords/<instance>.json, one file per sending instance, replaced at each change and every two seconds:
 *   { "format": "mtilt-chord-now", "formatVersion": 1, "from": "gloriarp", "instance": "…", "group": "",
 *     "symbol": "Dm7", "pcs": 549, "root": 2, "next": "G7", "at": <ns>, "seen": <ns>, "playing": true }
 *
 * at: when the chord started, seen: when the file was last written, both on the shared clock (steady_clock, the same
 * for every process on this computer: Source/Takes/ClockMarks.h in Vane). A file not written for ten seconds is a
 * sender that is gone. pcs: pitch classes as a mask, C = bit 0 (packages/protocol's ChordBody). group: as group takes
 * have it (LIBRARY_SPEC §8.5): a reader in a group listens to that group's senders and to senders with none.
 *
 * Also here, for both ends: a chord symbol's pitch classes (pcsOf), a name for a set of pitch classes (nameOf), and
 * held notes for a chord (voicing), for the suite's chord channel (16): the other route around such hosts, since they
 * pass notes.
 *
 * Plain C++17 and SuiteLibrary.hpp. Files are written and read off the audio thread. Vane carries a copy in Source/.
 */
#ifndef ENKERLI_SUITE_CHORDS_HPP_INCLUDED
#define ENKERLI_SUITE_CHORDS_HPP_INCLUDED

#include "SuiteLibrary.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace enkerli {
namespace suitechords {

namespace fs = std::filesystem;

inline int64_t steadyNanos()
{
    return (int64_t) std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Chord
{
    std::string from, instance, group, symbol, next;
    int pcs = -1, root = -1;
    int64_t at = 0, seen = 0;
    bool playing = true;
};

/** Where the files are (it may not exist yet); empty when no library folder is known. */
inline fs::path dir()
{
    const fs::path lib = suitelib::libraryDir();
    return lib.empty() ? fs::path() : lib / "chords";
}

/** A group's id from its name: lower case letters and digits, words joined by "-" (KeepCall.h's groupSlug). */
inline std::string groupSlug(const std::string& name)
{
    std::string out;
    bool gap = false;
    for (unsigned char c : name)
    {
        if (std::isalnum(c)) { if (gap && ! out.empty()) out += '-'; out += (char) std::tolower(c); gap = false; }
        else gap = true;
    }
    return out;
}
inline bool groupsMatch(const std::string& mine, const std::string& theirs)
{
    const auto a = groupSlug(mine), b = groupSlug(theirs);
    return a.empty() || b.empty() || a == b;
}

namespace detail {
inline std::string quote(const std::string& s)
{
    std::string o = "\"";
    for (char c : s)
    {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((unsigned char) c < 0x20) o += ' ';
        else o += c;
    }
    return o + "\"";
}
inline std::string text(const std::string& j, const std::string& key)
{
    const auto k = j.find("\"" + key + "\":");
    if (k == std::string::npos) return {};
    size_t i = j.find('"', k + key.size() + 3);
    if (i == std::string::npos || j.find_first_not_of(" ", k + key.size() + 3) != i) return {};
    std::string o;
    for (++i; i < j.size() && j[i] != '"'; ++i) { if (j[i] == '\\' && i + 1 < j.size()) ++i; o += j[i]; }
    return o;
}
inline int64_t number(const std::string& j, const std::string& key, int64_t fallback)
{
    const auto k = j.find("\"" + key + "\":");
    if (k == std::string::npos) return fallback;
    return std::strtoll(j.c_str() + k + key.size() + 3, nullptr, 10);
}
} // namespace detail

/** The file's text for a chord. */
inline std::string toJson(const Chord& c)
{
    std::ostringstream o;
    o << "{\"format\":\"mtilt-chord-now\",\"formatVersion\":1,\"from\":" << detail::quote(c.from)
      << ",\"instance\":" << detail::quote(c.instance) << ",\"group\":" << detail::quote(c.group)
      << ",\"symbol\":" << detail::quote(c.symbol) << ",\"pcs\":" << c.pcs << ",\"root\":" << c.root
      << ",\"next\":" << detail::quote(c.next) << ",\"at\":" << c.at << ",\"seen\":" << c.seen
      << ",\"playing\":" << (c.playing ? "true" : "false") << "}";
    return o.str();
}
inline bool fromJson(const std::string& j, Chord& c)
{
    if (detail::text(j, "format") != "mtilt-chord-now" || detail::number(j, "formatVersion", 0) != 1) return false;
    c.from = detail::text(j, "from"); c.instance = detail::text(j, "instance"); c.group = detail::text(j, "group");
    c.symbol = detail::text(j, "symbol"); c.next = detail::text(j, "next");
    c.pcs = (int) detail::number(j, "pcs", -1); c.root = (int) detail::number(j, "root", -1);
    c.at = detail::number(j, "at", 0); c.seen = detail::number(j, "seen", 0);
    c.playing = j.find("\"playing\":false") == std::string::npos;
    return ! c.instance.empty() && (! c.symbol.empty() || c.pcs >= 0);
}

/** Writes the chord as its instance's file (`seen` set to now): beside, then renamed, so a reader never sees half. */
inline bool write(Chord c, std::string& why)
{
    const fs::path d = dir();
    if (d.empty()) { why = "no library folder"; return false; }
    std::error_code ec;
    fs::create_directories(d, ec);
    std::string safe;
    for (char ch : c.instance) if (std::isalnum((unsigned char) ch) || ch == '-') safe += ch;
    if (safe.empty()) { why = "no instance id"; return false; }
    c.seen = steadyNanos();
    const fs::path f = d / (safe + ".json"), tmp = d / ("." + safe + ".json.tmp");
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (! o) { why = "could not write " + tmp.string(); return false; }
        o << toJson(c);
    }
    fs::rename(tmp, f, ec);
    if (ec) { why = ec.message(); fs::remove(tmp, ec); return false; }
    return true;
}

/** Removes an instance's file (it is going away). */
inline void forget(const std::string& instance)
{
    std::error_code ec;
    std::string safe;
    for (char ch : instance) if (std::isalnum((unsigned char) ch) || ch == '-') safe += ch;
    if (! safe.empty() && ! dir().empty()) fs::remove(dir() / (safe + ".json"), ec);
}

/** The chords senders left, written in the last `maxAge` seconds, newest change first. */
inline std::vector<Chord> recent(double maxAge = 10.0)
{
    std::vector<Chord> out;
    const fs::path d = dir();
    std::error_code ec;
    if (d.empty() || ! fs::is_directory(d, ec)) return out;
    const int64_t now = steadyNanos();
    for (const auto& e : fs::directory_iterator(d, ec))
    {
        const auto name = e.path().filename().string();
        if (name.empty() || name[0] == '.' || e.path().extension() != ".json") continue;
        std::ifstream in(e.path(), std::ios::binary);
        std::string j((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Chord c;
        if (fromJson(j, c) && now - c.seen <= (int64_t) (maxAge * 1.0e9)) out.push_back(c);
    }
    std::sort(out.begin(), out.end(), [](const Chord& a, const Chord& b) { return a.at > b.at; });
    return out;
}

// ── chords as pitch classes ──

/** A chord symbol's pitch classes (C = bit 0) and its root (0–11), or -1 when it can't be read. "Dm7", "Bbmaj7",
 *  "F#m7b5", "G7(b9)", "Csus4", "Eb/G" (the bass joins the set), "C♯°7", "A-7", "CΔ". */
inline int pcsOf(const std::string& symbolIn, int& root)
{
    root = -1;
    std::string s;
    for (size_t i = 0; i < symbolIn.size(); ++i)
    {
        const unsigned char c = (unsigned char) symbolIn[i];
        // the Unicode flat, sharp, diminished, half-diminished, triangle, minus: as ASCII
        if (c == 0xE2 && i + 2 < symbolIn.size())
        {
            const std::string u = symbolIn.substr(i, 3);
            if (u == "\xE2\x99\xAD") { s += 'b'; i += 2; continue; }
            if (u == "\xE2\x99\xAF") { s += '#'; i += 2; continue; }
            if (u == "\xE2\x88\x86" || u == "\xE2\x96\xB3") { s += "maj7"; i += 2; continue; }
            if (u == "\xE2\x88\x92") { s += 'm'; i += 2; continue; }
        }
        if (c == 0xC2 && i + 1 < symbolIn.size() && (unsigned char) symbolIn[i + 1] == 0xB0) { s += "dim"; ++i; continue; }
        if (c == 0xC3 && i + 1 < symbolIn.size() && (unsigned char) symbolIn[i + 1] == 0xB8) { s += "m7b5"; ++i; continue; }
        if (c == 0xCE && i + 1 < symbolIn.size() && (unsigned char) symbolIn[i + 1] == 0x94) { s += "maj7"; ++i; continue; }
        if (c != ' ' && c != '(' && c != ')' && c != ',') s += (char) c;
    }
    auto letter = [](char c) { static const int pc[] = { 9, 11, 0, 2, 4, 5, 7 }; return (c >= 'A' && c <= 'G') ? pc[c - 'A'] : -1; };
    auto note = [&](const std::string& t, size_t& i) {
        if (i >= t.size()) return -1;
        int p = letter((char) std::toupper((unsigned char) t[i]));
        if (p < 0) return -1;
        ++i;
        while (i < t.size() && (t[i] == '#' || t[i] == 'b')) { p += t[i] == '#' ? 1 : -1; ++i; }
        return ((p % 12) + 12) % 12;
    };
    size_t i = 0;
    const int r = note(s, i);
    if (r < 0) return -1;
    std::string q = s.substr(i), bassText;
    if (const auto slash = q.find('/'); slash != std::string::npos && slash + 1 < q.size() && letter((char) std::toupper((unsigned char) q[slash + 1])) >= 0)
    { bassText = q.substr(slash + 1); q = q.substr(0, slash); }
    auto take = [&](const char* t) { const auto k = q.find(t); if (k == std::string::npos) return false; q.erase(k, std::strlen(t)); return true; };
    auto starts = [&](const char* t) { return q.compare(0, std::strlen(t), t) == 0; };
    int third = 4, fifth = 7, seventh = -1;
    std::vector<int> extra;
    bool sus2 = false, sus4 = false;
    if (take("m7b5") || take("m7-5")) { third = 3; fifth = 6; seventh = 10; }
    else if (take("dim7")) { third = 3; fifth = 6; seventh = 9; }
    else if (take("dim")) { third = 3; fifth = 6; }
    else if (take("aug") || take("+")) fifth = 8;
    if (take("mMaj7") || take("mmaj7") || take("minmaj7") || take("mM7")) { third = 3; seventh = 11; }
    // minor: m, min, mi, - (but not maj)
    if (starts("min")) { q.erase(0, 3); third = 3; }
    else if (starts("mi") && ! starts("mix")) { q.erase(0, 2); third = 3; }
    else if (starts("m") && ! starts("ma")) { q.erase(0, 1); third = 3; }
    else if (starts("-")) { q.erase(0, 1); third = 3; }
    if (take("maj13") || take("M13")) { seventh = 11; extra.push_back(2); extra.push_back(9); }
    else if (take("maj11") || take("M11")) { seventh = 11; extra.push_back(2); extra.push_back(5); }
    else if (take("maj9") || take("M9")) { seventh = 11; extra.push_back(2); }
    else if (take("maj7") || take("Maj7") || take("M7") || take("ma7")) seventh = 11;
    else take("maj");
    if (take("sus2")) sus2 = true;
    if (take("sus4") || take("sus")) sus4 = true;
    if (take("add9") || take("add2")) extra.push_back(2);
    if (take("add11") || take("add4")) extra.push_back(5);
    if (take("b9")) extra.push_back(1);
    if (take("#9")) extra.push_back(3);
    if (take("#11")) extra.push_back(6);
    if (take("b13")) extra.push_back(8);
    if (take("b5")) fifth = 6;
    if (take("#5")) fifth = 8;
    if (take("69") || take("6/9")) { extra.push_back(9); extra.push_back(2); }
    if (take("13")) { if (seventh < 0) seventh = 10; extra.push_back(2); extra.push_back(9); }
    else if (take("11")) { if (seventh < 0) seventh = 10; extra.push_back(2); extra.push_back(5); }
    else if (take("9")) { if (seventh < 0) seventh = 10; extra.push_back(2); }
    if (take("6")) extra.push_back(9);
    if (take("7") && seventh < 0) seventh = (third == 3 && fifth == 6 && q.find("dim") != std::string::npos) ? 9 : 10;
    int mask = 1 << r;
    if (sus2) mask |= 1 << ((r + 2) % 12); else if (sus4) mask |= 1 << ((r + 5) % 12); else mask |= 1 << ((r + third) % 12);
    mask |= 1 << ((r + fifth) % 12);
    if (seventh >= 0) mask |= 1 << ((r + seventh) % 12);
    for (int e : extra) mask |= 1 << ((r + e) % 12);
    if (! bassText.empty()) { size_t k = 0; const int b = note(bassText, k); if (b >= 0) mask |= 1 << b; }
    root = r;
    return mask;
}

/** A name for a set of pitch classes over a bass (0–11, or -1): "Dm7", "G7", "Cmaj7", else the notes ("C E G#"). */
inline std::string nameOf(int pcs, int bass = -1)
{
    static const char* names[12] = { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    struct Shape { int mask; const char* suffix; };
    static const Shape shapes[] = {
        { 0x091, "" }, { 0x089, "m" }, { 0x049, "dim" }, { 0x111, "aug" }, { 0x0A1, "sus4" }, { 0x085, "sus2" },
        { 0x891, "maj7" }, { 0x491, "7" }, { 0x489, "m7" }, { 0x449, "m7b5" }, { 0x249, "dim7" }, { 0x889, "mMaj7" },
        { 0x291, "6" }, { 0x289, "m6" }, { 0x4A1, "7sus4" }, { 0x895, "maj9" }, { 0x495, "9" }, { 0x48D, "m9" },
        { 0x095, "add9" }, { 0x493, "7b9" },
    };
    pcs &= 0xFFF;
    if (pcs == 0) return {};
    auto rot = [](int m, int r) { return ((m >> r) | (m << (12 - r))) & 0xFFF; };
    const int order[13] = { bass, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
    for (int k = 0; k < 13; ++k)
    {
        const int r = order[k];
        if (r < 0 || ! (pcs & (1 << r))) continue;
        for (const auto& sh : shapes)
            if (rot(pcs, r) == sh.mask)
                return std::string(names[r]) + sh.suffix + (bass >= 0 && bass != r ? std::string("/") + names[bass] : std::string());
    }
    std::string o;
    for (int p = 0; p < 12; ++p) if (pcs & (1 << p)) { if (! o.empty()) o += ' '; o += names[p]; }
    return o;
}

/** Held notes for a chord on the chord channel: the root from C3 (48), the rest of its pitch classes above it in one
 *  octave. Up to 6 notes. */
inline std::vector<int> voicing(int pcs, int root)
{
    std::vector<int> out;
    if (pcs <= 0) return out;
    if (root < 0 || ! (pcs & (1 << root))) for (root = 0; root < 12 && ! (pcs & (1 << root)); ++root) {}
    for (int i = 0; i < 12 && out.size() < 6; ++i)
        if (pcs & (1 << ((root + i) % 12))) out.push_back(48 + root + i);
    return out;
}
} // namespace suitechords
} // namespace enkerli
#endif
