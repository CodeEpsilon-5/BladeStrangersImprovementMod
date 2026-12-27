// Downloads one file with the mod's own code. Used by download_test.sh.
// Usage: download_test.exe <host> <port> <path> <most bytes> [certificate to trust, as DER]. Prints the file, and fails if
// there is none.
#include "download.h"

#include <windows.h>

#include <fcntl.h>
#include <io.h>
#include <wincrypt.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

namespace bsr {
void Log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}
}  // namespace bsr

static auto Wide(const char* text) -> std::wstring { return {text, text + strlen(text)}; }

// In here and not with regedit, because Wine takes unknown certificates out again whenever a program starts.
static auto Trust(const char* path) -> bool {
    std::ifstream file(path, std::ios::binary);
    const std::string der((std::istreambuf_iterator<char>(file)), {});
    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_LOCAL_MACHINE, L"Root");
    const bool added = CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING, reinterpret_cast<const BYTE*>(der.data()),
                                                        DWORD(der.size()), CERT_STORE_ADD_REPLACE_EXISTING, nullptr) != 0;
    return CertCloseStore(store, 0) != 0 && added;
}

int main(int argc, char** argv) {
    if (argc != 5 && argc != 6) return 2;
    if (argc == 6 && !Trust(argv[5])) {
        fputs("could not trust the certificate\n", stderr);
        return 2;
    }
    const std::wstring host = Wide(argv[1]), path = Wide(argv[3]);
    const auto file = bsr::Download({host.c_str(), uint16_t(atoi(argv[2])), path.c_str()}, size_t(atoi(argv[4])));
    if (!file) return 1;
    _setmode(_fileno(stdout), _O_BINARY);
    fwrite(file->data(), 1, file->size(), stdout);
    return 0;
}
