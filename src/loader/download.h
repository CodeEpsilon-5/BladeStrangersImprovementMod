#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace bsr {

struct WebAddress {
    const wchar_t* host;
    uint16_t port;
    const wchar_t* path;
};

// Downloads a small file into memory, always over HTTPS with a valid certificate, also after a redirect. Nothing if it
// fails, or if the file has more than `most_bytes`; the log says why. Sends no cookies, no passwords and nothing about
// the player. It waits for the network, so never call it on a thread of the game.
auto Download(const WebAddress& address, size_t most_bytes) -> std::optional<std::string>;

}  // namespace bsr
