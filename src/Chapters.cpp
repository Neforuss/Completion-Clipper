#include "Chapters.hpp"
#include "Util.hpp"
#include <Geode/Geode.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <thread>

#ifdef GEODE_IS_WINDOWS
#include <windows.h>
#endif

using namespace geode::prelude;
namespace fs = std::filesystem;

namespace cc {
    namespace {
        using Bytes = std::vector<uint8_t>;

        uint32_t be32(uint8_t const* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
        uint64_t be64(uint8_t const* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }
        void put32(Bytes& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back(uint8_t(v >> (i * 8))); }
        void put64(Bytes& b, uint64_t v) { for (int i = 7; i >= 0; --i) b.push_back(uint8_t(v >> (i * 8))); }
        void putType(Bytes& b, char const* t) { b.insert(b.end(), t, t + 4); }

        struct Box { uint64_t offset, size, header; std::string type; };

        // Boxes in [begin, end) of a buffer.
        std::vector<Box> boxesIn(Bytes const& buf, uint64_t begin, uint64_t end) {
            std::vector<Box> out;
            uint64_t pos = begin;
            while (pos + 8 <= end) {
                uint64_t size = be32(&buf[pos]);
                uint64_t header = 8;
                if (size == 1) {
                    if (pos + 16 > end) break;
                    size = be64(&buf[pos + 8]);
                    header = 16;
                }
                else if (size == 0) size = end - pos;
                if (size < header || pos + size > end) break;
                out.push_back({pos, size, header, std::string(reinterpret_cast<char const*>(&buf[pos + 4]), 4)});
                pos += size;
            }
            return out;
        }

        // Top-level boxes of a file (reads headers only).
        std::vector<Box> fileBoxes(std::ifstream& in, uint64_t fileSize) {
            std::vector<Box> out;
            uint64_t pos = 0;
            uint8_t h[16];
            while (pos + 8 <= fileSize) {
                in.seekg(pos);
                if (!in.read(reinterpret_cast<char*>(h), 8)) break;
                uint64_t size = be32(h);
                uint64_t header = 8;
                if (size == 1) {
                    if (!in.read(reinterpret_cast<char*>(h + 8), 8)) break;
                    size = be64(h + 8);
                    header = 16;
                }
                else if (size == 0) size = fileSize - pos;
                if (size < header || pos + size > fileSize) break;
                out.push_back({pos, size, header, std::string(reinterpret_cast<char const*>(h + 4), 4)});
                pos += size;
            }
            return out;
        }

        Bytes wrap(char const* type, Bytes const& payload) {
            Bytes b;
            put32(b, static_cast<uint32_t>(payload.size() + 8));
            putType(b, type);
            b.insert(b.end(), payload.begin(), payload.end());
            return b;
        }

        Bytes chplBox(std::vector<Chapter> const& chapters) {
            Bytes p;
            put32(p, 0x01000000); // version 1, flags 0
            put32(p, 0);          // reserved
            p.push_back(static_cast<uint8_t>(std::min<size_t>(chapters.size(), 255)));
            for (size_t i = 0; i < chapters.size() && i < 255; ++i) {
                put64(p, static_cast<uint64_t>(std::llround(std::max(0.0, chapters[i].sec) * 1e7))); // 100 ns units
                auto t = chapters[i].title.substr(0, 255);
                p.push_back(static_cast<uint8_t>(t.size()));
                p.insert(p.end(), t.begin(), t.end());
            }
            return wrap("chpl", p);
        }

        // ---- EBML (Matroska) ----
        bool readVint(std::ifstream& in, uint64_t& value, int& len, bool keepMarker) {
            int c = in.get();
            if (c == EOF || c == 0) return false;
            len = 1;
            uint8_t mask = 0x80;
            while (!(c & mask) && len < 8) { mask >>= 1; ++len; }
            value = keepMarker ? uint64_t(c) : uint64_t(c & (mask - 1));
            for (int i = 1; i < len; ++i) {
                int d = in.get();
                if (d == EOF) return false;
                value = (value << 8) | uint8_t(d);
            }
            return true;
        }
    }

    std::string fmtClock(double sec, bool millis) {
        if (sec < 0) sec = 0;
        int total = static_cast<int>(sec);
        int h = total / 3600, m = total / 60 % 60, s = total % 60;
        std::string out = h > 0 ? fmt::format("{}:{:02}:{:02}", h, m, s) : fmt::format("{}:{:02}", m, s);
        if (millis) out += fmt::format(".{:03}", static_cast<int>((sec - total) * 1000));
        return out;
    }

    std::optional<double> mp4Duration(fs::path const& file) {
        std::error_code ec;
        auto fileSize = fs::file_size(file, ec);
        if (ec) return std::nullopt;
        std::ifstream in(file, std::ios::binary);
        for (auto const& box : fileBoxes(in, fileSize)) {
            if (box.type != "moov" || box.size > (64u << 20)) continue;
            Bytes buf(box.size);
            in.seekg(box.offset);
            if (!in.read(reinterpret_cast<char*>(buf.data()), box.size)) return std::nullopt;
            for (auto const& c : boxesIn(buf, box.header, box.size)) {
                if (c.type != "mvhd") continue;
                uint8_t const* p = &buf[c.offset + c.header];
                if (p[0] == 1) {
                    uint32_t scale = be32(p + 20);
                    uint64_t dur = be64(p + 24);
                    if (scale) return double(dur) / scale;
                }
                else {
                    uint32_t scale = be32(p + 12);
                    uint32_t dur = be32(p + 16);
                    if (scale) return double(dur) / scale;
                }
            }
        }
        return std::nullopt;
    }

    std::optional<double> mkvDuration(fs::path const& file) {
        std::ifstream in(file, std::ios::binary);
        if (!in) return std::nullopt;
        uint64_t id, size;
        int len;
        // EBML header
        if (!readVint(in, id, len, true) || id != 0x1A45DFA3 || !readVint(in, size, len, false)) return std::nullopt;
        in.seekg(size, std::ios::cur);
        // Segment
        if (!readVint(in, id, len, true) || id != 0x18538067 || !readVint(in, size, len, false)) return std::nullopt;
        for (int guard = 0; guard < 64; ++guard) {
            if (!readVint(in, id, len, true) || !readVint(in, size, len, false)) return std::nullopt;
            if (id == 0x1F43B675) return std::nullopt; // Cluster reached without Info
            if (id != 0x1549A966) {
                in.seekg(size, std::ios::cur);
                continue;
            }
            auto end = static_cast<uint64_t>(in.tellg()) + size;
            uint64_t scale = 1000000;
            std::optional<double> dur;
            while (static_cast<uint64_t>(in.tellg()) < end) {
                uint64_t cid, csize;
                if (!readVint(in, cid, len, true) || !readVint(in, csize, len, false)) break;
                uint8_t b[8] = {};
                if (csize > 8) {
                    in.seekg(csize, std::ios::cur);
                    continue;
                }
                in.read(reinterpret_cast<char*>(b), csize);
                if (cid == 0x2AD7B1) {
                    scale = 0;
                    for (uint64_t i = 0; i < csize; ++i) scale = (scale << 8) | b[i];
                }
                else if (cid == 0x4489) {
                    if (csize == 4) {
                        uint32_t u = be32(b);
                        float f;
                        std::memcpy(&f, &u, 4);
                        dur = f;
                    }
                    else if (csize == 8) {
                        uint64_t u = be64(b);
                        double d;
                        std::memcpy(&d, &u, 8);
                        dur = d;
                    }
                }
            }
            if (dur && scale) return *dur * double(scale) / 1e9;
            return std::nullopt;
        }
        return std::nullopt;
    }

    bool writeMp4Chapters(fs::path const& file, std::vector<Chapter> const& chapters, std::string& error) {
        std::error_code ec;
        auto fileSize = fs::file_size(file, ec);
        if (ec) {
            error = ec.message();
            return false;
        }
        Box moov{};
        Bytes buf;
        {
            std::ifstream in(file, std::ios::binary);
            bool found = false;
            for (auto const& b : fileBoxes(in, fileSize)) {
                if (b.type == "moov") {
                    moov = b;
                    found = true;
                }
            }
            if (!found || moov.size > (64u << 20)) {
                error = "no moov box";
                return false;
            }
            buf.resize(moov.size);
            in.seekg(moov.offset);
            if (!in.read(reinterpret_cast<char*>(buf.data()), moov.size)) {
                error = "read failed";
                return false;
            }
        }

        // rebuild moov payload with udta/chpl replaced
        Bytes payload;
        bool hadUdta = false;
        for (auto const& c : boxesIn(buf, moov.header, moov.size)) {
            if (c.type != "udta") {
                payload.insert(payload.end(), buf.begin() + c.offset, buf.begin() + c.offset + c.size);
                continue;
            }
            hadUdta = true;
            Bytes udta;
            for (auto const& u : boxesIn(buf, c.offset + c.header, c.offset + c.size)) {
                if (u.type == "chpl") continue;
                udta.insert(udta.end(), buf.begin() + u.offset, buf.begin() + u.offset + u.size);
            }
            auto chpl = chplBox(chapters);
            udta.insert(udta.end(), chpl.begin(), chpl.end());
            auto box = wrap("udta", udta);
            payload.insert(payload.end(), box.begin(), box.end());
        }
        if (!hadUdta) {
            auto box = wrap("udta", chplBox(chapters));
            payload.insert(payload.end(), box.begin(), box.end());
        }
        auto newMoov = wrap("moov", payload);

        bool last = moov.offset + moov.size == fileSize;
        if (last) {
            fs::resize_file(file, moov.offset, ec);
            if (ec) {
                error = ec.message();
                return false;
            }
        }
        std::fstream io(file, std::ios::binary | std::ios::in | std::ios::out);
        if (!io) {
            error = "open failed";
            return false;
        }
        if (!last) {
            io.seekp(moov.offset + 4);
            io.write("free", 4); // old moov becomes padding; sample offsets stay valid
        }
        io.seekp(0, std::ios::end);
        io.write(reinterpret_cast<char const*>(newMoov.data()), newMoov.size());
        if (!io) {
            error = "write failed";
            return false;
        }
        return true;
    }

    std::string chaptersTxt(std::vector<Chapter> const& chapters) {
        std::string out;
        bool hasZero = !chapters.empty() && chapters.front().sec < 0.5;
        if (!hasZero) out += "0:00 Clip start\n";
        for (auto const& c : chapters) out += fmt::format("{} {}\n", fmtClock(c.sec), c.title);
        return out;
    }

    std::string chaptersEdl(std::vector<Chapter> const& chapters, std::string const& title, double fps) {
        int f = std::max(1, static_cast<int>(std::lround(fps)));
        auto tc = [f](double sec) {
            long frames = std::lround(sec * f) + 3600L * f; // timeline starts at 01:00:00:00
            return fmt::format("{:02}:{:02}:{:02}:{:02}", frames / (3600L * f), frames / (60L * f) % 60, frames / f % 60, frames % f);
        };
        std::string out = fmt::format("TITLE: {}\nFCM: NON-DROP FRAME\n\n", title);
        int n = 1;
        for (auto const& c : chapters) {
            std::string color = c.title.rfind("Completion", 0) == 0 ? "ResolveColorGreen"
                              : c.title.rfind("Attempt", 0) == 0    ? "ResolveColorBlue"
                              : c.title.rfind("Previous", 0) == 0   ? "ResolveColorRed"
                                                                    : "ResolveColorYellow";
            out += fmt::format("{:03}  001      V     C        {} {} {} {}  \n |C:{} |M:{} |D:1\n\n",
                               n++, tc(c.sec), tc(c.sec + 1.0 / f), tc(c.sec), tc(c.sec + 1.0 / f), color, c.title);
        }
        return out;
    }

    std::string chaptersFfmetadata(std::vector<Chapter> const& chapters, double duration) {
        std::string out = ";FFMETADATA1\n";
        for (size_t i = 0; i < chapters.size(); ++i) {
            double start = chapters[i].sec;
            double end = i + 1 < chapters.size() ? chapters[i + 1].sec : duration;
            if (end <= start) end = start + 0.001;
            out += fmt::format("[CHAPTER]\nTIMEBASE=1/1000\nSTART={}\nEND={}\ntitle={}\n",
                               std::llround(start * 1000), std::llround(end * 1000), chapters[i].title);
        }
        return out;
    }

    void embedMkvChaptersAsync(std::string const& ffmpeg, fs::path const& mkv, std::vector<Chapter> const& chapters,
                               double duration, std::function<void(bool, std::string)> done) {
#if defined(GEODE_IS_WINDOWS) || defined(GEODE_IS_MACOS)
        auto meta = mkv;
        meta.replace_extension(".ffmeta.txt");
        auto tmp = mkv;
        tmp.replace_extension(".chapters.tmp.mkv");
        {
            std::ofstream(meta, std::ios::binary) << chaptersFfmetadata(chapters, duration);
        }
        std::thread([ffmpeg, mkv, meta, tmp, done]() {
            bool ok = false;
            std::string msg;
#ifdef GEODE_IS_WINDOWS
            auto q = [](std::wstring const& s) { return L"\"" + s + L"\""; };
            std::wstring exe = u8path(ffmpeg).wstring();
            std::wstring cmd = q(exe) + L" -y -v error -i " + q(mkv.wstring()) + L" -i " + q(meta.wstring()) +
                               L" -map 0 -map_metadata 0 -map_chapters 1 -c copy " + q(tmp.wstring());
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                WaitForSingleObject(pi.hProcess, 10 * 60 * 1000);
                DWORD code = 1;
                GetExitCodeProcess(pi.hProcess, &code);
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                ok = code == 0;
                if (!ok) msg = fmt::format("ffmpeg exit code {}", code);
            }
            else {
                msg = fmt::format("ffmpeg not started ({}) - check 'FFmpeg path'", GetLastError());
            }
#else
            auto q = [](std::string const& s) { return "'" + s + "'"; };
            std::string cmd = q(ffmpeg) + " -y -v error -i " + q(u8str(mkv)) + " -i " + q(u8str(meta)) +
                              " -map 0 -map_metadata 0 -map_chapters 1 -c copy " + q(u8str(tmp));
            ok = std::system(cmd.c_str()) == 0;
            if (!ok) msg = "ffmpeg failed - check 'FFmpeg path'";
#endif
            std::error_code ec;
            if (ok) {
                fs::rename(tmp, mkv, ec); // replace original
                if (ec) {
                    ok = false;
                    msg = "replace failed: " + ec.message();
                }
            }
            fs::remove(tmp, ec);
            fs::remove(meta, ec);
            geode::queueInMainThread([done, ok, msg] { done(ok, msg); });
        }).detach();
#else
        done(false, "MKV chapters need ffmpeg (Windows/macOS only)");
#endif
    }
}
