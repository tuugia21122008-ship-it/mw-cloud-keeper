// Standalone cross-platform MiniWorld Cloud Room Keeper (Linux / Docker / GitHub Actions / Termux / Windows).
// Runs 100% headlessly using pool accounts (MW_BOT_POOL_JSON or mw_bot_pool.json) with zero game client.

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winhttp.h>
using SockType = SOCKET;
constexpr SockType BAD_SOCK = INVALID_SOCKET;
inline void closeSock(SockType s) { if (s != BAD_SOCK) closesocket(s); }
#else
#include <arpa/inet.h>
#include <curl/curl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using SockType = int;
constexpr SockType BAD_SOCK = -1;
inline void closeSock(SockType s) { if (s >= 0) close(s); }
#endif

#if __has_include(<nlohmann/json.hpp>)
#include <nlohmann/json.hpp>
#else
#include "json.hpp"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace keeper_cloud {

using json = nlohmann::json;

// Centralize protocol endpoints, keys, and runtime tunables so re-targeting edits one block.
namespace CONFIG {
    constexpr const char* ACC_AUTH_URL = "https://acchm.miniworldgame.com:14100/";
    constexpr const char* ACCHM_WS_CONN_URL = "http://acchm-vnz.miniworldgame.com:4000/conn";
    constexpr const char* ACCHM_HTTP_KEY = "#PbW9ssN6H^MxE*vGe9B5r#jX4$sJrdK";
    constexpr const char* CLOUD_BASE_URL = "http://cs-gsmgr-hk.miniworldgame.com";
    constexpr const char* CLOUD_API_URL = "http://cs-apiserver-hk.miniworldgame.com";
    constexpr const char* CHATPUSH_LB_HOST = "http://chatpush.miniworldgame.com:19601";
    constexpr const char* CHATPUSH_KEY = "#Chat@Push.99#";
    constexpr uint8_t CP_ENC_KEY[4] = {18, 35, 52, 69};
    constexpr uint8_t XXTEA_KEY[16] = {
        0xb4, 0x8e, 0x6e, 0xf4, 0x4e, 0xd1, 0x3e, 0xee,
        0x60, 0x61, 0x41, 0x75, 0x0e, 0x72, 0x9c, 0xf4
    };
    constexpr int ENV = 10;
    constexpr const char* CHANNEL = "999";
    constexpr int APP_VER = 67343;
    constexpr const char* APP_VER_STR = "1.7.15";
    constexpr const char* LANG = "vie";
    constexpr const char* COUNTRY = "VN";
    constexpr const char* ZONE = "VNZ";
    constexpr const char* CLIENT_TYPE = "pc";
    constexpr int64_t DEFAULT_MAIN_UIN = 1320892358LL;
    constexpr double AUTH_TTL_SEC = 600.0;
    constexpr double SYNC_INTERVAL_SEC = 3.0;
    constexpr int TARGET_BUFFER = 4;
    constexpr int MAX_ENSURE_PER_MAP = 6;
    constexpr int MAX_CREATES_PER_TICK = 20;
    constexpr double PENDING_COUNT_TTL_SEC = 10.0;
    constexpr double PENDING_MAX_TTL_SEC = 20.0;
}

namespace {

double nowSec() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void sleepMs(int ms) {
    if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

std::string envStr(const char* name, const std::string& def = "") {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : def;
}

int envInt(const char* name, int def) {
    std::string s = envStr(name);
    if (s.empty()) return def;
    try { return std::stoi(s); } catch (...) { return def; }
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && (uint8_t)s[a] <= 0x20) ++a;
    while (b > a && (uint8_t)s[b - 1] <= 0x20) --b;
    return s.substr(a, b - a);
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return s;
}

bool isAllDigits(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) if (c < '0' || c > '9') return false;
    return true;
}

std::vector<std::string> splitWords(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (uint8_t)s[i] <= 0x20) ++i;
        size_t j = i;
        while (j < s.size() && (uint8_t)s[j] > 0x20) ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::string timeStr() {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char buf[32]{};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmv);
    return buf;
}

std::string jstr(const json& obj, const char* key, const std::string& def = "") {
    if (!obj.is_object() || !obj.contains(key)) return def;
    const auto& v = obj[key];
    if (v.is_string()) return v.get<std::string>();
    if (v.is_number_integer()) return std::to_string(v.get<int64_t>());
    if (v.is_number_unsigned()) return std::to_string(v.get<uint64_t>());
    return def;
}

int64_t jint(const json& obj, const char* key, int64_t def = 0) {
    if (!obj.is_object() || !obj.contains(key)) return def;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number_unsigned()) return (int64_t)v.get<uint64_t>();
    if (v.is_string()) {
        try { return std::stoll(trim(v.get<std::string>())); } catch (...) {}
    }
    return def;
}

// Pure RFC 1321 MD5 implementation to avoid OpenSSL 3 deprecation warnings across Linux distros.
std::string md5Hex(const std::string& input) {
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391
    };
    static const uint32_t S[64] = {
        7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
        5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
        4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
        6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
    };
    std::vector<uint8_t> msg(input.begin(), input.end());
    uint64_t bitLen = (uint64_t)msg.size() * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0);
    for (int i = 0; i < 8; ++i) msg.push_back((uint8_t)((bitLen >> (i * 8)) & 0xFF));

    uint32_t a0 = 0x67452301, b0 = 0xefcdab89, c0 = 0x98badcfe, d0 = 0x10325476;
    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t M[16];
        for (int i = 0; i < 16; ++i) {
            size_t j = off + i * 4;
            M[i] = (uint32_t)msg[j] | ((uint32_t)msg[j + 1] << 8)
                 | ((uint32_t)msg[j + 2] << 16) | ((uint32_t)msg[j + 3] << 24);
        }
        uint32_t A = a0, B = b0, C = c0, D = d0;
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t F = 0, g = 0;
            if (i < 16) { F = (B & C) | ((~B) & D); g = i; }
            else if (i < 32) { F = (D & B) | ((~D) & C); g = (5 * i + 1) % 16; }
            else if (i < 48) { F = B ^ C ^ D; g = (3 * i + 5) % 16; }
            else { F = C ^ (B | (~D)); g = (7 * i) % 16; }
            F = F + A + K[i] + M[g];
            A = D;
            D = C;
            C = B;
            B = B + ((F << S[i]) | (F >> (32 - S[i])));
        }
        a0 += A; b0 += B; c0 += C; d0 += D;
    }
    uint32_t digest[4] = {a0, b0, c0, d0};
    static const char HEX[] = "0123456789abcdef";
    std::string out;
    out.reserve(32);
    for (int i = 0; i < 4; ++i) {
        for (int b = 0; b < 4; ++b) {
            uint8_t byte = (uint8_t)((digest[i] >> (b * 8)) & 0xFF);
            out.push_back(HEX[(byte >> 4) & 0xF]);
            out.push_back(HEX[byte & 0xF]);
        }
    }
    return out;
}

std::string urlEncode(const std::string& s) {
    static const char HEX[] = "0123456789ABCDEF";
    std::string out;
    for (uint8_t c : s) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back((char)c);
        } else {
            out.push_back('%');
            out.push_back(HEX[(c >> 4) & 0xF]);
            out.push_back(HEX[c & 0xF]);
        }
    }
    return out;
}

std::string base64Encode(const uint8_t* data, size_t len) {
    static const char TBL[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < len) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < len) v |= (uint32_t)data[i + 2];
        out.push_back(TBL[(v >> 18) & 0x3F]);
        out.push_back(TBL[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? TBL[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? TBL[v & 0x3F] : '=');
    }
    return out;
}

void randomBytes(uint8_t* out, size_t len) {
    static thread_local std::mt19937_64 rng((uint64_t)nowMs() ^ (uint64_t)std::random_device{}());
    for (size_t i = 0; i < len; ++i) out[i] = (uint8_t)(rng() & 0xFF);
}

std::string randomHex(size_t numBytes) {
    static const char HEX[] = "0123456789abcdef";
    std::vector<uint8_t> buf(numBytes);
    randomBytes(buf.data(), numBytes);
    std::string s;
    s.reserve(numBytes * 2);
    for (uint8_t b : buf) {
        s.push_back(HEX[(b >> 4) & 0xF]);
        s.push_back(HEX[b & 0xF]);
    }
    return s;
}

// ---------------------------------------------------------------------------
// Cross-platform synchronous HTTP/HTTPS helper
// ---------------------------------------------------------------------------
struct HttpResp {
    int status = 0;
    std::string body;
    std::string error;
    bool ok() const { return status >= 200 && status < 300; }
};

#ifdef _WIN32
std::wstring toWide(const std::string& u8) {
    if (u8.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), (int)u8.size(), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.data(), (int)u8.size(), w.data(), n);
    return w;
}

HttpResp httpReq(const std::string& method, const std::string& url, const std::string& body,
                 const std::vector<std::pair<std::string, std::string>>& headers, int timeoutMs) {
    HttpResp res;
    std::wstring wUrl = toWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t hostBuf[256]{}, pathBuf[4096]{};
    uc.lpszHostName = hostBuf; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = pathBuf; uc.dwUrlPathLength = 4096;
    uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wUrl.c_str(), (DWORD)wUrl.size(), 0, &uc)) {
        res.error = "crack_url";
        return res;
    }
    std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.lpszExtraInfo && uc.dwExtraInfoLength > 0) path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    static HINTERNET sSession = WinHttpOpen(L"MiniWorld/1.7.15", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!sSession) { res.error = "session"; return res; }
    HINTERNET hConn = WinHttpConnect(sSession, host.c_str(), uc.nPort, 0);
    if (!hConn) { res.error = "connect"; return res; }
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    std::wstring wMethod = toWide(method);
    HINTERNET hReq = WinHttpOpenRequest(hConn, wMethod.c_str(), path.c_str(), nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConn); res.error = "open_req"; return res; }
    WinHttpSetTimeouts(hReq, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    for (const auto& kv : headers) {
        std::wstring h = toWide(kv.first + ": " + kv.second + "\r\n");
        WinHttpAddRequestHeaders(hReq, h.c_str(), (DWORD)h.size(), WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    LPVOID bPtr = body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data());
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, bPtr, (DWORD)body.size(), (DWORD)body.size(), 0)
        && WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD code = 0, sz = sizeof(code);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &code, &sz, WINHTTP_NO_HEADER_INDEX);
        res.status = (int)code;
        while (true) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hReq, &avail) || avail == 0) break;
            size_t cur = res.body.size();
            res.body.resize(cur + avail);
            DWORD got = 0;
            if (!WinHttpReadData(hReq, res.body.data() + cur, avail, &got)) { res.body.resize(cur); break; }
            res.body.resize(cur + got);
        }
    } else {
        res.error = "send_recv";
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    return res;
}
#else
size_t curlWriteCb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    size_t total = size * nmemb;
    static_cast<std::string*>(userdata)->append(ptr, total);
    return total;
}

HttpResp httpReq(const std::string& method, const std::string& url, const std::string& body,
                 const std::vector<std::pair<std::string, std::string>>& headers, int timeoutMs) {
    HttpResp res;
    CURL* curl = curl_easy_init();
    if (!curl) { res.error = "curl_init"; return res; }
    curl_slist* hdrList = nullptr;
    for (const auto& kv : headers) {
        hdrList = curl_slist_append(hdrList, (kv.first + ": " + kv.second).c_str());
    }
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)timeoutMs);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, (long)std::min(timeoutMs, 6000));
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "MiniWorld/1.7.15");
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &res.body);
    if (hdrList) curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrList);
    if (method == "POST") {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)body.size());
    } else if (method != "GET") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, method.c_str());
        if (!body.empty()) {
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.data());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)body.size());
        }
    }
    CURLcode rc = curl_easy_perform(curl);
    if (rc == CURLE_OK) {
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        res.status = (int)code;
    } else {
        res.error = curl_easy_strerror(rc);
    }
    if (hdrList) curl_slist_free_all(hdrList);
    curl_easy_cleanup(curl);
    return res;
}
#endif

// ---------------------------------------------------------------------------
// XXTEA + MsgPack + Raw WebSocket s2/s2t minting
// ---------------------------------------------------------------------------
uint32_t xxteaMx(uint32_t z, uint32_t y, uint32_t s, const uint32_t k[4], uint32_t p, uint32_t e) {
    return (((z >> 5) ^ (y << 2)) + ((y >> 3) ^ (z << 4))) ^ ((s ^ y) + (k[(p & 3) ^ e] ^ z));
}

std::vector<uint8_t> xxteaEncrypt(const std::vector<uint8_t>& data) {
    if (data.empty()) return {};
    uint32_t nBytes = (uint32_t)data.size();
    size_t wordsData = (nBytes + ((4 - (nBytes % 4)) % 4)) / 4;
    std::vector<uint32_t> v(1 + wordsData, 0);
    v[0] = htonl(nBytes);
    std::memcpy(&v[1], data.data(), nBytes);
    uint32_t k[4];
    std::memcpy(k, CONFIG::XXTEA_KEY, 16);
    uint32_t n = (uint32_t)v.size() - 1, z = v[n], q = 6 + 52 / (n + 1), s = 0;
    while (q-- > 0) {
        s += 0x9E3779B9u;
        uint32_t e = (s >> 2) & 3;
        for (uint32_t p = 0; p < n; ++p) { v[p] += xxteaMx(z, v[p + 1], s, k, p, e); z = v[p]; }
        v[n] += xxteaMx(z, v[0], s, k, n, e);
        z = v[n];
    }
    std::vector<uint8_t> out(v.size() * 4);
    std::memcpy(out.data(), v.data(), out.size());
    return out;
}

std::vector<uint8_t> xxteaDecrypt(const std::vector<uint8_t>& data) {
    if (data.empty() || (data.size() % 4) != 0) return {};
    size_t cnt = data.size() / 4;
    std::vector<uint32_t> v(cnt);
    std::memcpy(v.data(), data.data(), data.size());
    uint32_t k[4];
    std::memcpy(k, CONFIG::XXTEA_KEY, 16);
    uint32_t n = (uint32_t)cnt - 1, z = v[n], y = v[0], q = 6 + 52 / (n + 1), s = q * 0x9E3779B9u;
    while (s != 0) {
        uint32_t e = (s >> 2) & 3;
        for (uint32_t p = n; p > 0; --p) { z = v[p - 1]; v[p] -= xxteaMx(z, y, s, k, p, e); y = v[p]; }
        z = v[n]; v[0] -= xxteaMx(z, y, s, k, 0, e); y = v[0];
        s -= 0x9E3779B9u;
    }
    uint32_t origLen = ntohl(v[0]);
    if (origLen > (cnt - 1) * 4) return {};
    std::vector<uint8_t> out(origLen);
    if (origLen > 0) std::memcpy(out.data(), &v[1], origLen);
    return out;
}

void mpInt(std::vector<uint8_t>& b, int64_t v) {
    if (v >= 0 && v <= 0x7F) { b.push_back((uint8_t)v); return; }
    if (v >= 0 && v <= 0xFF) { b.push_back(0xCC); b.push_back((uint8_t)v); return; }
    if (v >= 0 && v <= 0xFFFF) { b.push_back(0xCD); b.push_back((uint8_t)(v >> 8)); b.push_back((uint8_t)v); return; }
    if (v >= 0 && v <= 0xFFFFFFFFLL) {
        b.push_back(0xCE);
        for (int sh = 24; sh >= 0; sh -= 8) b.push_back((uint8_t)((v >> sh) & 0xFF));
        return;
    }
    b.push_back(0xD3);
    for (int sh = 56; sh >= 0; sh -= 8) b.push_back((uint8_t)(((uint64_t)v >> sh) & 0xFF));
}

void mpStr(std::vector<uint8_t>& b, const std::string& s) {
    size_t n = s.size();
    if (n <= 31) b.push_back((uint8_t)(0xA0 | n));
    else if (n <= 0xFF) { b.push_back(0xD9); b.push_back((uint8_t)n); }
    else { b.push_back(0xDA); b.push_back((uint8_t)(n >> 8)); b.push_back((uint8_t)n); }
    b.insert(b.end(), s.begin(), s.end());
}

json mpRead(const uint8_t* buf, size_t len, size_t& off) {
    if (off >= len) return nullptr;
    uint8_t b = buf[off++];
    if (b <= 0x7F) return (int64_t)b;
    if (b >= 0xE0) return (int64_t)(int8_t)b;
    if (b >= 0x80 && b <= 0x8F) {
        json d = json::object();
        for (int i = 0; i < (b & 0x0F); ++i) {
            json k = mpRead(buf, len, off);
            json v = mpRead(buf, len, off);
            d[k.is_string() ? k.get<std::string>() : k.dump()] = v;
        }
        return d;
    }
    if (b >= 0x90 && b <= 0x9F) {
        json a = json::array();
        for (int i = 0; i < (b & 0x0F); ++i) a.push_back(mpRead(buf, len, off));
        return a;
    }
    if (b >= 0xA0 && b <= 0xBF) {
        size_t n = b & 0x1F;
        if (off + n > len) { off = len; return ""; }
        std::string s((const char*)buf + off, n);
        off += n;
        return s;
    }
    if (b == 0xC0) return nullptr;
    if (b == 0xC2) return false;
    if (b == 0xC3) return true;
    auto rBE = [&](size_t nb) -> uint64_t {
        uint64_t v = 0;
        for (size_t i = 0; i < nb && off < len; ++i) v = (v << 8) | buf[off++];
        return v;
    };
    if (b == 0xC4 || b == 0xD9) { size_t n = (size_t)rBE(1); n = std::min(n, len - off); std::string s((const char*)buf + off, n); off += n; return s; }
    if (b == 0xC5 || b == 0xDA) { size_t n = (size_t)rBE(2); n = std::min(n, len - off); std::string s((const char*)buf + off, n); off += n; return s; }
    if (b == 0xCC) return (int64_t)rBE(1);
    if (b == 0xCD) return (int64_t)rBE(2);
    if (b == 0xCE) return (int64_t)rBE(4);
    if (b == 0xCF) return (uint64_t)rBE(8);
    if (b == 0xD0) return (int64_t)(int8_t)rBE(1);
    if (b == 0xD1) return (int64_t)(int16_t)rBE(2);
    if (b == 0xD2) return (int64_t)(int32_t)rBE(4);
    if (b == 0xD3) return (int64_t)rBE(8);
    return nullptr;
}

bool setSockTimeout(SockType s, int ms) {
#ifdef _WIN32
    DWORD tv = (DWORD)ms;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&tv), sizeof(tv));
#else
    timeval tv{};
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
    return true;
}

bool sendAllBytes(SockType s, const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        int n = (int)send(s, p + sent, (int)(len - sent), 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

bool fetchWsS2(int64_t uin, const std::string& token, const std::string& devId, std::string& outS2, std::string& outS2t) {
    HttpResp cResp = httpReq("GET", CONFIG::ACCHM_WS_CONN_URL, "", {}, 5000);
    if (!cResp.ok()) return false;
    std::string rest = trim(cResp.body);
    if (rest.rfind("ws://", 0) == 0) rest = rest.substr(5);
    else if (rest.rfind("http://", 0) == 0) rest = rest.substr(7);
    if (rest.empty()) return false;

    size_t slash = rest.find('/');
    std::string hostPort = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string path = (slash == std::string::npos) ? "/" : rest.substr(slash);
    size_t colon = hostPort.find(':');
    std::string host = (colon == std::string::npos) ? hostPort : hostPort.substr(0, colon);
    std::string portStr = (colon == std::string::npos) ? "80" : hostPort.substr(colon + 1);

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) return false;
    SockType sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock == BAD_SOCK) { freeaddrinfo(res); return false; }
    setSockTimeout(sock, 6000);
    if (connect(sock, res->ai_addr, (int)res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        closeSock(sock);
        return false;
    }
    freeaddrinfo(res);

    uint8_t keyRaw[16];
    randomBytes(keyRaw, 16);
    std::string req =
        "GET " + path + " HTTP/1.1\r\n"
        "Host: " + hostPort + "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: " + base64Encode(keyRaw, 16) + "\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!sendAllBytes(sock, req.data(), req.size())) { closeSock(sock); return false; }

    std::string hdr;
    char buf[2048];
    while (hdr.find("\r\n\r\n") == std::string::npos) {
        int r = (int)recv(sock, buf, sizeof(buf), 0);
        if (r <= 0) { closeSock(sock); return false; }
        hdr.append(buf, (size_t)r);
        if (hdr.size() > 16384) { closeSock(sock); return false; }
    }
    size_t endHdr = hdr.find("\r\n\r\n");
    if (hdr.substr(0, hdr.find("\r\n")).find("101") == std::string::npos) { closeSock(sock); return false; }
    std::vector<uint8_t> extra;
    if (endHdr + 4 < hdr.size()) extra.assign(hdr.begin() + (ptrdiff_t)(endHdr + 4), hdr.end());

    auto recvBuf = [&](uint8_t* dst, size_t n) -> bool {
        size_t got = 0;
        if (!extra.empty()) {
            size_t take = std::min(n, extra.size());
            std::memcpy(dst, extra.data(), take);
            extra.erase(extra.begin(), extra.begin() + (ptrdiff_t)take);
            got += take;
        }
        while (got < n) {
            int r = (int)recv(sock, reinterpret_cast<char*>(dst + got), (int)(n - got), 0);
            if (r <= 0) return false;
            got += (size_t)r;
        }
        return true;
    };

    std::vector<uint8_t> authMp;
    authMp.push_back(0x94);
    mpInt(authMp, 0);
    mpInt(authMp, 1);
    mpStr(authMp, token);
    authMp.push_back(0x89);
    mpStr(authMp, "appid"); mpInt(authMp, std::stoi(CONFIG::CHANNEL));
    mpStr(authMp, "uin"); mpInt(authMp, uin);
    mpStr(authMp, "lang"); mpStr(authMp, CONFIG::LANG);
    mpStr(authMp, "country"); mpStr(authMp, CONFIG::COUNTRY);
    mpStr(authMp, "zone"); mpStr(authMp, CONFIG::ZONE);
    mpStr(authMp, "device_id"); mpStr(authMp, devId);
    mpStr(authMp, "app_version"); mpStr(authMp, CONFIG::APP_VER_STR);
    mpStr(authMp, "channel"); mpInt(authMp, std::stoi(CONFIG::CHANNEL));
    mpStr(authMp, "client_type"); mpStr(authMp, CONFIG::CLIENT_TYPE);

    auto enc = xxteaEncrypt(authMp);
    uint8_t mask[4];
    randomBytes(mask, 4);
    std::vector<uint8_t> frame;
    frame.push_back(0x82);
    if (enc.size() < 126) frame.push_back((uint8_t)(0x80 | enc.size()));
    else { frame.push_back(0x80 | 126); frame.push_back((uint8_t)(enc.size() >> 8)); frame.push_back((uint8_t)enc.size()); }
    frame.insert(frame.end(), mask, mask + 4);
    for (size_t i = 0; i < enc.size(); ++i) frame.push_back(enc[i] ^ mask[i & 3]);
    if (!sendAllBytes(sock, frame.data(), frame.size())) { closeSock(sock); return false; }

    uint8_t fhdr[2]{};
    if (!recvBuf(fhdr, 2)) { closeSock(sock); return false; }
    uint64_t flen = fhdr[1] & 0x7F;
    if (flen == 126) {
        uint8_t ext[2]{};
        if (!recvBuf(ext, 2)) { closeSock(sock); return false; }
        flen = ((uint64_t)ext[0] << 8) | ext[1];
    } else if (flen == 127) {
        uint8_t ext[8]{};
        if (!recvBuf(ext, 8)) { closeSock(sock); return false; }
        flen = 0;
        for (int i = 0; i < 8; ++i) flen = (flen << 8) | ext[i];
    }
    uint8_t fmask[4]{};
    bool masked = (fhdr[1] & 0x80) != 0;
    if (masked && !recvBuf(fmask, 4)) { closeSock(sock); return false; }
    if (flen == 0 || flen > 1048576) { closeSock(sock); return false; }
    std::vector<uint8_t> raw((size_t)flen);
    if (!recvBuf(raw.data(), (size_t)flen)) { closeSock(sock); return false; }
    closeSock(sock);
    if (masked) for (size_t i = 0; i < raw.size(); ++i) raw[i] ^= fmask[i & 3];

    auto dec = xxteaDecrypt(raw);
    size_t off = 0;
    json hbResp = mpRead(dec.data(), dec.size(), off);
    if (!hbResp.is_array() || hbResp.size() < 4 || !hbResp[3].is_string()) return false;
    std::string s2All = hbResp[3].get<std::string>();
    size_t pos = s2All.find('_');
    outS2 = (pos == std::string::npos) ? s2All : s2All.substr(0, pos);
    outS2t = (pos == std::string::npos) ? "" : s2All.substr(pos + 1);
    return outS2.size() == 32 && !outS2t.empty();
}

// ---------------------------------------------------------------------------
// Pool Account & Auth Manager
// ---------------------------------------------------------------------------
struct PoolAccount {
    int64_t uin = 0;
    std::string passwd;
    std::string devId;
};

struct AuthToken {
    int64_t uin = 0;
    std::string s2;
    std::string s2t;
    double ts = 0.0;
};

std::mutex gAuthMtx;
std::vector<PoolAccount> gPool;
std::unordered_set<std::string> gOwnedUins;
size_t gPoolIdx = 0;
AuthToken gActiveAuth;
std::unordered_map<int64_t, AuthToken> gAuthByUin;

void loadPoolAccounts() {
    std::lock_guard<std::mutex> lk(gAuthMtx);
    gPool.clear();
    gOwnedUins.clear();
    int64_t mainUin = CONFIG::DEFAULT_MAIN_UIN;
    std::string envMain = trim(envStr("MW_SELF_UIN"));
    if (isAllDigits(envMain)) mainUin = std::stoll(envMain);
    gOwnedUins.insert(std::to_string(mainUin));

    json arr = json::array();
    std::string envJson = trim(envStr("MW_BOT_POOL_JSON"));
    if (!envJson.empty()) {
        try { arr = json::parse(envJson); } catch (...) {}
    }
    if (!arr.is_array() || arr.empty()) {
        std::string poolFile = envStr("MW_POOL_FILE", "mw_bot_pool.json");
        std::ifstream ifs(poolFile);
        if (!ifs.is_open()) ifs.open("../mw_bot_pool.json");
        if (ifs.is_open()) {
            try { ifs >> arr; } catch (...) {}
        }
    }
    if (arr.is_array()) {
        for (const auto& el : arr) {
            if (!el.is_object()) continue;
            int64_t u = jint(el, "uin", 0);
            std::string p = jstr(el, "passwd");
            std::string d = jstr(el, "dev_id");
            if (u > 1000 && !p.empty() && !d.empty()) {
                gPool.push_back({u, p, d});
                gOwnedUins.insert(std::to_string(u));
            }
        }
    }
}

json acchmPost(const std::string& endpoint, const json& body, const std::string& devId, const std::string& sessId) {
    int64_t ts = (int64_t)nowSec();
    std::string reqId = md5Hex(devId + std::to_string(ts) + randomHex(4));
    std::string miniPayload =
        std::string("country_os=") + CONFIG::COUNTRY +
        "&device_apn=1&device_id=" + devId +
        "&device_ip=&device_plat=0&lang=" + CONFIG::LANG +
        "&session_id=" + sessId;
    std::string bodyStr = body.dump();
    std::string sortedQ = "request_id=" + reqId + "&sign_ver=2&timestamp=" + std::to_string(ts);
    std::string sign = md5Hex(miniPayload + sortedQ + bodyStr + CONFIG::ACCHM_HTTP_KEY);
    std::string url = std::string(CONFIG::ACC_AUTH_URL) + endpoint + "?sign_ver=2&request_id=" + reqId
                    + "&timestamp=" + std::to_string(ts) + "&sign=" + sign;
    HttpResp hr = httpReq("POST", url, bodyStr, {
        {"Content-Type", "application/json"},
        {"MN-PAYLOAD", miniPayload}
    }, 8000);
    if (!hr.ok()) return nullptr;
    try { return json::parse(hr.body); } catch (...) { return nullptr; }
}

bool loginAccountForS2(const PoolAccount& acc, AuthToken& outTok) {
    std::string sessId = md5Hex(acc.devId + std::to_string((int64_t)nowSec()));
    json body = {
        {"mode", "uin"},
        {"data", {{"uin", acc.uin}, {"passwd", acc.passwd}}},
        {"attach", {
            {"env", CONFIG::ENV},
            {"channel", CONFIG::CHANNEL},
            {"app_version", CONFIG::APP_VER},
            {"device_id", acc.devId},
            {"lang", CONFIG::LANG},
            {"client_type", CONFIG::CLIENT_TYPE},
            {"session_id", sessId}
        }}
    };
    json reg = acchmPost("auth/login", body, acc.devId, sessId);
    if (!reg.is_object() || jint(reg, "code", -1) != 0) return false;
    std::string token = jstr(reg["data"]["authinfo"], "token");
    if (token.empty()) return false;
    std::string s2, s2t;
    if (!fetchWsS2(acc.uin, token, acc.devId, s2, s2t)) return false;
    outTok = {acc.uin, s2, s2t, nowSec()};
    return true;
}

AuthToken ensureAuth(bool forceRotate = false) {
    std::lock_guard<std::mutex> lk(gAuthMtx);
    double now = nowSec();
    if (!forceRotate && !gActiveAuth.s2.empty() && (now - gActiveAuth.ts < CONFIG::AUTH_TTL_SEC)) {
        return gActiveAuth;
    }
    if (!gPool.empty()) {
        if (forceRotate) gPoolIdx = (gPoolIdx + 1) % gPool.size();
        size_t tries = std::min<size_t>(gPool.size(), 4);
        for (size_t i = 0; i < tries; ++i) {
            size_t idx = (gPoolIdx + i) % gPool.size();
            AuthToken tok;
            if (loginAccountForS2(gPool[idx], tok)) {
                gPoolIdx = idx;
                gActiveAuth = tok;
                gAuthByUin[tok.uin] = tok;
                std::printf("%s [auth] Minted fresh s2/s2t via pool UIN %lld\n", timeStr().c_str(), (long long)tok.uin);
                std::fflush(stdout);
                return gActiveAuth;
            }
        }
    }

    // Fallback: register fresh headless guest account in RAM if pool is empty or rate-limited.
    std::string devId = "WIN" + randomHex(16);
    std::string passwd = md5Hex(randomHex(8)).substr(0, 16);
    std::string sessId = md5Hex(devId + std::to_string((int64_t)now));
    json body = {
        {"mode", "fast"},
        {"data", {{"passwd", passwd}}},
        {"attach", {
            {"env", CONFIG::ENV},
            {"channel", CONFIG::CHANNEL},
            {"app_version", CONFIG::APP_VER},
            {"device_id", devId},
            {"lang", CONFIG::LANG},
            {"client_type", CONFIG::CLIENT_TYPE},
            {"session_id", sessId}
        }}
    };
    json reg = acchmPost("auth/reg", body, devId, sessId);
    if (reg.is_object() && jint(reg, "code", -1) == 0 && reg.contains("data")) {
        int64_t newUin = jint(reg["data"]["baseinfo"], "Uin", 0);
        std::string token = jstr(reg["data"]["authinfo"], "token");
        std::string s2, s2t;
        if (newUin > 1000 && !token.empty() && fetchWsS2(newUin, token, devId, s2, s2t)) {
            gPool.push_back({newUin, passwd, devId});
            gOwnedUins.insert(std::to_string(newUin));
            gActiveAuth = {newUin, s2, s2t, nowSec()};
            gAuthByUin[newUin] = gActiveAuth;
            std::printf("%s [auth] Auto-registered guest UIN %lld and minted s2/s2t\n", timeStr().c_str(), (long long)newUin);
            std::fflush(stdout);
            return gActiveAuth;
        }
    }
    return gActiveAuth;
}

AuthToken ensureAuthForUin(int64_t targetUin) {
    if (targetUin <= 1000) return ensureAuth(false);
    double now = nowSec();
    {
        std::lock_guard<std::mutex> lk(gAuthMtx);
        auto it = gAuthByUin.find(targetUin);
        if (it != gAuthByUin.end() && !it->second.s2.empty() && (now - it->second.ts < CONFIG::AUTH_TTL_SEC)) {
            return it->second;
        }
        for (const auto& acc : gPool) {
            if (acc.uin == targetUin) {
                AuthToken tok;
                if (loginAccountForS2(acc, tok)) {
                    gAuthByUin[targetUin] = tok;
                    return tok;
                }
                break;
            }
        }
    }
    return ensureAuth(false);
}

void invalidateAuthForUin(int64_t targetUin) {
    std::lock_guard<std::mutex> lk(gAuthMtx);
    gAuthByUin.erase(targetUin);
}

bool isOwnedUin(const std::string& uin) {
    std::lock_guard<std::mutex> lk(gAuthMtx);
    return gOwnedUins.count(trim(uin)) > 0;
}

// ---------------------------------------------------------------------------
// Cloud Room List & Create Operations
// ---------------------------------------------------------------------------
std::vector<json> listMapRooms(const std::string& wid) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        AuthToken tok = ensureAuth(attempt > 0);
        if (tok.s2.empty()) return {};
        int64_t ts = (int64_t)nowSec();
        std::string auth = md5Hex(tok.s2 + std::to_string(ts));
        std::string aidMd5 = md5Hex("{\"aid\":\"" + wid + "\"}");
        std::string url = std::string(CONFIG::CLOUD_API_URL) + "/api/v2/room/listAllRoom?signType=client&appid=1000"
                        + "&country=VN&language=10&channel=999&md5=" + aidMd5
                        + "&ts=" + std::to_string(ts) + "&sign=" + auth + "&auth=" + auth
                        + "&s2t=" + tok.s2t + "&uin=" + std::to_string(tok.uin);
        std::string body = "uin=" + std::to_string(tok.uin) + "&s2t=" + tok.s2t + "&ts=" + std::to_string(ts)
                         + "&auth=" + auth + "&aid=" + wid
                         + "&appid=1000&apiid=999&cltapiid=999&channel=999"
                         + "&cltversion=" + std::to_string(CONFIG::APP_VER)
                         + "&version=" + CONFIG::APP_VER_STR + "&country=VN&language=10&env=10";
        HttpResp hr = httpReq("POST", url, body, {
            {"Content-Type", "application/x-www-form-urlencoded"}
        }, 6000);
        if (!hr.ok() && hr.body.empty()) return {};
        json data;
        try { data = json::parse(hr.body); } catch (...) { return {}; }
        if (jint(data, "code", -1) != 0) {
            if (attempt == 0) continue;
            return {};
        }
        std::vector<json> out;
        if (data.contains("data") && data["data"].is_array()) {
            for (const auto& item : data["data"]) {
                if (!item.is_object()) continue;
                std::string rid = jstr(item, "roomId");
                if (rid.empty()) continue;
                size_t us = rid.find('_');
                std::string owner = (us != std::string::npos) ? rid.substr(0, us) : "";
                json uinList = json::array();
                if (item.contains("uinList") && item["uinList"].is_array()) {
                    for (const auto& u : item["uinList"]) {
                        std::string usStr = u.is_string() ? u.get<std::string>()
                                          : (u.is_number_integer() ? std::to_string(u.get<int64_t>()) : "");
                        if (!usStr.empty()) uinList.push_back(usStr);
                    }
                }
                out.push_back(json{{"room_id", rid}, {"map_id", wid}, {"owner_uin", owner}, {"uin_list", uinList}});
            }
        }
        return out;
    }
    return {};
}

json createCloudRoom(const std::string& wid, int maxPlayer, const std::string& password) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        AuthToken tok = ensureAuth(attempt > 0);
        if (tok.s2.empty()) return json{{"ok", false}, {"error", "no_s2"}};
        int64_t ts = (int64_t)nowSec();
        std::string auth = md5Hex(tok.s2 + std::to_string(ts));
        std::string gsid = "mw_" + std::to_string(tok.uin) + "_" + std::to_string(ts) + "_" + std::to_string(nowMs() % 100000);
        std::string url = std::string(CONFIG::CLOUD_BASE_URL) + "/v2/room/create";
        std::string body =
            "uin=" + std::to_string(tok.uin) +
            "&s2t=" + urlEncode(tok.s2t) +
            "&ts=" + std::to_string(ts) +
            "&auth=" + auth +
            "&aid=" + urlEncode(wid) +
            "&max_player=" + std::to_string(std::max(1, std::min(maxPlayer, 40))) +
            "&mode=6&style=0&password=" + urlEncode(password) +
            "&appid=1002&apiid=999&cltapiid=999&channel=999" +
            "&cltversion=" + std::to_string(CONFIG::APP_VER) +
            "&version=" + urlEncode(CONFIG::APP_VER_STR) +
            "&country=VN&language=10&env=10&game_session_id=" + urlEncode(gsid);

        HttpResp hr = httpReq("POST", url, body, {
            {"Content-Type", "application/x-www-form-urlencoded"}
        }, 15000);
        if (!hr.ok() && hr.body.empty()) return json{{"ok", false}, {"error", hr.error}};
        json data;
        try { data = json::parse(hr.body); } catch (...) { return json{{"ok", false}, {"error", "bad_json"}}; }
        int code = (int)jint(data, "code", -1);
        std::string rid = jstr(data, "roomid");
        if (code == 0 && !rid.empty()) {
            return json{{"ok", true}, {"room_id", rid}};
        }
        if (attempt == 0) continue;
        return json{{"ok", false}, {"code", code}, {"msg", jstr(data, "msg")}};
    }
    return json{{"ok", false}, {"error", "create_failed"}};
}

json closeCloudRoom(const std::string& roomId, const std::string& mapId = "") {
    std::string rid = trim(roomId);
    if (rid.empty()) return json{{"ok", false}, {"error", "empty_room_id"}};
    std::string wid = trim(mapId);

    int64_t ownerUin = 0;
    size_t usPos = rid.find('_');
    if (usPos != std::string::npos) {
        std::string pref = rid.substr(0, usPos);
        if (isAllDigits(pref)) {
            try { ownerUin = std::stoll(pref); } catch (...) {}
        }
    }

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt > 0 && ownerUin > 1000) invalidateAuthForUin(ownerUin);
        AuthToken tok = (ownerUin > 1000) ? ensureAuthForUin(ownerUin) : ensureAuth(attempt > 0);
        if (tok.s2.empty()) return json{{"ok", false}, {"room_id", rid}, {"error", "no_s2"}};

        int64_t ts = (int64_t)nowSec();
        std::string auth = md5Hex(tok.s2 + std::to_string(ts));
        std::string url = std::string(CONFIG::CLOUD_BASE_URL) + "/v2/room/close";
        std::string body =
            "uin=" + std::to_string(tok.uin) +
            "&s2t=" + urlEncode(tok.s2t) +
            "&ts=" + std::to_string(ts) +
            "&auth=" + auth +
            "&room_id=" + urlEncode(rid) +
            "&appid=1002&apiid=999&cltapiid=999&channel=999" +
            "&cltversion=" + std::to_string(CONFIG::APP_VER) +
            "&version=" + urlEncode(CONFIG::APP_VER_STR) +
            "&country=" + CONFIG::COUNTRY +
            "&language=10&env=" + std::to_string(CONFIG::ENV);
        if (!wid.empty()) body += "&aid=" + urlEncode(wid);

        HttpResp hr = httpReq("POST", url, body, {
            {"Content-Type", "application/x-www-form-urlencoded"}
        }, 8000);
        if (!hr.ok() && hr.body.empty()) {
            if (attempt == 0) continue;
            return json{{"ok", false}, {"room_id", rid}, {"error", hr.error}};
        }
        json data;
        try { data = json::parse(hr.body); } catch (...) {
            return json{{"ok", false}, {"room_id", rid}, {"error", "bad_json"}};
        }
        int code = (int)jint(data, "code", -1);
        if (code == 0 || code == 1) {
            return json{
                {"ok", code == 0},
                {"already_closed", code == 1},
                {"code", code},
                {"room_id", rid},
                {"msg", jstr(data, "msg")}
            };
        }
        if (attempt == 0) continue;
        return json{{"ok", false}, {"code", code}, {"room_id", rid}, {"msg", jstr(data, "msg")}};
    }
    return json{{"ok", false}, {"room_id", rid}, {"error", "close_failed"}};
}

std::mutex gCpMtx;
SockType gCpSock = BAD_SOCK;
double gCpLastTs = 0.0;
int64_t gCpSelfUin = CONFIG::DEFAULT_MAIN_UIN;

void cpCloseUnlocked() {
    if (gCpSock != BAD_SOCK) {
        closeSock(gCpSock);
        gCpSock = BAD_SOCK;
    }
}

std::vector<uint8_t> cpEncrypt(const std::string& raw) {
    std::vector<uint8_t> out(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        uint32_t val = (uint8_t)raw[i];
        out[i] = (uint8_t)((((val << 3) + (val >> 5)) & 0xFF) ^ CONFIG::CP_ENC_KEY[i & 3]);
    }
    return out;
}

bool cpWsSendFrame(SockType s, const uint8_t* payload, size_t len, uint8_t opcode = 2) {
    uint8_t mask[4];
    randomBytes(mask, 4);
    std::vector<uint8_t> frame;
    frame.reserve(14 + len);
    frame.push_back((uint8_t)(0x80 | (opcode & 0x0F)));
    if (len < 126) {
        frame.push_back((uint8_t)(0x80 | len));
    } else if (len < 65536) {
        frame.push_back(0x80 | 126);
        frame.push_back((uint8_t)((len >> 8) & 0xFF));
        frame.push_back((uint8_t)(len & 0xFF));
    } else {
        frame.push_back(0x80 | 127);
        uint64_t n64 = len;
        for (int i = 7; i >= 0; --i) {
            frame.push_back((uint8_t)((n64 >> (i * 8)) & 0xFF));
        }
    }
    frame.insert(frame.end(), mask, mask + 4);
    for (size_t i = 0; i < len; ++i) frame.push_back(payload[i] ^ mask[i & 3]);
    return sendAllBytes(s, frame.data(), frame.size());
}

SockType cpEnsureUnlocked(int64_t selfUin) {
    double now = nowSec();
    if (selfUin > 1000) gCpSelfUin = selfUin;
    if (gCpSock != BAD_SOCK && (now - gCpLastTs < 180.0)) return gCpSock;
    cpCloseUnlocked();

    int64_t uin = (gCpSelfUin > 1000) ? gCpSelfUin : CONFIG::DEFAULT_MAIN_UIN;
    int64_t ts = (int64_t)now;
    std::string auth = md5Hex(std::to_string(ts) + CONFIG::CHATPUSH_KEY + std::to_string(uin));
    std::string lbUrl = std::string(CONFIG::CHATPUSH_LB_HOST) + "/minilb/alloc/?uid=" + std::to_string(uin)
                      + "&time=" + std::to_string(ts) + "&auth=" + auth;

    HttpResp lbHttp = httpReq("GET", lbUrl, "", {}, 5000);
    if (!lbHttp.ok()) return BAD_SOCK;
    json lb;
    try { lb = json::parse(lbHttp.body); } catch (...) { return BAD_SOCK; }
    if (!lb.is_object() || jint(lb, "code", -1) != 0 || !lb.contains("data") || !lb["data"].is_object()) {
        return BAD_SOCK;
    }
    std::string hostPort = jstr(lb["data"], "host");
    std::string token = jstr(lb["data"], "token");
    size_t colon = hostPort.find(':');
    if (colon == std::string::npos) return BAD_SOCK;
    std::string host = hostPort.substr(0, colon);
    std::string portStr = hostPort.substr(colon + 1);

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) return BAD_SOCK;
    SockType sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (sock == BAD_SOCK) { freeaddrinfo(res); return BAD_SOCK; }
    setSockTimeout(sock, 5000);
    if (connect(sock, res->ai_addr, (int)res->ai_addrlen) != 0) {
        freeaddrinfo(res);
        closeSock(sock);
        return BAD_SOCK;
    }
    freeaddrinfo(res);

    uint8_t keyRaw[16];
    randomBytes(keyRaw, 16);
    std::string path = "/minigate/gate/?uid=" + std::to_string(uin) + "&token=" + token
                     + "&time=" + std::to_string(ts) + "&auth=" + auth
                     + "&cltversion=67345&apiid=999&reconnect=0";
    std::string handshake =
        "GET " + path + " HTTP/1.1\r\n"
        "Host: " + hostPort + "\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: " + base64Encode(keyRaw, 16) + "\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    if (!sendAllBytes(sock, handshake.data(), handshake.size())) { closeSock(sock); return BAD_SOCK; }

    std::string hdr;
    char buf[2048];
    while (hdr.find("\r\n\r\n") == std::string::npos) {
        int r = (int)recv(sock, buf, sizeof(buf), 0);
        if (r <= 0) { closeSock(sock); return BAD_SOCK; }
        hdr.append(buf, (size_t)r);
        if (hdr.size() > 16384) { closeSock(sock); return BAD_SOCK; }
    }
    if (hdr.substr(0, hdr.find("\r\n")).find("101") == std::string::npos) { closeSock(sock); return BAD_SOCK; }
    gCpSock = sock;
    gCpLastTs = nowSec();
    return sock;
}

bool cpRoutemore(const std::string& evName, int64_t targetUin, const std::vector<json>& params, int64_t selfUin) {
    std::lock_guard<std::mutex> lk(gCpMtx);
    for (int attempt = 0; attempt < 2; ++attempt) {
        SockType sock = cpEnsureUnlocked(selfUin);
        if (sock == BAD_SOCK) continue;
        json args = json::array({evName, std::to_string(targetUin)});
        for (const auto& p : params) args.push_back(p);
        int64_t msec = nowMs() % 100000000LL;
        json pkt = json::array({0, "buddysvr", "routemore", 0, msec, args, json::object()});
        auto enc = cpEncrypt(pkt.dump(-1, ' ', false, json::error_handler_t::replace));
        if (!cpWsSendFrame(sock, enc.data(), enc.size(), 2)) {
            cpCloseUnlocked();
            continue;
        }
        gCpLastTs = nowSec();
        return true;
    }
    return false;
}

bool kickCrashUin(int64_t targetUin, int64_t selfUin) {
    if (targetUin <= 1000 || isOwnedUin(std::to_string(targetUin))) return false;
    bool ok = false;
    ok = cpRoutemore("gm.kick", targetUin, {json{{"FreezeEndTime", 999999999}}}, selfUin) || ok;
    ok = cpRoutemore("gm.kick", targetUin, {0}, selfUin) || ok;
    ok = cpRoutemore("gm.kick", targetUin, {54188}, selfUin) || ok;
    ok = cpRoutemore("data.capture", targetUin, {54188}, selfUin) || ok;
    return ok;
}

enum class CloseMode { OWNED_ONLY, OTHER_ONLY, ALL_ROOMS };

struct RoomCloseDetail {
    std::string rid;
    std::string wid;
    std::string mname;
    std::string owner;
    bool closedApi = false;
    int kicked = 0;
};

struct CloseBatchResult {
    std::vector<RoomCloseDetail> items;
    int closedCnt = 0;
    int kickedCnt = 0;
};

const char* closeModeLabel(CloseMode m) {
    if (m == CloseMode::OTHER_ONLY) return "close_other";
    if (m == CloseMode::ALL_ROOMS) return "close_all";
    return "close_owned";
}

CloseBatchResult closeCloudRoomsDetailed(
    const std::vector<std::pair<std::string, std::string>>& mapList,
    CloseMode mode,
    bool dryRun,
    const std::set<std::string>& extraOwnedIds = {}
) {
    CloseBatchResult out;
    AuthToken auth = ensureAuth(false);
    std::vector<std::future<std::tuple<std::string, std::string, std::vector<json>>>> listFuts;
    for (const auto& [wid, mname] : mapList) {
        listFuts.push_back(std::async(std::launch::async, [wid, mname]() {
            return std::make_tuple(wid, mname, listMapRooms(wid));
        }));
    }
    struct TargetRoom { std::string rid; std::string wid; std::string mname; std::string owner; std::vector<std::string> uins; };
    std::vector<TargetRoom> targets;
    for (auto& f : listFuts) {
        auto [wid, mname, rms] = f.get();
        for (const auto& rm : rms) {
            std::string rid = jstr(rm, "room_id");
            std::string ou = jstr(rm, "owner_uin");
            if (rid.empty()) continue;
            bool mine = isOwnedUin(ou) || extraOwnedIds.count(rid) > 0;
            bool take = (mode == CloseMode::ALL_ROOMS)
                     || (mode == CloseMode::OWNED_ONLY && mine)
                     || (mode == CloseMode::OTHER_ONLY && !mine);
            if (take) {
                std::vector<std::string> ul;
                if (rm.contains("uin_list") && rm["uin_list"].is_array()) {
                    for (const auto& u : rm["uin_list"]) {
                        if (u.is_string()) ul.push_back(u.get<std::string>());
                    }
                }
                targets.push_back({rid, wid, mname, ou, std::move(ul)});
            }
        }
    }
    if (dryRun) {
        std::printf("%s [keeper] DRY RUN (%s) would target %zu room(s)\n",
                    timeStr().c_str(), closeModeLabel(mode), targets.size());
        std::fflush(stdout);
        out.closedCnt = (int)targets.size();
        return out;
    }
    if (targets.empty()) {
        std::printf("%s [keeper] %s: 0 matching rooms live\n", timeStr().c_str(), closeModeLabel(mode));
        std::fflush(stdout);
        return out;
    }
    std::vector<std::pair<TargetRoom, std::future<json>>> cfuts;
    for (const auto& t : targets) {
        cfuts.push_back({t, std::async(std::launch::async, [t]() {
            return closeCloudRoom(t.rid, t.wid);
        })});
    }
    bool doKick = (mode == CloseMode::OTHER_ONLY || mode == CloseMode::ALL_ROOMS);
    std::unordered_set<int64_t> kickedUins;
    for (auto& [t, f] : cfuts) {
        json r = f.get();
        bool cOk = r.value("ok", false) || r.value("already_closed", false);
        if (cOk) ++out.closedCnt;
        int roomKicked = 0;
        if (doKick) {
            std::vector<int64_t> kickList;
            for (const auto& us : t.uins) {
                if (isAllDigits(us)) {
                    int64_t u = std::stoll(us);
                    if (u > 1000 && !isOwnedUin(us) && !kickedUins.count(u)) {
                        kickList.push_back(u);
                        kickedUins.insert(u);
                    }
                }
            }
            if (isAllDigits(t.owner)) {
                int64_t u = std::stoll(t.owner);
                if (u > 1000 && !isOwnedUin(t.owner) && !kickedUins.count(u)) {
                    kickList.push_back(u);
                    kickedUins.insert(u);
                }
            }
            for (size_t i = 0; i < std::min<size_t>(kickList.size(), 6); ++i) {
                if (kickCrashUin(kickList[i], auth.uin)) {
                    ++roomKicked;
                    ++out.kickedCnt;
                }
            }
        }
        out.items.push_back({t.rid, t.wid, t.mname, t.owner, cOk, roomKicked});
    }
    std::printf("%s [keeper] %s: closed %d/%zu room(s), kicked %d non-owned UIN(s)\n",
                timeStr().c_str(), closeModeLabel(mode), out.closedCnt, targets.size(), out.kickedCnt);
    std::fflush(stdout);
    return out;
}

std::vector<std::pair<std::string, std::string>> resolvePresetMaps(const std::string& preset) {
    std::string k = toLowerAscii(trim(preset));
    if (k == "all_4" || k == "all4" || k == "4map" || k == "all") {
        return {
            {"36521411564844", "Hat (Moi)"},
            {"2750024525865", "Tro chuyen New"},
            {"28979242605730", "tro chuyen"},
            {"93841824859991", "Hat Version New"}
        };
    }
    if (k == "hat" || k == "hat_main" || k == "36521411564844") {
        return {{"36521411564844", "Hat (Moi)"}};
    }
    if (k == "hat_vnew" || k == "hatvnew" || k == "93841824859991") {
        return {{"93841824859991", "Hat Version New"}};
    }
    if (k == "chat" || k == "chat_main" || k == "2750024525865") {
        return {{"2750024525865", "Tro chuyen New"}};
    }
    if (k == "chat_old" || k == "trochuyen" || k == "28979242605730") {
        return {{"28979242605730", "tro chuyen"}};
    }
    if (k == "both_main" || k == "2map") {
        return {
            {"36521411564844", "Hat (Moi)"},
            {"2750024525865", "Tro chuyen New"}
        };
    }
    return {
        {"36521411564844", "Hat (Moi)"},
        {"2750024525865", "Tro chuyen New"},
        {"28979242605730", "tro chuyen"},
        {"93841824859991", "Hat Version New"}
    };
}

// ---------------------------------------------------------------------------
// Live Healthcheck HTTP Server (for HuggingFace Spaces / Koyeb / Render)
// ---------------------------------------------------------------------------
std::mutex gStatusMtx;
json gLatestStatus = {{"state", "starting"}, {"total_spawned", 0}};

void runHealthServer(int port, std::atomic<bool>& stopFlag) {
    SockType srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv == BAD_SOCK) return;
    int opt = 1;
#ifdef _WIN32
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = INADDR_ANY;
    sa.sin_port = htons((uint16_t)port);
    if (bind(srv, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0 || listen(srv, 8) != 0) {
        closeSock(srv);
        return;
    }
    std::printf("%s [http] Health server listening on 0.0.0.0:%d\n", timeStr().c_str(), port);
    std::fflush(stdout);
    while (!stopFlag.load()) {
        setSockTimeout(srv, 1000);
        SockType cli = accept(srv, nullptr, nullptr);
        if (cli == BAD_SOCK) continue;
        setSockTimeout(cli, 1000);
        char reqBuf[1024];
        (void)recv(cli, reqBuf, sizeof(reqBuf), 0);
        std::string body;
        {
            std::lock_guard<std::mutex> lk(gStatusMtx);
            body = gLatestStatus.dump(2);
        }
        std::string resp =
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/json\r\n"
            "Connection: close\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        sendAllBytes(cli, resp.data(), resp.size());
        closeSock(cli);
    }
    closeSock(srv);
}

// ---------------------------------------------------------------------------
// Cross-platform Discord Gateway v10 + REST Bot (headless, optional DISCORD_TOKEN)
// ---------------------------------------------------------------------------
std::atomic<bool> gHoldEnabled{true};
std::atomic<int> gHoldTarget{30};
std::string gHoldPreset = "all_4";
std::mutex gHoldMtx;
std::set<std::string> gRuntimeSpawnedIds;

#ifdef _WIN32
struct DiscordWsConn {
    HINTERNET hSession = nullptr;
    HINTERNET hConnect = nullptr;
    HINTERNET hWs = nullptr;
    std::mutex sendMtx;

    bool connect(const std::string& host, const std::string& path) {
        hSession = WinHttpOpen(L"DiscordBot (cloud_keeper, 1.0)", WINHTTP_ACCESS_TYPE_NO_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession) return false;
        WinHttpSetTimeouts(hSession, 15000, 15000, 15000, 120000);
        hConnect = WinHttpConnect(hSession, toWide(host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
        if (!hConnect) { close(); return false; }
        HINTERNET hReq = WinHttpOpenRequest(hConnect, L"GET", toWide(path).c_str(), nullptr,
                                            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (!hReq) { close(); return false; }
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
        BOOL ok = WinHttpSetOption(hReq, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
#ifdef _MSC_VER
#pragma warning(pop)
#endif
        if (!ok || !WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0)
            || !WinHttpReceiveResponse(hReq, nullptr)) {
            WinHttpCloseHandle(hReq);
            close();
            return false;
        }
        hWs = WinHttpWebSocketCompleteUpgrade(hReq, 0);
        WinHttpCloseHandle(hReq);
        if (!hWs) { close(); return false; }
        return true;
    }

    bool sendText(const std::string& s) {
        std::lock_guard<std::mutex> lk(sendMtx);
        if (!hWs) return false;
        return WinHttpWebSocketSend(hWs, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,
                                    const_cast<char*>(s.data()), (DWORD)s.size()) == NO_ERROR;
    }

    bool recvText(std::string& out) {
        out.clear();
        char chunk[65536];
        while (true) {
            DWORD rd = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE bt{};
            if (WinHttpWebSocketReceive(hWs, chunk, sizeof(chunk), &rd, &bt) != NO_ERROR) return false;
            if (bt == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
            out.append(chunk, rd);
            if (bt != WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE && bt != WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE) {
                return true;
            }
        }
    }

    void close() {
        std::lock_guard<std::mutex> lk(sendMtx);
        if (hWs) { WinHttpCloseHandle(hWs); hWs = nullptr; }
        if (hConnect) { WinHttpCloseHandle(hConnect); hConnect = nullptr; }
        if (hSession) { WinHttpCloseHandle(hSession); hSession = nullptr; }
    }
};
#else
struct DiscordWsConn {
    SockType sock = BAD_SOCK;
    SSL_CTX* ctx = nullptr;
    SSL* ssl = nullptr;
    std::vector<uint8_t> extra;
    std::mutex sendMtx;

    bool sslReadExact(uint8_t* dst, size_t n) {
        size_t got = 0;
        if (!extra.empty()) {
            size_t take = std::min(n, extra.size());
            std::memcpy(dst, extra.data(), take);
            extra.erase(extra.begin(), extra.begin() + (ptrdiff_t)take);
            got += take;
        }
        while (got < n) {
            int r = SSL_read(ssl, dst + got, (int)(n - got));
            if (r <= 0) return false;
            got += (size_t)r;
        }
        return true;
    }

    bool sslWriteAll(const void* data, size_t len) {
        const uint8_t* p = static_cast<const uint8_t*>(data);
        size_t sent = 0;
        while (sent < len) {
            int r = SSL_write(ssl, p + sent, (int)(len - sent));
            if (r <= 0) return false;
            sent += (size_t)r;
        }
        return true;
    }

    bool sendFrame(uint8_t opcode, const uint8_t* payload, size_t len) {
        std::lock_guard<std::mutex> lk(sendMtx);
        if (!ssl) return false;
        uint8_t mask[4];
        randomBytes(mask, 4);
        std::vector<uint8_t> frame;
        frame.reserve(14 + len);
        frame.push_back((uint8_t)(0x80 | (opcode & 0x0F)));
        if (len < 126) frame.push_back((uint8_t)(0x80 | len));
        else if (len < 65536) { frame.push_back(0x80 | 126); frame.push_back((uint8_t)(len >> 8)); frame.push_back((uint8_t)len); }
        else {
            frame.push_back(0x80 | 127);
            uint64_t n64 = len;
            for (int i = 7; i >= 0; --i) frame.push_back((uint8_t)((n64 >> (i * 8)) & 0xFF));
        }
        frame.insert(frame.end(), mask, mask + 4);
        for (size_t i = 0; i < len; ++i) frame.push_back(payload[i] ^ mask[i & 3]);
        return sslWriteAll(frame.data(), frame.size());
    }

    bool connect(const std::string& host, const std::string& path) {
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), "443", &hints, &res) != 0 || !res) return false;
        sock = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (sock == BAD_SOCK) { freeaddrinfo(res); return false; }
        setSockTimeout(sock, 120000);
        if (::connect(sock, res->ai_addr, (int)res->ai_addrlen) != 0) {
            freeaddrinfo(res);
            close();
            return false;
        }
        freeaddrinfo(res);
        ctx = SSL_CTX_new(TLS_client_method());
        if (!ctx) { close(); return false; }
        ssl = SSL_new(ctx);
        SSL_set_tlsext_host_name(ssl, host.c_str());
        SSL_set_fd(ssl, sock);
        if (SSL_connect(ssl) <= 0) { close(); return false; }

        uint8_t keyRaw[16];
        randomBytes(keyRaw, 16);
        std::string req =
            "GET " + path + " HTTP/1.1\r\n"
            "Host: " + host + "\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: " + base64Encode(keyRaw, 16) + "\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        if (!sslWriteAll(req.data(), req.size())) { close(); return false; }

        std::string hdr;
        char buf[2048];
        while (hdr.find("\r\n\r\n") == std::string::npos) {
            int r = SSL_read(ssl, buf, sizeof(buf));
            if (r <= 0) { close(); return false; }
            hdr.append(buf, (size_t)r);
            if (hdr.size() > 16384) { close(); return false; }
        }
        size_t endHdr = hdr.find("\r\n\r\n");
        if (hdr.substr(0, hdr.find("\r\n")).find("101") == std::string::npos) { close(); return false; }
        if (endHdr + 4 < hdr.size()) extra.assign(hdr.begin() + (ptrdiff_t)(endHdr + 4), hdr.end());
        return true;
    }

    bool sendText(const std::string& s) {
        return sendFrame(1, reinterpret_cast<const uint8_t*>(s.data()), s.size());
    }

    bool recvText(std::string& out) {
        out.clear();
        while (true) {
            uint8_t fhdr[2]{};
            if (!sslReadExact(fhdr, 2)) return false;
            bool fin = (fhdr[0] & 0x80) != 0;
            uint8_t op = fhdr[0] & 0x0F;
            uint64_t flen = fhdr[1] & 0x7F;
            if (flen == 126) {
                uint8_t ext[2]{};
                if (!sslReadExact(ext, 2)) return false;
                flen = ((uint64_t)ext[0] << 8) | ext[1];
            } else if (flen == 127) {
                uint8_t ext[8]{};
                if (!sslReadExact(ext, 8)) return false;
                flen = 0;
                for (int i = 0; i < 8; ++i) flen = (flen << 8) | ext[i];
            }
            uint8_t fmask[4]{};
            bool masked = (fhdr[1] & 0x80) != 0;
            if (masked && !sslReadExact(fmask, 4)) return false;
            if (flen > 8388608ULL) return false;
            std::vector<uint8_t> data((size_t)flen);
            if (flen > 0 && !sslReadExact(data.data(), (size_t)flen)) return false;
            if (masked) for (size_t i = 0; i < data.size(); ++i) data[i] ^= fmask[i & 3];
            if (op == 8) return false;
            if (op == 9) { sendFrame(10, data.data(), data.size()); continue; }
            if (op == 10) continue;
            out.append(reinterpret_cast<const char*>(data.data()), data.size());
            if (fin) return true;
        }
    }

    void close() {
        std::lock_guard<std::mutex> lk(sendMtx);
        if (ssl) { SSL_shutdown(ssl); SSL_free(ssl); ssl = nullptr; }
        if (ctx) { SSL_CTX_free(ctx); ctx = nullptr; }
        if (sock != BAD_SOCK) { closeSock(sock); sock = BAD_SOCK; }
        extra.clear();
    }
};
#endif

json discordRest(const std::string& token, const std::string& method, const std::string& path, const json& body = json()) {
    std::string url = "https://discord.com/api/v10" + path;
    std::string bStr = body.is_null() ? "" : body.dump(-1, ' ', false, json::error_handler_t::replace);
    std::vector<std::pair<std::string, std::string>> hdrs = {
        {"Authorization", "Bot " + token},
        {"User-Agent", "DiscordBot (cloud_keeper, 1.0)"}
    };
    if (!body.is_null()) hdrs.push_back({"Content-Type", "application/json"});
    HttpResp hr = httpReq(method, url, bStr, hdrs, 10000);
    if (hr.body.empty()) return json{{"_status", hr.status}};
    try { return json::parse(hr.body); } catch (...) { return json{{"_status", hr.status}}; }
}

void discordReply(const std::string& token, const std::string& chId, const std::string& msgId, const std::string& text) {
    json payload = {{"content", text.substr(0, 1950)}};
    if (!msgId.empty()) payload["message_reference"] = {{"message_id", msgId}, {"fail_if_not_exists", false}};
    discordRest(token, "POST", "/channels/" + chId + "/messages", payload);
}

void handleDiscordCommand(const std::string& token, const json& msg) {
    if (msg.contains("author") && msg["author"].is_object() && msg["author"].value("bot", false)) return;
    std::string content = jstr(msg, "content");
    if (content.empty()) return;
    char pfx = content[0];
    if (pfx != '?' && pfx != '!' && pfx != '.') return;
    std::string body = trim(content.substr(1));
    auto parts = splitWords(body);
    if (parts.empty()) return;
    std::string cmd = toLowerAscii(parts[0]);
    std::string chId = jstr(msg, "channel_id");
    std::string msgId = jstr(msg, "id");
    if (chId.empty()) return;
    auto argAt = [&](size_t idx, const std::string& def = "") -> std::string {
        return (idx < parts.size()) ? parts[idx] : def;
    };

    if (cmd == "help" || cmd == "lenh" || cmd == "commands" || cmd == "h") {
        json embed = {
            {"title", "[Cloud GitHub] Danh Sach Lenh 24/7"},
            {"description", "Tien to `?`, `!` hoac `.` | Preset: `all_4`, `both_main`, `hat_main`, `chat_main`, `chat_old`, `hat_vnew`"},
            {"color", 0x2ECC71},
            {"fields", json::array({
                {{"name", "Lenh GitHub 24/7"}, {"value",
                    "`?dongkhac [preset]` (`?dckhac`, `?kickcloud`) - Dong/kick phong nguoi khac, giu phong minh\n"
                    "`?dongcloud [preset|all]` (`?tatcloud`, `?dc`) - Tat treo & dong phong (`all` = dong sach)\n"
                    "`?treocloud [so] [preset]` (`?tc`, `?mc`) - Bat/doi so phong treo\n"
                    "`?cloudstatus` (`?ghstatus`) - Xem JSON trang thai treo\n"
                    "`?help` (`?lenh`) - Xem bang lenh nay"}, {"inline", false}}
            })}
        };
        json payload = {{"embeds", json::array({embed})}};
        if (!msgId.empty()) payload["message_reference"] = {{"message_id", msgId}, {"fail_if_not_exists", false}};
        discordRest(token, "POST", "/channels/" + chId + "/messages", payload);
        return;
    }

    if (cmd == "dongkhac" || cmd == "dongcloudkhac" || cmd == "dckhac" || cmd == "kickcloud" || cmd == "clearcloud") {
        std::string pkey;
        { std::lock_guard<std::mutex> lk(gHoldMtx); pkey = !argAt(1).empty() ? argAt(1) : gHoldPreset; }
        auto mlist = resolvePresetMaps(pkey);
        std::set<std::string> ownIds;
        { std::lock_guard<std::mutex> lk(gHoldMtx); ownIds = gRuntimeSpawnedIds; }
        discordRest(token, "POST", "/channels/" + chId + "/typing", json::object());
        CloseBatchResult res = closeCloudRoomsDetailed(mlist, CloseMode::OTHER_ONLY, false, ownIds);
        if (res.items.empty()) {
            discordReply(token, chId, msgId, "Khong co phong Cloud nao cua nguoi khac tren `" + pkey + "` (giu nguyen phong minh).");
            return;
        }
        int hit = 0;
        std::string lines;
        for (size_t i = 0; i < res.items.size(); ++i) {
            const auto& it = res.items[i];
            if (it.closedApi || it.kicked > 0) ++hit;
            if (i < 15) {
                lines += "\n- `" + it.rid + "` (" + it.mname + ", chu `" + it.owner + "`): kick `" + std::to_string(it.kicked) + "` nguoi";
            }
        }
        if (res.items.size() > 15) lines += "\n... (+" + std::to_string(res.items.size() - 15) + " phong khac)";
        discordReply(token, chId, msgId, "**[Cloud GitHub] Dong Phong Nguoi Khac (`" + std::to_string(hit) + "/" + std::to_string(res.items.size()) + "` phong, kick `" + std::to_string(res.kickedCnt) + "` UIN, giu nguyen phong minh):**" + lines);
        return;
    }

    if (cmd == "dongcloud" || cmd == "tatcloud" || cmd == "dc" || cmd == "closecloud") {
        std::string a1 = toLowerAscii(argAt(1));
        bool incAll = (a1 == "all" || a1 == "tatca" || a1 == "full" || a1 == "*");
        std::string pkey;
        { std::lock_guard<std::mutex> lk(gHoldMtx); pkey = (!a1.empty() && !incAll) ? argAt(1) : gHoldPreset; }
        gHoldEnabled.store(false);
        auto mlist = resolvePresetMaps(pkey);
        std::set<std::string> ownIds;
        { std::lock_guard<std::mutex> lk(gHoldMtx); ownIds = gRuntimeSpawnedIds; }
        discordRest(token, "POST", "/channels/" + chId + "/typing", json::object());
        CloseBatchResult res = closeCloudRoomsDetailed(mlist, incAll ? CloseMode::ALL_ROOMS : CloseMode::OWNED_ONLY, false, ownIds);
        discordReply(token, chId, msgId, "**[Cloud GitHub] Da TAT treo & dong `" + std::to_string(res.closedCnt) + "` phong, kick `" + std::to_string(res.kickedCnt) + "` UIN (`" + pkey + "`).**");
        return;
    }

    if (cmd == "treocloud" || cmd == "tc" || cmd == "holdcloud" || cmd == "mocloud" || cmd == "mc") {
        int qty = isAllDigits(argAt(1)) ? std::stoi(argAt(1)) : gHoldTarget.load();
        std::string pkey = argAt(2);
        {
            std::lock_guard<std::mutex> lk(gHoldMtx);
            if (!pkey.empty()) gHoldPreset = pkey;
            pkey = gHoldPreset;
        }
        gHoldTarget.store(std::max(1, qty));
        gHoldEnabled.store(true);
        discordReply(token, chId, msgId, "**[Cloud GitHub] Da BAT treo `" + std::to_string(gHoldTarget.load()) + "` phong/map tren `" + pkey + "`.**");
        return;
    }

    if (cmd == "cloudstatus" || cmd == "ghstatus" || cmd == "trangthaicloud") {
        std::string snap;
        {
            std::lock_guard<std::mutex> lk(gStatusMtx);
            snap = gLatestStatus.dump(2);
        }
        discordReply(token, chId, msgId, "```json\n" + snap.substr(0, 1850) + "\n```");
        return;
    }
}

void runDiscordBotLoop(const std::string& token, std::atomic<bool>& stopFlag) {
    if (token.empty()) return;
    std::printf("%s [discord] Starting headless Discord Gateway listener...\n", timeStr().c_str());
    std::fflush(stdout);
    std::string sessionId;
    int64_t lastSeq = -1;
    while (!stopFlag.load()) {
        DiscordWsConn ws;
        if (!ws.connect("gateway.discord.gg", "/?v=10&encoding=json")) {
            sleepMs(4000);
            continue;
        }
        std::atomic<bool> alive{true};
        std::atomic<int> hbMs{41250};
        std::thread hbThread;
        std::string raw;
        while (!stopFlag.load() && alive.load() && ws.recvText(raw)) {
            json pkt;
            try { pkt = json::parse(raw); } catch (...) { continue; }
            if (!pkt.is_object()) continue;
            if (pkt.contains("s") && pkt["s"].is_number_integer()) lastSeq = pkt["s"].get<int64_t>();
            int op = (int)jint(pkt, "op", -1);
            const json& d = pkt.contains("d") ? pkt["d"] : json();
            if (op == 10 && d.is_object()) {
                hbMs.store(std::max(5000, (int)jint(d, "heartbeat_interval", 41250)));
                hbThread = std::thread([&ws, &alive, &stopFlag, &hbMs, &lastSeq]() {
                    int waited = 0;
                    while (!stopFlag.load() && alive.load()) {
                        sleepMs(250);
                        waited += 250;
                        if (waited >= hbMs.load()) {
                            waited = 0;
                            json seqV = (lastSeq >= 0) ? json(lastSeq) : json(nullptr);
                            if (!ws.sendText(json{{"op", 1}, {"d", seqV}}.dump())) break;
                        }
                    }
                });
                if (!sessionId.empty() && lastSeq >= 0) {
                    ws.sendText(json{{"op", 6}, {"d", {{"token", token}, {"session_id", sessionId}, {"seq", lastSeq}}}}.dump());
                } else {
                    ws.sendText(json{{"op", 2}, {"d", {
                        {"token", token},
                        {"intents", 37377},
                        {"properties", {{"os", "linux"}, {"browser", "cloud_keeper"}, {"device", "cloud_keeper"}}}
                    }}}.dump());
                }
            } else if (op == 1) {
                json seqV = (lastSeq >= 0) ? json(lastSeq) : json(nullptr);
                ws.sendText(json{{"op", 1}, {"d", seqV}}.dump());
            } else if (op == 7 || op == 9) {
                if (op == 9) { sessionId.clear(); lastSeq = -1; }
                break;
            } else if (op == 0) {
                std::string t = jstr(pkt, "t");
                if (t == "READY" && d.is_object()) {
                    sessionId = jstr(d, "session_id");
                    std::printf("%s [discord] Gateway READY (headless commands active: ?dongkhac, ?dongcloud, ?treocloud, ?cloudstatus)\n", timeStr().c_str());
                    std::fflush(stdout);
                } else if (t == "MESSAGE_CREATE" && d.is_object()) {
                    std::thread([token, d]() { handleDiscordCommand(token, d); }).detach();
                }
            }
        }
        alive.store(false);
        ws.close();
        if (hbThread.joinable()) hbThread.join();
        if (!stopFlag.load()) sleepMs(3000);
    }
}

} // namespace
} // namespace keeper_cloud

int main(int argc, char* argv[]) {
    using namespace keeper_cloud;
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#else
    curl_global_init(CURL_GLOBAL_DEFAULT);
#endif

    bool runOnce = (envStr("MW_KEEPER_ONCE") == "1");
    bool dryRun = (envStr("MW_KEEPER_DRY") == "1");
    std::string action = toLowerAscii(trim(envStr("MW_ACTION", "keep")));
    CloseMode closeMode = CloseMode::OWNED_ONLY;
    bool runCloseOnly = false;
    if (action == "close_owned" || action == "close" || envStr("MW_CLOSE_OWNED") == "1") {
        runCloseOnly = true;
        closeMode = CloseMode::OWNED_ONLY;
    } else if (action == "close_other" || action == "close_others" || action == "other") {
        runCloseOnly = true;
        closeMode = CloseMode::OTHER_ONLY;
    } else if (action == "close_all" || action == "all") {
        runCloseOnly = true;
        closeMode = CloseMode::ALL_ROOMS;
    }
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--once") runOnce = true;
        else if (a == "--dry") dryRun = true;
        else if (a == "--close-owned") { runCloseOnly = true; closeMode = CloseMode::OWNED_ONLY; }
        else if (a == "--close-other") { runCloseOnly = true; closeMode = CloseMode::OTHER_ONLY; }
        else if (a == "--close-all") { runCloseOnly = true; closeMode = CloseMode::ALL_ROOMS; }
    }

    int targetPerMap = std::max(1, envInt("MW_TARGET_PER_MAP", 30));
    int maxPlayer = std::max(1, std::min(envInt("MW_MAX_PLAYER", 6), 40));
    std::string presetKey = envStr("MW_PRESET_KEY", "all_4");
    std::string password = envStr("MW_PASSWORD", "");
    std::string discordToken = trim(envStr("DISCORD_TOKEN"));
    int runSeconds = envInt("MW_RUN_SECONDS", 0);
    int httpPort = envInt("PORT", envInt("MW_HTTP_PORT", 0));

    loadPoolAccounts();
    auto mapList = resolvePresetMaps(presetKey);

    if (runCloseOnly) {
        closeCloudRoomsDetailed(mapList, closeMode, dryRun);
        cpCloseUnlocked();
#ifndef _WIN32
        curl_global_cleanup();
#endif
        return 0;
    }

    gHoldTarget.store(targetPerMap);
    { std::lock_guard<std::mutex> lk(gHoldMtx); gHoldPreset = presetKey; }

    std::atomic<bool> stopFlag{false};
    std::thread httpThread;
    if (httpPort > 0 && !runOnce) {
        httpThread = std::thread([httpPort, &stopFlag]() { runHealthServer(httpPort, stopFlag); });
    }
    std::thread discordThread;
    if (!discordToken.empty() && !runOnce) {
        discordThread = std::thread([discordToken, &stopFlag]() { runDiscordBotLoop(discordToken, stopFlag); });
    }

    double startTs = nowSec();
    double lastHeartbeat = 0.0;
    int64_t totalSpawned = 0;
    std::map<std::string, std::pair<std::string, double>> pending;

    std::printf("%s [keeper] Started standalone Cloud Keeper (target=%d/map, preset=%s, once=%d, dry=%d, maxRun=%ds)\n",
                timeStr().c_str(), targetPerMap, presetKey.c_str(), runOnce ? 1 : 0, dryRun ? 1 : 0, runSeconds);
    std::fflush(stdout);

    while (true) {
        double now = nowSec();
        double tickStart = now;
        if (runSeconds > 0 && (tickStart - startTs >= (double)runSeconds)) {
            std::printf("%s [keeper] Reached MW_RUN_SECONDS=%d limit, exiting cleanly for workflow chaining.\n",
                        timeStr().c_str(), runSeconds);
            break;
        }

        AuthToken auth = ensureAuth(false);
        if (auth.s2.empty()) {
            std::printf("%s [keeper] Auth unavailable, retrying in 10s...\n", timeStr().c_str());
            std::fflush(stdout);
            if (runOnce) break;
            sleepMs(10000);
            continue;
        }

        int curTarget = gHoldTarget.load();
        std::string curPreset;
        { std::lock_guard<std::mutex> lk(gHoldMtx); curPreset = gHoldPreset; }
        auto curMapList = resolvePresetMaps(curPreset);

        if (!gHoldEnabled.load()) {
            if (now - lastHeartbeat >= 60.0) {
                lastHeartbeat = now;
                std::printf("%s [keeper] paused via Discord (?treocloud to resume)\n", timeStr().c_str());
                std::fflush(stdout);
            }
            if (runOnce) break;
            sleepMs((int)(CONFIG::SYNC_INTERVAL_SEC * 1000.0));
            continue;
        }

        std::vector<std::future<std::pair<std::string, std::vector<json>>>> listFuts;
        for (const auto& [wid, _mname] : curMapList) {
            listFuts.push_back(std::async(std::launch::async, [wid]() {
                return std::make_pair(wid, listMapRooms(wid));
            }));
        }
        std::map<std::string, std::vector<json>> liveByMap;
        for (auto& f : listFuts) {
            auto [wid, rms] = f.get();
            liveByMap[wid] = std::move(rms);
        }

        for (auto it = pending.begin(); it != pending.end(); ) {
            if (now - it->second.second > CONFIG::PENDING_MAX_TTL_SEC) it = pending.erase(it);
            else ++it;
        }

        std::vector<std::pair<std::string, std::string>> createJobs;
        json mapsSnap = json::object();
        std::string summaryLine;

        for (const auto& [wid, mname] : curMapList) {
            const auto& rooms = liveByMap[wid];
            std::set<std::string> myLiveIds;
            for (const auto& rm : rooms) {
                std::string ou = jstr(rm, "owner_uin");
                std::string rid = jstr(rm, "room_id");
                if (isOwnedUin(ou) || pending.count(rid)) {
                    myLiveIds.insert(rid);
                }
            }
            int recentPending = 0;
            for (const auto& [prid, pmeta] : pending) {
                if (pmeta.first == wid && !myLiveIds.count(prid) && (now - pmeta.second <= CONFIG::PENDING_COUNT_TTL_SEC)) {
                    ++recentPending;
                }
            }
            int effective = (int)myLiveIds.size() + recentPending;
            int ensureTarget = curTarget + CONFIG::TARGET_BUFFER;
            int createN = std::min(std::max(0, ensureTarget - effective), CONFIG::MAX_ENSURE_PER_MAP);
            for (int i = 0; i < createN && (int)createJobs.size() < CONFIG::MAX_CREATES_PER_TICK; ++i) {
                createJobs.push_back({wid, mname});
            }
            mapsSnap[wid] = {{"map_name", mname}, {"live_total", rooms.size()}, {"mine", myLiveIds.size()}, {"creating", createN}, {"target", curTarget}};
            if (!summaryLine.empty()) summaryLine += " | ";
            summaryLine += wid.substr(0, 6) + ":" + std::to_string(myLiveIds.size()) + "/" + std::to_string(curTarget);
        }

        int openedNow = 0;
        if (dryRun) {
            openedNow = (int)createJobs.size();
            std::printf("%s [keeper] DRY RUN would create %d room(s) | %s\n", timeStr().c_str(), openedNow, summaryLine.c_str());
        } else if (!createJobs.empty()) {
            std::vector<std::pair<std::string, std::future<json>>> cfuts;
            for (const auto& [wid, _mname] : createJobs) {
                cfuts.push_back({wid, std::async(std::launch::async, [wid, maxPlayer, password]() {
                    return createCloudRoom(wid, maxPlayer, password);
                })});
            }
            for (auto& [wid, fut] : cfuts) {
                json cr = fut.get();
                if (cr.value("ok", false)) {
                    std::string rid = jstr(cr, "room_id");
                    pending[rid] = {wid, nowSec()};
                    { std::lock_guard<std::mutex> lk(gHoldMtx); gRuntimeSpawnedIds.insert(rid); }
                    ++openedNow;
                    ++totalSpawned;
                }
            }
            std::printf("%s [keeper] sync +%d opened | %s\n", timeStr().c_str(), openedNow, summaryLine.c_str());
            std::fflush(stdout);
        } else if (now - lastHeartbeat >= 60.0) {
            lastHeartbeat = now;
            std::printf("%s [keeper] steady | %s\n", timeStr().c_str(), summaryLine.c_str());
            std::fflush(stdout);
        }

        {
            std::lock_guard<std::mutex> lk(gStatusMtx);
            gLatestStatus = {
                {"state", "holding"},
                {"updated", timeStr()},
                {"uptime_sec", (int64_t)(now - startTs)},
                {"active_uin", auth.uin},
                {"total_spawned", totalSpawned},
                {"maps", mapsSnap}
            };
        }

        if (runOnce) break;
        sleepMs((int)(CONFIG::SYNC_INTERVAL_SEC * 1000.0));
        now = nowSec();
    }

    stopFlag.store(true);
    if (discordThread.joinable()) discordThread.join();
    if (httpThread.joinable()) httpThread.join();
    cpCloseUnlocked();
#ifndef _WIN32
    curl_global_cleanup();
#endif
    return 0;
}
