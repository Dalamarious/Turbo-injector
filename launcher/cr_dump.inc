// cr_dump.inc - crash-dump + zip helpers of the native crash reporter (port of RIS-CrashReporter crash_reporter.py
// v0.1.75: find_latest_save, zip_save/zip_file, find_crash_dumps, dump_crash_time, read_crash_dump_info,
// dump_minidump_summary, extract_dump_minidump, parse_minidump_summary, extract_dump_logs, and the zip building of
// extract_aiwatch / vp_bundle).
// Include once into the single translation unit RRTurbo.cpp, after <windows.h>, <string>, <vector> and lzma_enc.inc.
// Needs third_party\miniz\miniz.c on the cl command line (plain C, no defines needed; miniz.h is included below with
// MINIZ_NO_ZLIB_COMPATIBLE_NAMES so the zlib-style macros inflate/deflate/compress/crc32 do not leak into RRTurbo.cpp;
// that macro only renames, the exported mz_* / tdefl_* / tinfl_* symbols are the same with or without it).
// C++14. Nothing throws out of the public functions.
#ifndef CR_DUMP_INC
#define CR_DUMP_INC

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <algorithm>

#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "third_party/miniz/miniz.h"

namespace crdump {

struct ZipIn { std::string name; std::string data; };

namespace detail {

// ---------------------------------------------------------------- strings / paths
inline std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
inline std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
inline bool is_sep(wchar_t c) { return c == L'\\' || c == L'/'; }
inline std::wstring join(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (is_sep(a.back())) return a + b;
    return a + L"\\" + b;
}
inline std::wstring name_of(const std::wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == std::wstring::npos ? p : p.substr(i + 1);
}
// pathlib's .parent: a root is its own parent, a bare name has parent ".".
inline std::wstring parent_of(std::wstring p) {
    while (p.size() > 1 && is_sep(p.back()) && !(p.size() == 3 && p[1] == L':')) p.pop_back();
    size_t i = p.find_last_of(L"\\/");
    if (i == std::wstring::npos) return (p.size() == 2 && p[1] == L':') ? p : std::wstring(L".");
    if (i == 0) return p.substr(0, 1);
    if (i == 2 && p[1] == L':') return p.size() > 3 ? p.substr(0, 3) : p;
    return p.substr(0, i);
}
inline std::wstring lower_w(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}
inline bool attrs_of(const std::wstring& p, DWORD& a) {
    a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES;
}
inline bool exists_p(const std::wstring& p) { DWORD a; return attrs_of(p, a); }

// pathlib Path.resolve() key: final path of an existing item, lower-cased, without \\?\ . Falls back to the input.
inline std::wstring resolve_key(const std::wstring& p) {
    std::wstring r = p;
    HANDLE h = CreateFileW(p.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        wchar_t buf[4096];
        DWORD n = GetFinalPathNameByHandleW(h, buf, 4096, VOLUME_NAME_DOS);
        if (n > 0 && n < 4096) {
            r.assign(buf, n);
            if (r.compare(0, 8, L"\\\\?\\UNC\\") == 0) r = L"\\\\" + r.substr(8);
            else if (r.compare(0, 4, L"\\\\?\\") == 0) r = r.substr(4);
        }
        CloseHandle(h);
    }
    for (size_t i = 0; i < r.size(); i++) if (r[i] == L'/') r[i] = L'\\';
    while (r.size() > 3 && r.back() == L'\\') r.pop_back();
    return lower_w(r);
}

inline double ft_to_ts(const FILETIME& ft) {
    ULARGE_INTEGER u; u.LowPart = ft.dwLowDateTime; u.HighPart = ft.dwHighDateTime;
    return ((double)(int64_t)u.QuadPart - 116444736000000000.0) / 1e7;
}

struct Ent { std::wstring name; bool dir; double mtime; };
// Directory entries in the order the file system returns them (NTFS: name order, case-insensitive) = scandir order.
inline bool list_dir(const std::wstring& dir, std::vector<Ent>& v) {
    v.clear();
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileExW(join(dir, L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return false;
    do {
        if (fd.cFileName[0] == L'.' && (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0)))
            continue;
        Ent e; e.name = fd.cFileName; e.dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        e.mtime = ft_to_ts(fd.ftLastWriteTime);
        v.push_back(e);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return true;
}

inline bool read_file(const std::wstring& path, std::string& out, size_t max_bytes = (size_t)-1) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0) { CloseHandle(h); return false; }
    uint64_t want = (uint64_t)sz.QuadPart;
    if (want > max_bytes) want = max_bytes;
    out.resize((size_t)want);
    size_t got = 0;
    while (got < (size_t)want) {
        DWORD chunk = (DWORD)(((size_t)want - got) > (1u << 24) ? (1u << 24) : ((size_t)want - got)), rd = 0;
        if (!ReadFile(h, &out[got], chunk, &rd, nullptr) || rd == 0) break;
        got += rd;
    }
    CloseHandle(h);
    out.resize(got);
    return true;
}

// ---------------------------------------------------------------- UTF-8 like Python's decode(errors="replace")
// Every maximal invalid subpart becomes one U+FFFD. Output is valid UTF-8, appended to out.
inline void utf8_replace(const unsigned char* p, size_t n, std::string& out) {
    static const char FFFD[] = "\xEF\xBF\xBD";
    out.reserve(out.size() + n);
    size_t i = 0;
    while (i < n) {
        unsigned char c = p[i];
        if (c < 0x80) {
            size_t j = i + 1;
            while (j < n && p[j] < 0x80) j++;
            out.append((const char*)p + i, j - i);
            i = j;
            continue;
        }
        size_t need = 0; unsigned char lo = 0x80, hi = 0xBF;
        if (c >= 0xC2 && c <= 0xDF) need = 1;
        else if (c >= 0xE0 && c <= 0xEF) { need = 2; if (c == 0xE0) lo = 0xA0; else if (c == 0xED) hi = 0x9F; }
        else if (c >= 0xF0 && c <= 0xF4) { need = 3; if (c == 0xF0) lo = 0x90; else if (c == 0xF4) hi = 0x8F; }
        else { out.append(FFFD, 3); i++; continue; }
        size_t k = 1;
        for (; k <= need; k++) {
            if (i + k >= n) break;
            unsigned char d = p[i + k];
            if (d < lo || d > hi) break;
            lo = 0x80; hi = 0xBF;
        }
        if (k > need) { out.append((const char*)p + i, need + 1); i += need + 1; }
        else { out.append(FFFD, 3); i += k; }
    }
}
inline size_t utf8_count(const std::string& s) {
    size_t n = 0;
    for (size_t i = 0; i < s.size(); i++) if (((unsigned char)s[i] & 0xC0) != 0x80) n++;
    return n;
}
// Last nchars code points of valid UTF-8 s (Python text[-n:]).
inline std::string utf8_tail(const std::string& s, size_t nchars) {
    if (nchars == 0) return std::string();
    size_t cnt = 0, i = s.size();
    while (i > 0) {
        i--;
        if (((unsigned char)s[i] & 0xC0) != 0x80) {
            cnt++;
            if (cnt == nchars) return s.substr(i);
        }
    }
    return s;
}
inline std::string utf8_head(const std::string& s, size_t nchars) {
    size_t cnt = 0;
    for (size_t i = 0; i < s.size(); i++)
        if (((unsigned char)s[i] & 0xC0) != 0x80) { if (cnt == nchars) return s.substr(0, i); cnt++; }
    return s;
}
inline void newlines_universal(std::string& s) {
    std::string r; r.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\r') { r.push_back('\n'); if (i + 1 < s.size() && s[i + 1] == '\n') i++; }
        else r.push_back(s[i]);
    }
    s.swap(r);
}
// str.strip() on a valid UTF-8 string.
inline bool uni_ws(uint32_t c) {
    return (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x20) || c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}
inline uint32_t cp_at(const std::string& s, size_t i, size_t& len) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { len = 1; return c; }
    if (c < 0xE0) { len = 2; return ((c & 0x1Fu) << 6) | ((unsigned char)s[i + 1] & 0x3Fu); }
    if (c < 0xF0) { len = 3; return ((c & 0x0Fu) << 12) | (((unsigned char)s[i + 1] & 0x3Fu) << 6) | ((unsigned char)s[i + 2] & 0x3Fu); }
    len = 4;
    return ((c & 0x07u) << 18) | (((unsigned char)s[i + 1] & 0x3Fu) << 12) | (((unsigned char)s[i + 2] & 0x3Fu) << 6) | ((unsigned char)s[i + 3] & 0x3Fu);
}
inline std::string uni_strip(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e) { size_t l; uint32_t c = cp_at(s, b, l); if (!uni_ws(c)) break; b += l; }
    while (e > b) {
        size_t st = e - 1;
        while (st > b && ((unsigned char)s[st] & 0xC0) == 0x80) st--;
        size_t l; uint32_t c = cp_at(s, st, l);
        if (!uni_ws(c)) break;
        e = st;
    }
    return s.substr(b, e - b);
}
// UTF-16LE bytes -> UTF-8 like decode("utf-16-le", "replace").
inline std::string utf16le_replace(const unsigned char* p, size_t nbytes) {
    std::string out;
    size_t nu = nbytes / 2, i = 0;
    auto put = [&out](uint32_t c) {
        if (c < 0x80) out.push_back((char)c);
        else if (c < 0x800) { out.push_back((char)(0xC0 | (c >> 6))); out.push_back((char)(0x80 | (c & 0x3F))); }
        else if (c < 0x10000) { out.push_back((char)(0xE0 | (c >> 12))); out.push_back((char)(0x80 | ((c >> 6) & 0x3F))); out.push_back((char)(0x80 | (c & 0x3F))); }
        else { out.push_back((char)(0xF0 | (c >> 18))); out.push_back((char)(0x80 | ((c >> 12) & 0x3F))); out.push_back((char)(0x80 | ((c >> 6) & 0x3F))); out.push_back((char)(0x80 | (c & 0x3F))); }
    };
    while (i < nu) {
        uint32_t u = p[2 * i] | ((uint32_t)p[2 * i + 1] << 8);
        i++;
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i < nu) {
                uint32_t w = p[2 * i] | ((uint32_t)p[2 * i + 1] << 8);
                if (w >= 0xDC00 && w <= 0xDFFF) { i++; put(0x10000 + ((u - 0xD800) << 10) + (w - 0xDC00)); continue; }
            }
            put(0xFFFD);
        } else if (u >= 0xDC00 && u <= 0xDFFF) put(0xFFFD);
        else put(u);
    }
    if (nbytes & 1) put(0xFFFD);
    return out;
}

inline bool is_py_ws(unsigned char c) {   // ASCII part of str.isspace / regex \s
    return c == ' ' || (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x1F);
}

// ---------------------------------------------------------------- crash-dump XML scanning (no regex)
// After a matched literal prefix at 'pos': [^>]*> then \s* then <![CDATA[ (.*?) ]]>. On success cb/ce = content range,
// next = end of the whole match.
inline bool match_cdata_after(const std::string& x, size_t pos, size_t& cb, size_t& ce, size_t& next) {
    size_t gt = x.find('>', pos);
    if (gt == std::string::npos) return false;
    size_t q = gt + 1;
    while (q < x.size() && is_py_ws((unsigned char)x[q])) q++;
    static const char CD[] = "<![CDATA[";
    if (x.compare(q, 9, CD) != 0) return false;
    cb = q + 9;
    size_t e = x.find("]]>", cb);
    if (e == std::string::npos) return false;
    ce = e; next = e + 3;
    return true;
}

}  // namespace detail

// ---------------------------------------------------------------- zlib / base64
inline bool inflate_zlib(const std::string& in, std::string& out) {
    out.clear();
    if (in.empty()) return false;
    try {
        tinfl_decompressor d; tinfl_init(&d);
        std::string buf;
        buf.resize(in.size() * 4 > 65536 ? in.size() * 4 : 65536);
        size_t in_ofs = 0, out_len = 0;
        for (;;) {
            size_t in_sz = in.size() - in_ofs, out_sz = buf.size() - out_len;
            tinfl_status st = tinfl_decompress(&d, (const mz_uint8*)in.data() + in_ofs, &in_sz, (mz_uint8*)&buf[0],
                                               (mz_uint8*)&buf[0] + out_len, &out_sz,
                                               TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_COMPUTE_ADLER32 | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
            if ((int)st < 0 || st == TINFL_STATUS_NEEDS_MORE_INPUT) return false;
            in_ofs += in_sz; out_len += out_sz;
            if (st == TINFL_STATUS_DONE) break;
            buf.resize(buf.size() * 2);          // HAS_MORE_OUTPUT
        }
        buf.resize(out_len);
        out.swap(buf);
        return true;
    } catch (...) { out.clear(); return false; }
}

// "".join(s.split()) then base64.b64decode(s) (binascii.a2b_base64, non-strict: characters outside the alphabet are
// skipped, '=' is ignored but counted: an unfinished quad is only valid when data chars in it + trailing '=' reach 4,
// 1 stray data char or non-ASCII input is an error; Python 3.13 behaviour, checked against binascii by fuzzing).
inline bool base64_decode(const std::string& in, std::string& out) {
    out.clear();
    try {
        static signed char T[256];
        static bool init = false;
        if (!init) {
            for (int i = 0; i < 256; i++) T[i] = -1;
            const char* A = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            for (int i = 0; i < 64; i++) T[(unsigned char)A[i]] = (signed char)i;
            init = true;
        }
        for (size_t i = 0; i < in.size(); i++) if ((unsigned char)in[i] >= 0x80) return false;
        out.reserve(in.size() / 4 * 3 + 3);
        int quad = 0, pads = 0; unsigned left = 0;
        for (size_t i = 0; i < in.size(); i++) {
            unsigned char c = (unsigned char)in[i];
            if (c >= 0x80) { out.clear(); return false; }   // anywhere: str.encode("ascii") fails first
            if (detail::is_py_ws(c)) continue;
            if (c == '=') { pads++; continue; }
            int v = T[c];
            if (v < 0) continue;
            pads = 0;
            switch (quad) {
            case 0: left = (unsigned)v; quad = 1; break;
            case 1: out.push_back((char)((left << 2) | ((unsigned)v >> 4))); left = (unsigned)v & 0xF; quad = 2; break;
            case 2: out.push_back((char)((left << 4) | ((unsigned)v >> 2))); left = (unsigned)v & 0x3; quad = 3; break;
            default: out.push_back((char)((left << 6) | (unsigned)v)); quad = 0; break;
            }
        }
        if (quad == 1 || (quad != 0 && quad + pads < 4)) { out.clear(); return false; }   // 1 more than a multiple of 4 / incorrect padding
        return true;
    } catch (...) { out.clear(); return false; }
}

// ---------------------------------------------------------------- zip
namespace detail {
inline void p16(std::string& s, uint32_t v) { s.push_back((char)(v & 0xFF)); s.push_back((char)((v >> 8) & 0xFF)); }
inline void p32(std::string& s, uint32_t v) { p16(s, v & 0xFFFF); p16(s, v >> 16); }
}

// Zip with one member per file. method 8 = deflate (miniz level 6, raw deflate), 14 = LZMA (ZIP method 14, general
// purpose flag bit 1 = end-of-stream marker, like Python ZIP_LZMA). Returns "" on failure (also: > 4 GB / > 65535 members).
inline std::string zip_build(const std::vector<ZipIn>& files, int method) {
    try {
        if (method != 8 && method != 14) return std::string();
        if (files.size() > 65535) return std::string();
        SYSTEMTIME st; GetLocalTime(&st);
        uint32_t dt = (uint32_t)((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
        uint32_t dd = (uint32_t)(((st.wYear < 1980 ? 0 : st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);
        std::string zip, cd;
        for (size_t fi = 0; fi < files.size(); fi++) {
            const ZipIn& f = files[fi];
            if (f.name.size() > 65535 || f.data.size() > 0xFFFFFFFFull) return std::string();
            std::string comp;
            if (method == 8) {
                mz_uint flags = tdefl_create_comp_flags_from_zip_params(6, -15, MZ_DEFAULT_STRATEGY);
                static const char dummy = 0;
                size_t n = 0;
                void* p = tdefl_compress_mem_to_heap(f.data.empty() ? &dummy : f.data.data(), f.data.size(), &n, (int)flags);
                if (!p) return std::string();
                try { comp.assign((const char*)p, n); } catch (...) { mz_free(p); return std::string(); }
                mz_free(p);
            } else {
                comp = lzenc::zip_payload(f.data);
            }
            if (comp.size() > 0xFFFFFFFFull || zip.size() > 0xFFFFFFFFull) return std::string();
            uint32_t crc = (uint32_t)mz_crc32(MZ_CRC32_INIT, (const unsigned char*)f.data.data(), f.data.size());
            uint32_t flag = (method == 14 ? 0x02u : 0u);
            for (size_t i = 0; i < f.name.size(); i++) if ((unsigned char)f.name[i] >= 0x80) { flag |= 0x800u; break; }
            uint32_t ver = (method == 14 ? 63u : 20u);
            uint32_t off = (uint32_t)zip.size();
            detail::p32(zip, 0x04034B50); detail::p16(zip, ver); detail::p16(zip, flag); detail::p16(zip, (uint32_t)method);
            detail::p16(zip, dt); detail::p16(zip, dd); detail::p32(zip, crc);
            detail::p32(zip, (uint32_t)comp.size()); detail::p32(zip, (uint32_t)f.data.size());
            detail::p16(zip, (uint32_t)f.name.size()); detail::p16(zip, 0);
            zip += f.name; zip += comp;
            detail::p32(cd, 0x02014B50); detail::p16(cd, ver); detail::p16(cd, ver); detail::p16(cd, flag);
            detail::p16(cd, (uint32_t)method); detail::p16(cd, dt); detail::p16(cd, dd); detail::p32(cd, crc);
            detail::p32(cd, (uint32_t)comp.size()); detail::p32(cd, (uint32_t)f.data.size());
            detail::p16(cd, (uint32_t)f.name.size()); detail::p16(cd, 0); detail::p16(cd, 0);
            detail::p16(cd, 0); detail::p16(cd, 0); detail::p32(cd, 0x81800000u);   // like writestr: 0o600 << 16
            detail::p32(cd, off); cd += f.name;
        }
        if (zip.size() + cd.size() + 22 > 0xFFFFFFFFull) return std::string();
        uint32_t cdoff = (uint32_t)zip.size();
        zip += cd;
        detail::p32(zip, 0x06054B50); detail::p16(zip, 0); detail::p16(zip, 0);
        detail::p16(zip, (uint32_t)files.size()); detail::p16(zip, (uint32_t)files.size());
        detail::p32(zip, (uint32_t)cd.size()); detail::p32(zip, cdoff); detail::p16(zip, 0);
        return zip;
    } catch (...) { return std::string(); }
}

// zip_file / zip_save: the file under its own name, deflate 6.
inline bool zip_one(const std::wstring& path, std::string& out) {
    out.clear();
    try {
        ZipIn z;
        if (!detail::read_file(path, z.data)) return false;
        z.name = detail::narrow(detail::name_of(path));
        std::vector<ZipIn> v; v.push_back(std::move(z));
        out = zip_build(v, 8);
        return !out.empty();
    } catch (...) { out.clear(); return false; }
}

// ---------------------------------------------------------------- saves and dump discovery
// Newest *.sav in <log_dir parent>\saves ("" = none). Ties: first in directory order, like max().
inline std::wstring find_latest_save(const std::wstring& log_dir) {
    try {
        std::wstring dir = detail::join(detail::parent_of(log_dir), L"saves");
        std::vector<detail::Ent> v;
        if (!detail::list_dir(dir, v)) return std::wstring();
        const detail::Ent* best = nullptr;
        for (size_t i = 0; i < v.size(); i++) {
            const detail::Ent& e = v[i];
            if (e.dir || e.name.size() < 4) continue;
            if (detail::lower_w(e.name.substr(e.name.size() - 4)) != L".sav") continue;
            if (!best || e.mtime > best->mtime) best = &e;
        }
        return best ? detail::join(dir, best->name) : std::wstring();
    } catch (...) { return std::wstring(); }
}

// Python: dict keyed by resolved path -> insertion order of the glob walk. Candidate dirs in this order: log_dir, its
// parent, its grandparent, then <those>\CrashDumps and \crashes (each of the three), then the first ancestor's
// "Crash Reports" and its pending/processing/sent/previous/temp. A dir is skipped when missing or already seen (resolved).
// Inside a dir: first every "*FeralCrashDump*" file, then every "*.dmp" file, each in the file system's directory order
// (NTFS: sorted by name, case-insensitive = what Python's scandir yields). Directories whose name matches are skipped.
inline std::vector<std::wstring> find_crash_dumps(const std::wstring& log_dir, double since_ts) {
    std::vector<std::wstring> result;
    try {
        std::vector<std::wstring> cand;
        std::wstring p1 = detail::parent_of(log_dir), p2 = detail::parent_of(p1);
        cand.push_back(log_dir); cand.push_back(p1); cand.push_back(p2);
        const std::wstring bases[3] = { log_dir, p1, p2 };
        for (int i = 0; i < 3; i++) { cand.push_back(detail::join(bases[i], L"CrashDumps")); cand.push_back(detail::join(bases[i], L"crashes")); }
        std::wstring cur = log_dir;
        for (;;) {
            std::wstring cr = detail::join(cur, L"Crash Reports");
            if (detail::exists_p(cr)) {
                cand.push_back(cr);
                static const wchar_t* subs[] = { L"pending", L"processing", L"sent", L"previous", L"temp" };
                for (int i = 0; i < 5; i++) cand.push_back(detail::join(cr, subs[i]));
                break;
            }
            std::wstring nx = detail::parent_of(cur);
            if (nx == cur) break;
            cur = nx;
        }
        std::set<std::wstring> seen;
        std::vector<std::wstring> dirs;
        for (size_t i = 0; i < cand.size(); i++) {
            if (!detail::exists_p(cand[i])) continue;
            std::wstring k = detail::resolve_key(cand[i]);
            if (seen.insert(k).second) dirs.push_back(cand[i]);
        }
        std::vector<std::wstring> order;           // resolved keys in insertion order
        std::map<std::wstring, std::wstring> val;  // key -> path (last writer wins, position of first)
        for (size_t di = 0; di < dirs.size(); di++) {
            std::vector<detail::Ent> v;
            if (!detail::list_dir(dirs[di], v)) continue;
            for (int pass = 0; pass < 2; pass++) {
                for (size_t i = 0; i < v.size(); i++) {
                    const detail::Ent& e = v[i];
                    if (e.dir) continue;
                    std::wstring ln = detail::lower_w(e.name);
                    bool m = pass == 0 ? (ln.find(L"feralcrashdump") != std::wstring::npos)
                                       : (ln.size() >= 4 && ln.compare(ln.size() - 4, 4, L".dmp") == 0);
                    if (!m || !(e.mtime >= since_ts)) continue;
                    std::wstring full = detail::join(dirs[di], e.name);
                    std::wstring key = detail::resolve_key(full);
                    if (val.find(key) == val.end()) order.push_back(key);
                    val[key] = full;
                }
            }
        }
        for (size_t i = 0; i < order.size(); i++) result.push_back(val[order[i]]);
    } catch (...) {}
    return result;
}

// ---------------------------------------------------------------- dump time / info
// The crash moment from the file name "<YYYY-MM-DD_HH-MM-SS>_FeralCrashDump <hex>.xml" (local time, like
// datetime(...).timestamp()); a bare .dmp borrows it from a sibling carrying the same hex id. false = unknown.
namespace detail {
inline bool is_dig(wchar_t c) { return c >= L'0' && c <= L'9'; }
inline bool find_ts(const std::wstring& n, int v[6]) {
    // (\d{4})-(\d{2})-(\d{2})_(\d{2})-(\d{2})-(\d{2})
    static const int len[6] = { 4, 2, 2, 2, 2, 2 };
    static const wchar_t sep[5] = { L'-', L'-', L'_', L'-', L'-' };
    if (n.size() < 19) return false;
    for (size_t i = 0; i + 19 <= n.size(); i++) {
        size_t q = i; bool ok = true;
        for (int g = 0; g < 6 && ok; g++) {
            int val = 0;
            for (int k = 0; k < len[g]; k++) { if (!is_dig(n[q])) { ok = false; break; } val = val * 10 + (n[q] - L'0'); q++; }
            if (!ok) break;
            v[g] = val;
            if (g < 5) { if (n[q] != sep[g]) { ok = false; break; } q++; }
        }
        if (ok) return true;
    }
    return false;
}
// CPython datetime local_to_seconds(fold=0): the timestamp of a naive local time; the earlier of two when the hour
// repeats (DST end), the later guess when it does not exist (DST start).
inline int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}
inline bool local_secs(int64_t u, int64_t& out) {          // local(): wall-clock fields of timestamp u, as seconds
    __time64_t tt = (__time64_t)u; struct tm t;
    if (_localtime64_s(&t, &tt) != 0) return false;
    out = days_from_civil(t.tm_year + 1900, (unsigned)(t.tm_mon + 1), (unsigned)t.tm_mday) * 86400 + t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec;
    return true;
}
inline bool local_to_ts(int y, int mo, int d, int h, int mi, int s, __time64_t& res) {
    const int64_t MAXF = 24 * 3600;
    int64_t t = days_from_civil(y, (unsigned)mo, (unsigned)d) * 86400 + h * 3600 + mi * 60 + s;
    int64_t lt, a, b, u1, u2, t1, t2;
    if (!local_secs(t, lt)) return false;
    a = lt - t; u1 = t - a;
    if (!local_secs(u1, t1)) return false;
    if (t1 == t) {
        u2 = u1 - MAXF;
        if (!local_secs(u2, lt)) return false;
        b = lt - u2;
        if (a == b) { res = (__time64_t)u1; return true; }
    } else b = t1 - u1;
    u2 = t - b;
    if (!local_secs(u2, t2)) return false;
    if (t2 == t) { res = (__time64_t)u2; return true; }
    if (t1 == t) { res = (__time64_t)u1; return true; }
    res = (__time64_t)(u1 > u2 ? u1 : u2);
    return true;
}
inline bool find_id(const std::wstring& n, std::wstring& id) {
    // FeralCrashDump\s+([0-9a-f]+) case-insensitive
    std::wstring l = lower_w(n);
    size_t from = 0;
    for (;;) {
        size_t p = l.find(L"feralcrashdump", from);
        if (p == std::wstring::npos) return false;
        size_t q = p + 14, w = q;
        while (q < n.size() && (n[q] == L' ' || (n[q] >= 9 && n[q] <= 13) || (n[q] >= 0x1C && n[q] <= 0x1F))) q++;
        if (q > w) {
            size_t s = q;
            while (q < n.size() && ((n[q] >= L'0' && n[q] <= L'9') || (l[q] >= L'a' && l[q] <= L'f'))) q++;
            if (q > s) { id = n.substr(s, q - s); return true; }
        }
        from = p + 1;
    }
}
}  // namespace detail

inline bool dump_crash_time(const std::wstring& path, const std::vector<std::wstring>& siblings, double& ts) {
    try {
        int v[6];
        std::wstring nm = detail::name_of(path);
        bool have = detail::find_ts(nm, v);
        if (!have) {
            std::wstring id;
            if (detail::find_id(nm, id)) {
                for (size_t i = 0; i < siblings.size() && !have; i++) {
                    if (siblings[i] == path) continue;
                    std::wstring sn = detail::name_of(siblings[i]);
                    if (sn.find(id) == std::wstring::npos) continue;
                    if (detail::find_ts(sn, v)) have = true;
                }
            }
        }
        if (!have) return false;
        int y = v[0], mo = v[1], d = v[2];
        if (y < 1 || mo < 1 || mo > 12 || d < 1 || v[3] > 23 || v[4] > 59 || v[5] > 59) return false;
        static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        int mdays = dm[mo - 1] + ((mo == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) ? 1 : 0);
        if (d > mdays) return false;
        __time64_t r;
        if (!detail::local_to_ts(y, mo, d, v[3], v[4], v[5], r)) return false;
        ts = (double)r;
        return true;
    } catch (...) { return false; }
}

// "game <version>, signal: <crash-msg>, <gpushortname>, id <crash-id>" from the first 4000 characters of the dump.
inline std::string read_crash_dump_info(const std::wstring& path) {
    try {
        std::string raw;
        if (!detail::read_file(path, raw, 16400)) return std::string();
        std::string dec;
        detail::utf8_replace((const unsigned char*)raw.data(), raw.size(), dec);
        detail::newlines_universal(dec);                 // read_text() translates \r\n and \r to \n
        std::string head = detail::utf8_head(dec, 4000);
        auto tag = [&head](const char* name) -> std::string {
            std::string open = std::string("<") + name + ">", close = std::string("</") + name + ">";
            size_t from = 0;
            for (;;) {
                size_t a = head.find(open, from);
                if (a == std::string::npos) return std::string();
                size_t b = head.find(close, a + open.size());
                if (b != std::string::npos) return detail::uni_strip(head.substr(a + open.size(), b - a - open.size()));
                from = a + 1;
            }
        };
        std::string out, t;
        auto add = [&out](const std::string& s) { if (!out.empty()) out += ", "; out += s; };
        if (!(t = tag("version")).empty()) add("game " + t);
        if (!(t = tag("crash-msg")).empty()) add("signal: " + t);
        if (!(t = tag("gpushortname")).empty()) add(t);
        if (!(t = tag("crash-id")).empty()) add("id " + t);
        return out;
    } catch (...) { return std::string(); }
}

// ---------------------------------------------------------------- minidump
// "<EXC> in module+0xOFF[; overlays injected: a, b]" ("" = None: not a minidump, no exception stream, truncated).
inline std::string parse_minidump_summary(const std::string& rawb) {
    try {
        const unsigned char* raw = (const unsigned char*)rawb.data();
        const uint64_t N = rawb.size();
        if (N < 4 || memcmp(raw, "MDMP", 4) != 0) return std::string();
        auto u32 = [&](uint64_t off, uint32_t& v) -> bool {
            if (off + 4 > N) return false;
            v = raw[off] | ((uint32_t)raw[off + 1] << 8) | ((uint32_t)raw[off + 2] << 16) | ((uint32_t)raw[off + 3] << 24);
            return true;
        };
        auto u64 = [&](uint64_t off, uint64_t& v) -> bool {
            uint32_t a, b;
            if (!u32(off, a) || !u32(off + 4, b)) return false;
            v = a | ((uint64_t)b << 32);
            return true;
        };
        uint32_t nstreams, dirrva;
        if (!u32(8, nstreams) || !u32(12, dirrva)) return std::string();
        std::map<uint32_t, uint32_t> streams;
        for (uint32_t i = 0; i < nstreams; i++) {
            uint32_t st, ds, rva;
            uint64_t o = (uint64_t)dirrva + (uint64_t)i * 12;
            if (!u32(o, st) || !u32(o + 4, ds) || !u32(o + 8, rva)) return std::string();
            streams[st] = rva;
        }
        struct Mod { uint64_t base; uint32_t size; std::string name; };
        std::vector<Mod> mods;
        auto it4 = streams.find(4);
        if (it4 != streams.end()) {
            uint64_t rva = it4->second, off = rva + 4;
            uint32_t n;
            if (!u32(rva, n)) return std::string();
            for (uint32_t i = 0; i < n; i++) {
                Mod m; uint32_t nrva, ln;
                if (!u64(off, m.base) || !u32(off + 8, m.size) || !u32(off + 20, nrva)) return std::string();
                if (!u32(nrva, ln)) return std::string();
                uint64_t s = (uint64_t)nrva + 4, e = s + ln;
                if (e > N) e = N;
                std::string nm = detail::utf16le_replace(raw + s, (size_t)(e > s ? e - s : 0));
                for (size_t k = 0; k < nm.size(); k++) if (nm[k] == '\\') nm[k] = '/';
                size_t sl = nm.rfind('/');
                m.name = sl == std::string::npos ? nm : nm.substr(sl + 1);
                mods.push_back(m);
                off += 108;
            }
        }
        auto it6 = streams.find(6);
        if (it6 == streams.end()) return std::string();
        uint64_t rva = it6->second;
        uint32_t code; uint64_t addr;
        if (!u32(rva + 8, code) || !u64(rva + 24, addr)) return std::string();
        const Mod* fault = nullptr;
        for (size_t i = 0; i < mods.size(); i++)
            if (mods[i].base <= addr && addr - mods[i].base < mods[i].size) { fault = &mods[i]; break; }
        char buf[64];
        std::string where;
        if (fault) { snprintf(buf, sizeof(buf), "+0x%llX", (unsigned long long)(addr - fault->base)); where = fault->name + buf; }
        else { snprintf(buf, sizeof(buf), "0x%llX (no module)", (unsigned long long)addr); where = buf; }
        std::string excname;
        switch (code) {
        case 0xC0000005u: excname = "ACCESS_VIOLATION"; break;
        case 0xC00000FDu: excname = "STACK_OVERFLOW"; break;
        case 0xC000001Du: excname = "ILLEGAL_INSTRUCTION"; break;
        case 0x80000003u: excname = "BREAKPOINT"; break;
        case 0xC0000094u: excname = "INT_DIVIDE_BY_ZERO"; break;
        case 0xC0000374u: excname = "HEAP_CORRUPTION"; break;
        case 0xE06D7363u: excname = "C++ exception (throw)"; break;
        case 0xC0000409u: excname = "STACK_BUFFER_OVERRUN"; break;
        default: snprintf(buf, sizeof(buf), "0x%x", code); excname = buf; break;
        }
        std::string out = excname + " in " + where;
        std::set<std::string> ov;
        static const char* pats[] = { "gameoverlay", "discordhook", "eosovh", "rtsshooks", "overlay", "rtwturbo" };
        for (size_t i = 0; i < mods.size(); i++) {
            std::string l = mods[i].name;
            for (size_t k = 0; k < l.size(); k++) if (l[k] >= 'A' && l[k] <= 'Z') l[k] = (char)(l[k] + 32);
            for (int p = 0; p < 6; p++) if (l.find(pats[p]) != std::string::npos) { ov.insert(mods[i].name); break; }
        }
        if (!ov.empty()) {
            out += "; overlays injected: ";
            bool first = true;
            for (std::set<std::string>::const_iterator i = ov.begin(); i != ov.end(); ++i) { if (!first) out += ", "; out += *i; first = false; }
        }
        return out;
    } catch (...) { return std::string(); }
}

// The <log encoding="base64/zlib"> element of a Feral dump XML = a base64/zlib wrapped minidump. false = none.
inline bool extract_dump_minidump(const std::wstring& path, std::string& md) {
    md.clear();
    try {
        std::string xml;
        if (!detail::read_file(path, xml)) return false;
        static const char PFX[] = "<log encoding=\"base64/zlib\"";
        size_t from = 0;
        for (;;) {
            size_t p = xml.find(PFX, from);
            if (p == std::string::npos) return false;
            size_t cb, ce, nx;
            if (detail::match_cdata_after(xml, p + sizeof(PFX) - 1, cb, ce, nx)) {
                std::string b64 = xml.substr(cb, ce - cb), z, raw;
                if (!base64_decode(b64, z) || !inflate_zlib(z, raw)) return false;
                if (raw.size() < 4 || memcmp(raw.data(), "MDMP", 4) != 0) return false;
                md.swap(raw);
                return true;
            }
            from = p + 1;
        }
    } catch (...) { md.clear(); return false; }
}

// parse_minidump_summary() of a Feral dump: a raw .dmp directly, else the XML's embedded copy. "" = None.
inline std::string dump_minidump_summary(const std::wstring& path) {
    try {
        std::wstring nm = detail::name_of(path);
        size_t dot = nm.rfind(L'.');
        bool is_dmp = dot != std::wstring::npos && dot > 0 && detail::lower_w(nm.substr(dot)) == L".dmp";
        std::string md;
        bool have = false;
        if (is_dmp) {
            std::string raw;
            if (detail::read_file(path, raw) && raw.size() >= 4 && memcmp(raw.data(), "MDMP", 4) == 0) { md.swap(raw); have = true; }
        }
        if (!have) have = extract_dump_minidump(path, md);
        return have ? parse_minidump_summary(md) : std::string();
    } catch (...) { return std::string(); }
}

// The logs embedded in the dump XML: <file encoding="base64/zlib" filename="NAME" ...> for NAME in wanted. Result in
// document order (a repeated name keeps its first position, last decodable value wins); text = last tail_kb*1024 code
// points of the decoded (utf-8, replace) text.
inline std::vector<std::pair<std::string, std::string> > extract_dump_logs(const std::wstring& path,
        const std::vector<std::string>& wanted, size_t tail_kb = 64) {
    std::vector<std::pair<std::string, std::string> > out;
    try {
        std::string xml;
        if (!detail::read_file(path, xml)) return out;
        static const char PFX[] = "<file encoding=\"base64/zlib\" filename=\"";
        const size_t plen = sizeof(PFX) - 1, tail = tail_kb * 1024;
        size_t from = 0;
        for (;;) {
            size_t p = xml.find(PFX, from);
            if (p == std::string::npos) break;
            size_t q = xml.find('"', p + plen);
            size_t cb, ce, nx;
            if (q == std::string::npos || q == p + plen || !detail::match_cdata_after(xml, q + 1, cb, ce, nx)) { from = p + 1; continue; }
            from = nx;
            std::string name = xml.substr(p + plen, q - p - plen);
            if (std::find(wanted.begin(), wanted.end(), name) == wanted.end()) continue;
            std::string z, raw;
            if (!base64_decode(xml.substr(cb, ce - cb), z) || !inflate_zlib(z, raw)) continue;
            std::string text;
            detail::utf8_replace((const unsigned char*)raw.data(), raw.size(), text);
            if (tail && detail::utf8_count(text) > tail) text = detail::utf8_tail(text, tail);
            bool found = false;
            for (size_t i = 0; i < out.size(); i++) if (out[i].first == name) { out[i].second = text; found = true; break; }
            if (!found) out.push_back(std::make_pair(name, text));
        }
    } catch (...) {}
    return out;
}

}  // namespace crdump

#endif  // CR_DUMP_INC
