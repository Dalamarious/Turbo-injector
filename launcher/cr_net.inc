// The native crash reporter, part 2: Discord upload (crash_reporter.py post_to_discord) and plain GETs, over WinHTTP.
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

namespace cr {

struct HttpResult {
    int status = 0;            // 0 = no answer (network error; err says why)
    std::string body, retry_after, err;
};

static HttpResult http(const std::string& method, const std::string& url, const std::string& headers, const std::string& body,
                       const wchar_t* agent, int timeout_ms) {
    HttpResult r;
    std::wstring wurl = wd(url);
    URL_COMPONENTS uc{sizeof uc};
    wchar_t host[256] = {}, path[4096] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 4096;
    wchar_t extra[4096] = {};
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 4096;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) { r.err = fmt("bad URL (%lu)", GetLastError()); return r; }
    std::wstring obj = std::wstring(path) + extra;
    HINTERNET s = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) { r.err = fmt("WinHttpOpen failed (%lu)", GetLastError()); return r; }
    WinHttpSetTimeouts(s, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    HINTERNET c = WinHttpConnect(s, host, uc.nPort, 0);
    HINTERNET q = c ? WinHttpOpenRequest(c, wd(method).c_str(), obj.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                         uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                    : nullptr;
    if (!q) {
        r.err = fmt("could not connect (%lu)", GetLastError());
        if (c) WinHttpCloseHandle(c);
        WinHttpCloseHandle(s);
        return r;
    }
    std::wstring wh = wd(headers);
    BOOL ok = WinHttpSendRequest(q, wh.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : wh.c_str(), wh.empty() ? 0 : DWORD(-1L),
                                 body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(), DWORD(body.size()), DWORD(body.size()), 0);
    if (ok) ok = WinHttpReceiveResponse(q, nullptr);
    if (!ok) {
        DWORD e = GetLastError();
        r.err = e == ERROR_WINHTTP_TIMEOUT ? "timed out" : e == ERROR_WINHTTP_NAME_NOT_RESOLVED ? "no network (name not resolved)"
              : e == ERROR_WINHTTP_CANNOT_CONNECT ? "could not connect" : fmt("network error %lu", e);
    } else {
        DWORD code = 0, sz = sizeof code;
        WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
        r.status = int(code);
        wchar_t ra[64] = {};
        DWORD rsz = sizeof ra;
        if (WinHttpQueryHeaders(q, WINHTTP_QUERY_CUSTOM, L"Retry-After", ra, &rsz, WINHTTP_NO_HEADER_INDEX)) r.retry_after = u8(ra);
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(q, &avail) || !avail) break;
            size_t at = r.body.size();
            r.body.resize(at + avail);
            DWORD got = 0;
            if (!WinHttpReadData(q, &r.body[at], avail, &got)) { r.body.resize(at); break; }
            r.body.resize(at + got);
            if (r.body.size() > (8u << 20)) break;
        }
    }
    WinHttpCloseHandle(q);
    WinHttpCloseHandle(c);
    WinHttpCloseHandle(s);
    return r;
}

// json.dumps (ensure_ascii): non-ASCII as \uXXXX, astral characters as surrogate pairs
static std::string json_str(const std::string& s8) {
    std::wstring w = wd(fix_utf8(s8));
    std::string o = "\"";
    for (wchar_t c : w) {
        if (c == L'"') o += "\\\"";
        else if (c == L'\\') o += "\\\\";
        else if (c == L'\n') o += "\\n";
        else if (c == L'\r') o += "\\r";
        else if (c == L'\t') o += "\\t";
        else if (c == L'\b') o += "\\b";
        else if (c == L'\f') o += "\\f";
        else if (c < 0x20 || c > 0x7E) o += fmt("\\u%04x", unsigned(c));
        else o += char(c);
    }
    return o + "\"";
}

typedef std::vector<std::pair<std::string, std::string>> Files;   // (file name, bytes)
static const size_t MAX_REPORT_BYTES = 7u * 1024 * 1024;

struct PostError {
    int code = 0;              // HTTP status, 0 = no answer
    std::string reason, detail;
};

static void status_style(const std::string& status, std::string& title, int& color) {
    if (status == "crash") { title = "\xF0\x9F\x94\xB4 CRASH"; color = 0xE74C3C; }
    else if (status == "unstable") { title = "\xF0\x9F\x9F\xA2 NO CRASH \xE2\x80\x94 asserts/errors fired during play"; color = 0x2ECC71; }
    else if (status == "nolog") { title = "\xF0\x9F\x9F\xA2 NO CRASH \xE2\x80\x94 message_log was not updating (game logging off?)"; color = 0x2ECC71; }
    else if (status == "savemap") { title = "\xF0\x9F\x9F\xA2 NO CRASH \xE2\x80\x94 old save \xE2\x86\x94 current map mismatch (tester-side)"; color = 0x2ECC71; }
    else if (status == "prevdump") { title = "\xE2\x9A\xAA Crash dump from an earlier session"; color = 0x95A5A6; }
    else if (status == "aiwatch") { title = "\xF0\x9F\xA7\xAD AI watch - what the AI planned each round"; color = 0x3498DB; }
    else if (status == "vpbattle") { title = "\xE2\x9A\x94\xEF\xB8\x8F Battle against the virtual player"; color = 0x1ABC9C; }
    else { title = "\xF0\x9F\x9F\xA2 NO CRASH"; color = 0x2ECC71; }
}
static const char* reason_phrase(int c) {
    switch (c) {
        case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden"; case 404: return "Not Found";
        case 405: return "Method Not Allowed"; case 413: return "Request Entity Too Large"; case 429: return "Too Many Requests";
        case 500: return "Internal Server Error"; case 502: return "Bad Gateway"; case 503: return "Service Unavailable";
        default: return "";
    }
}
static std::string mime(const std::string& name) {
    std::string l = lower(name);
    if (ends(l, ".txt")) return "text/plain";
    if (ends(l, ".zip")) return "application/zip";
    if (ends(l, ".tsv")) return "text/tab-separated-values";
    if (ends(l, ".log")) return "application/octet-stream";
    return "application/octet-stream";
}
static const wchar_t* g_agent = L"RIS Crash Reporter/0.2.0";

// One multipart POST with 429 (Retry-After, 5 retries) and 413 (drop the largest file) handling. Returns the HTTP status
// (2xx), or false with err filled (Python raised).
static bool post_once(const std::string& url, const std::string& payload, Files files, int& http_status, PostError& err) {
    int rate = 0;
    for (;;) {
        char bnd[64];
        unsigned long long rnd = (unsigned long long)GetTickCount64() * 6364136223846793005ull ^ (unsigned long long)GetCurrentProcessId() ^ (unsigned long long)rand() << 20;
        sprintf_s(bnd, "----RISCR%016llx%08x", rnd, unsigned(rand()) * 2654435761u);
        std::string body;
        body += std::string("--") + bnd + "\r\n";
        body += "Content-Disposition: form-data; name=\"payload_json\"\r\n";
        body += "Content-Type: application/json\r\n\r\n";
        body += payload + "\r\n";
        for (size_t i = 0; i < files.size(); i++) {
            std::string blob = files[i].second;
            if (blob.size() > MAX_REPORT_BYTES) blob = blob.substr(blob.size() - MAX_REPORT_BYTES);
            body += std::string("--") + bnd + "\r\n";
            body += fmt("Content-Disposition: form-data; name=\"files[%u]\"; filename=\"%s\"\r\n", unsigned(i), files[i].first.c_str());
            body += "Content-Type: " + mime(files[i].first) + "\r\n\r\n";
            body += blob + "\r\n";
        }
        body += std::string("--") + bnd + "--\r\n";
        HttpResult r = http("POST", url, std::string("Content-Type: multipart/form-data; boundary=") + bnd + "\r\n", body, g_agent, 60000);
        if (r.status >= 200 && r.status < 300) { http_status = r.status; return true; }
        if (r.status == 429 && rate < 5) {
            rate++;
            // Python: float(Retry-After or 2.0), 2.0 when it does not parse; "0" waits 0.5 s
            const std::string ra = strip(r.retry_after);
            char* e = nullptr;
            double d = strtod(ra.c_str(), &e);
            if (ra.empty() || e == ra.c_str() || *e || d != d) d = 2.0;
            if (d < 0) d = 0;
            Sleep(DWORD(((std::min)(d, 30.0) + 0.5) * 1000));
            continue;
        }
        if (r.status == 413 && !files.empty()) {
            size_t big = 0;
            for (size_t i = 1; i < files.size(); i++) if (files[i].second.size() > files[big].second.size()) big = i;
            files.erase(files.begin() + big);
            continue;
        }
        err.code = r.status;
        err.reason = r.status ? reason_phrase(r.status) : r.err;
        err.detail = cut(fix_utf8(r.body), 300);
        return false;
    }
}

// post_to_discord: the embed (title/colour by status, description up to 4000 characters), files in messages of 10.
static bool post_to_discord(const std::string& url, const std::string& message, const Files& attachments, const std::string& status,
                            int& http_status, PostError& err) {
    std::string title;
    int color = 0;
    status_style(status, title, color);
    Files files;
    for (auto& a : attachments) if (!a.second.empty()) files.push_back(a);
    std::string payload = "{\"embeds\": [{\"title\": " + json_str(title) + ", \"description\": " + json_str(cut(message, 4000)) +
                          ", \"color\": " + fmt("%d", color) + "}]}";
    std::vector<Files> chunks;
    for (size_t i = 0; i < files.size(); i += 10) chunks.push_back(Files(files.begin() + i, files.begin() + (std::min)(files.size(), i + 10)));
    if (chunks.empty()) chunks.push_back(Files());
    if (!post_once(url, payload, chunks[0], http_status, err)) return false;
    for (size_t k = 1; k < chunks.size(); k++) {
        std::string p = "{\"embeds\": [{\"title\": " + json_str(title + " \xE2\x80\x94 attachments (part " + fmt("%u", unsigned(k + 1)) + ")") +
                        ", \"color\": " + fmt("%d", color) + "}]}";
        int st = 0;
        if (!post_once(url, p, chunks[k], st, err)) return false;
    }
    return true;
}
static std::string post_error_text(const PostError& e) {   // str(HTTPError) / str(URLError)
    if (e.code) return fmt("HTTP Error %d: %s", e.code, e.reason.c_str());
    return "<urlopen error " + e.reason + ">";
}
static bool http_get(const std::string& url, std::string& body, const wchar_t* agent, const std::string& headers = "") {
    HttpResult r = http("GET", url, headers, std::string(), agent, 8000);
    if (r.status < 200 || r.status >= 300) return false;
    body = r.body;
    return true;
}

}  // namespace cr
