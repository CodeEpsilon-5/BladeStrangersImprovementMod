#include "download.h"

#include <windows.h>

#include <winhttp.h>

#include <algorithm>
#include <array>

#include "import.h"
#include "log.h"

namespace bsr {
namespace {

constexpr int kStepMs = 10000;       // at most, for each step of the connection
constexpr ULONGLONG kAllMs = 30000;  // then it stops between two parts of the file

// Windows' own winhttp.dll by its full path, so that a file with this name in the game's folder is never loaded. Other
// mods use that name. It is loaded here and not with winmm.dll, because the game must start without it too.
auto SystemWinHttp() -> HMODULE {
    constexpr auto kFileName = std::to_array(L"\\winhttp.dll");
    std::array<wchar_t, MAX_PATH + kFileName.size()> path = {};
    const UINT length = GetSystemDirectoryW(path.data(), MAX_PATH);
    if (length == 0 || length >= MAX_PATH) { return nullptr; }
    lstrcatW(path.data(), kFileName.data());
    return LoadLibraryExW(path.data(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);  // what it needs comes from there too
}

struct WinHttp {
    decltype(&WinHttpOpen) open;
    decltype(&WinHttpSetTimeouts) set_timeouts;
    decltype(&WinHttpSetOption) set_option;
    decltype(&WinHttpConnect) connect;
    decltype(&WinHttpOpenRequest) open_request;
    decltype(&WinHttpSendRequest) send;
    decltype(&WinHttpReceiveResponse) receive;
    decltype(&WinHttpQueryHeaders) query_headers;
    decltype(&WinHttpQueryDataAvailable) wait_for_data;
    decltype(&WinHttpReadData) read;
    decltype(&WinHttpCloseHandle) close;

    explicit WinHttp(HMODULE dll)
        : open(ImportedFunction<decltype(open)>(dll, "WinHttpOpen")),
          set_timeouts(ImportedFunction<decltype(set_timeouts)>(dll, "WinHttpSetTimeouts")),
          set_option(ImportedFunction<decltype(set_option)>(dll, "WinHttpSetOption")),
          connect(ImportedFunction<decltype(connect)>(dll, "WinHttpConnect")),
          open_request(ImportedFunction<decltype(open_request)>(dll, "WinHttpOpenRequest")),
          send(ImportedFunction<decltype(send)>(dll, "WinHttpSendRequest")),
          receive(ImportedFunction<decltype(receive)>(dll, "WinHttpReceiveResponse")),
          query_headers(ImportedFunction<decltype(query_headers)>(dll, "WinHttpQueryHeaders")),
          wait_for_data(ImportedFunction<decltype(wait_for_data)>(dll, "WinHttpQueryDataAvailable")),
          read(ImportedFunction<decltype(read)>(dll, "WinHttpReadData")),
          close(ImportedFunction<decltype(close)>(dll, "WinHttpCloseHandle")) {}

    [[nodiscard]] auto Complete() const -> bool {
        return open != nullptr && set_timeouts != nullptr && set_option != nullptr && connect != nullptr &&
               open_request != nullptr && send != nullptr && receive != nullptr && query_headers != nullptr &&
               wait_for_data != nullptr && read != nullptr && close != nullptr;
    }
};

class Handle {
public:
    Handle(const WinHttp& http, HINTERNET handle) : http_(http), handle_(handle) {}
    ~Handle() {
        if (handle_ != nullptr) { http_.close(handle_); }
    }
    Handle(const Handle&) = delete;
    Handle(Handle&&) = delete;
    auto operator=(const Handle&) -> Handle& = delete;
    auto operator=(Handle&&) -> Handle& = delete;
    [[nodiscard]] auto Get() const -> HINTERNET { return handle_; }

private:
    const WinHttp& http_;
    HINTERNET handle_;
};

auto Failed(const char* step) -> std::nullopt_t {
    Log("download: %s failed (error %lu)", step, GetLastError());
    return std::nullopt;
}

auto SetNumber(const WinHttp& http, const Handle& handle, DWORD option, DWORD value) -> bool {
    return http.set_option(handle.Get(), option, &value, sizeof(value)) != 0;
}

auto ReadAll(const WinHttp& http, const Handle& request, size_t most_bytes) -> std::optional<std::string> {
    constexpr size_t kPartBytes = 1024;
    const ULONGLONG start = GetTickCount64();
    std::string text;
    std::array<char, kPartBytes> part = {};
    for (;;) {
        // Asked first, because a read for more than what has arrived would wait until the whole part is there.
        DWORD length = 0;
        if (http.wait_for_data(request.Get(), &length) == 0) { return Failed("waiting for data"); }
        if (length == 0) { return text; }
        length = std::min<DWORD>(length, part.size());
        if (http.read(request.Get(), part.data(), length, &length) == 0) { return Failed("reading"); }
        if (length == 0) { return text; }
        if (length > part.size() || text.size() + length > most_bytes) {
            Log("download: the file is too big");
            return std::nullopt;
        }
        text.append(part.data(), length);
        if (GetTickCount64() - start > kAllMs) {
            Log("download: too slow");
            return std::nullopt;
        }
    }
}

}  // namespace

auto Download(const WebAddress& address, size_t most_bytes) -> std::optional<std::string> {
    constexpr DWORD kMostRedirects = 5;
    constexpr DWORD kMostHeaderBytes = 65536;
    HMODULE dll = SystemWinHttp();
    if (dll == nullptr) { return Failed("loading winhttp.dll"); }
    const WinHttp http(dll);
    if (!http.Complete()) { return Failed("finding the functions of winhttp.dll"); }

    // With the proxy that is set for WinHTTP, if there is one. It doesn't look for one in the network, because whoever
    // answers that could send a script to run.
    const Handle session(http, http.open(L"BSIM", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0));
    if (session.Get() == nullptr) { return Failed("starting"); }
    // Windows 7 and 8 would use older versions, which GitHub refuses.
    if (!SetNumber(http, session, WINHTTP_OPTION_SECURE_PROTOCOLS, WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2) ||
        http.set_timeouts(session.Get(), kStepMs, kStepMs, kStepMs, kStepMs) == 0) {
        return Failed("setting up");
    }
    const Handle connection(http, http.connect(session.Get(), address.host, address.port, 0));
    if (connection.Get() == nullptr) { return Failed("connecting"); }
    // WINHTTP_FLAG_SECURE also makes WinHTTP refuse a certificate that is wrong in any way.
    const Handle request(http, http.open_request(connection.Get(), L"GET", address.path, nullptr, WINHTTP_NO_REFERER,
                                                 WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (request.Get() == nullptr) { return Failed("making the request"); }
    if (!SetNumber(http, request, WINHTTP_OPTION_REDIRECT_POLICY, WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP) ||
        !SetNumber(http, request, WINHTTP_OPTION_DISABLE_FEATURE, WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION)) {
        return Failed("setting up the request");
    }
    // Wine doesn't know these two. They only make the standard limits of Windows smaller.
    SetNumber(http, request, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, kMostRedirects);
    SetNumber(http, request, WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE, kMostHeaderBytes);

    if (http.send(request.Get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) == 0) {
        return Failed("sending");
    }
    if (http.receive(request.Get(), nullptr) == 0) { return Failed("receiving"); }
    DWORD status = 0;
    DWORD status_size = sizeof(status);
    if (http.query_headers(request.Get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                           &status, &status_size, WINHTTP_NO_HEADER_INDEX) == 0) {
        return Failed("reading the status");
    }
    if (status != HTTP_STATUS_OK) {
        Log("download: the server answered with status %lu", status);
        return std::nullopt;
    }
    return ReadAll(http, request, most_bytes);
}

}  // namespace bsr
