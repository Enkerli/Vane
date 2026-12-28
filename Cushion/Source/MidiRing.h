#pragma once
// Cushion's memory of MIDI, beside its memory of sound (TakeRing.h): the last two minutes of what reached its MIDI
// input, so a take kept from a track whose instrument keeps no memory of its own (a hardware synth, Menagerie, Swoop)
// still gets its notes, and the chords a piece upstream sends as the suite's SysEx (GloriArp, Progression Studio).
//
// Two rings, counted in the same samples as TakeRing (the processor gives each event its position):
//   - short messages (notes, controllers, pressure, bend, program changes): 131072 of them, about 2 MB;
//   - the suite's SysEx frames (F0 7D 45 4B ... F7, packages/protocol), whole, up to 1 KB each, in 256 KB:
//     at a chord change a bar, far more than two minutes' worth. Other SysEx is not kept.
// Threads: the audio thread adds; cut() runs on any other thread and copies what it asks for, skipping anything
// the audio thread may be overwriting (the oldest second). Plain C++, no JUCE.
//
// The suite's frames are also read here (SuiteFrames): unpacked and put back together into the JSON text of the
// message they carry, which the plugin then reads (a `chord` message's symbol, pitch classes, root and next).
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace cushion
{
class MidiRing
{
public:
    static constexpr int64_t kEvents = 1 << 17;
    static constexpr int64_t kSysexBytes = 1 << 18;
    static constexpr int64_t kFrames = 4096;
    static constexpr uint32_t kMaxFrame = 1024;

    struct Event { int64_t pos = 0; uint8_t size = 0; uint8_t bytes[3] {}; };
    struct Frame { int64_t pos = 0; std::vector<uint8_t> bytes; };

    void prepare()
    {
        events.assign ((size_t) kEvents, {});
        sysex.assign ((size_t) kSysexBytes, 0);
        frames.assign ((size_t) kFrames, {});
        eventCount.store (0); frameCount.store (0); sysexWritten = 0;
    }
    bool ready() const { return ! events.empty(); }

    /** Whether `b` is one of the suite's frames: F0 7D 45 4B, data bytes 7-bit, F7, at most 1 KB. */
    static bool suiteFrame (const uint8_t* b, size_t n)
    {
        if (n < 12 || n > kMaxFrame || b[0] != 0xf0 || b[n - 1] != 0xf7) return false;
        if (b[1] != 0x7d || b[2] != 0x45 || b[3] != 0x4b) return false;
        for (size_t i = 1; i + 1 < n; ++i) if (b[i] & 0x80) return false;
        return true;
    }

    // Audio thread: one message heard at sample `pos`. Short messages and the suite's frames are kept; the rest
    // (other SysEx, clock and other system real-time) is not. Returns whether it was kept.
    bool add (int64_t pos, const uint8_t* b, size_t n)
    {
        if (events.empty() || n == 0) return false;
        if (b[0] == 0xf0)
        {
            if (! suiteFrame (b, n)) return false;
            const int64_t k = frameCount.load (std::memory_order_relaxed);
            auto& f = frames[(size_t) (k % kFrames)];
            f.pos = pos; f.at = sysexWritten; f.size = (uint32_t) n;
            for (size_t i = 0; i < n; ++i) sysex[(size_t) ((sysexWritten + (int64_t) i) % kSysexBytes)] = b[i];
            sysexWritten += (int64_t) n;
            f.end = sysexWritten;
            frameCount.store (k + 1, std::memory_order_release);
            return true;
        }
        if (b[0] < 0x80 || b[0] >= 0xf0 || n > 3) return false;
        const int64_t k = eventCount.load (std::memory_order_relaxed);
        auto& e = events[(size_t) (k % kEvents)];
        e.pos = pos; e.size = (uint8_t) n;
        std::memcpy (e.bytes, b, n);
        eventCount.store (k + 1, std::memory_order_release);
        return true;
    }

    // A chord another piece left in the suite library folder (Source/SuiteChords.hpp), placed in this memory's samples:
    // for hosts that drop SysEx between plug-ins. The keeper adds them to a cut; the ring itself never holds them.
    struct Shared { int64_t pos = 0; std::string symbol, next, from; int pcs = -1, root = -1; };
    struct Cut { std::vector<Event> events; std::vector<Frame> frames; std::vector<Shared> shared; };
    // Any thread but the audio thread: what was heard in samples [start, end), oldest first.
    void cut (int64_t start, int64_t end, Cut& out) const
    {
        out.events.clear(); out.frames.clear(); out.shared.clear();
        if (events.empty()) return;
        {
            const int64_t n = eventCount.load (std::memory_order_acquire);
            const int64_t lo = std::max ((int64_t) 0, n - kEvents + 4096);   // (the oldest may be being overwritten)
            for (int64_t i = lo; i < n; ++i)
            {
                const auto& e = events[(size_t) (i % kEvents)];
                if (e.pos >= start && e.pos < end) out.events.push_back (e);
            }
        }
        {
            const int64_t n = frameCount.load (std::memory_order_acquire);
            const int64_t lo = std::max ((int64_t) 0, n - kFrames + 64);
            for (int64_t i = lo; i < n; ++i)
            {
                const auto& f = frames[(size_t) (i % kFrames)];
                if (f.pos < start || f.pos >= end) continue;
                // its bytes, unless the audio thread has written over them since (more than the ring's room, less a margin)
                const int64_t newest = frames[(size_t) ((n - 1) % kFrames)].end;
                if (newest - f.at > kSysexBytes - 4 * (int64_t) kMaxFrame) continue;
                Frame fr; fr.pos = f.pos; fr.bytes.resize (f.size);
                for (uint32_t j = 0; j < f.size; ++j) fr.bytes[j] = sysex[(size_t) ((f.at + (int64_t) j) % kSysexBytes)];
                if (suiteFrame (fr.bytes.data(), fr.bytes.size())) out.frames.push_back (std::move (fr));
            }
        }
        std::stable_sort (out.events.begin(), out.events.end(), [] (const Event& a, const Event& b) { return a.pos < b.pos; });
    }

private:
    struct FrameAt { int64_t pos = 0, at = 0, end = 0; uint32_t size = 0; };
    std::vector<Event> events;
    std::vector<uint8_t> sysex;
    std::vector<FrameAt> frames;
    std::atomic<int64_t> eventCount { 0 }, frameCount { 0 };
    int64_t sysexWritten = 0;   // audio thread
};

// The suite's frames put back together (packages/protocol: decodeFrame, Reassembler). Not for the audio thread.
namespace SuiteFrames
{
struct Info { int msgId = 0, index = 0, total = 0; std::vector<uint8_t> data; };

/** Reverse of the protocol's pack7: each group of up to seven bytes follows a byte of their top bits. */
inline bool unpack7 (const uint8_t* p, size_t n, std::vector<uint8_t>& out)
{
    out.clear();
    size_t i = 0;
    while (i < n)
    {
        const uint8_t msb = p[i++];
        if (msb & 0x80) return false;
        const size_t k = std::min ((size_t) 7, n - i);
        for (size_t j = 0; j < k; ++j)
        {
            const uint8_t b = p[i + j];
            if (b & 0x80) return false;
            out.push_back ((uint8_t) (b | (((msb >> j) & 1) ? 0x80 : 0)));
        }
        i += k;
    }
    return true;
}

/** One frame read: F0 7D 45 4B ver id id idx idx tot tot <packed> F7 (protocol version 1). False if it isn't one. */
inline bool decode (const std::vector<uint8_t>& f, Info& info)
{
    constexpr size_t header = 11;
    if (f.size() < header + 1 || ! MidiRing::suiteFrame (f.data(), f.size()) || f[4] != 1) return false;
    info.msgId = (f[5] << 7) | f[6];
    info.index = (f[7] << 7) | f[8];
    info.total = (f[9] << 7) | f[10];
    if (info.total < 1 || info.index >= info.total) return false;
    return unpack7 (f.data() + header, f.size() - header - 1, info.data);
}

/** The messages in `frames` (oldest first), each as its JSON text and the position of its last frame. */
struct Message { int64_t pos = 0; int msgId = 0; std::string json; };
inline std::vector<Message> messages (const std::vector<MidiRing::Frame>& frames)
{
    struct Pending { int total = 0; std::map<int, std::vector<uint8_t>> parts; };
    std::map<int, Pending> pending;
    std::vector<Message> out;
    for (const auto& fr : frames)
    {
        Info info;
        if (! decode (fr.bytes, info)) continue;
        auto& p = pending[info.msgId];
        if (p.total != info.total) { p = {}; p.total = info.total; }
        p.parts[info.index] = std::move (info.data);
        if ((int) p.parts.size() < p.total) continue;
        Message m; m.pos = fr.pos; m.msgId = info.msgId;
        for (int i = 0; i < p.total; ++i) m.json.append (p.parts[i].begin(), p.parts[i].end());
        pending.erase (info.msgId);
        out.push_back (std::move (m));
    }
    return out;
}

/** The frames of a message (tests, and a check that writes a chord): the protocol's encodeMessage, one or more. */
inline std::vector<std::vector<uint8_t>> encode (const std::string& json, int msgId = 1, size_t chunk = 720)
{
    std::vector<std::vector<uint8_t>> out;
    const size_t total = std::max ((size_t) 1, (json.size() + chunk - 1) / chunk);
    for (size_t c = 0; c < total; ++c)
    {
        std::vector<uint8_t> f { 0xf0, 0x7d, 0x45, 0x4b, 1,
                                 (uint8_t) ((msgId >> 7) & 0x7f), (uint8_t) (msgId & 0x7f),
                                 (uint8_t) ((c >> 7) & 0x7f), (uint8_t) (c & 0x7f),
                                 (uint8_t) ((total >> 7) & 0x7f), (uint8_t) (total & 0x7f) };
        const size_t from = c * chunk, to = std::min (json.size(), from + chunk);
        for (size_t g = from; g < to; g += 7)
        {
            const size_t k = std::min ((size_t) 7, to - g);
            uint8_t msb = 0;
            for (size_t i = 0; i < k; ++i) if ((uint8_t) json[g + i] & 0x80) msb |= (uint8_t) (1 << i);
            f.push_back (msb);
            for (size_t i = 0; i < k; ++i) f.push_back ((uint8_t) json[g + i] & 0x7f);
        }
        f.push_back (0xf7);
        out.push_back (std::move (f));
    }
    return out;
}
} // namespace SuiteFrames
} // namespace cushion
