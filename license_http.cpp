#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <string>
#include "license_http.h"

#pragma comment(lib, "winhttp.lib")

bool license_http_post(const std::string& request, std::string& response, DWORD& status) {
    response.clear();
    status = 0;
    if (request.empty() || request.size() > 16384) return false;

    HINTERNET session = WinHttpOpen(L"Hexa Studios Launcher/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    HINTERNET connection = WinHttpConnect(session, L"www.nxtweak.com",
        INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!connection) { WinHttpCloseHandle(session); return false; }
    HINTERNET operation = WinHttpOpenRequest(connection, L"POST",
        L"/hexa-api/index.php", nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!operation) {
        WinHttpCloseHandle(connection);
        WinHttpCloseHandle(session);
        return false;
    }
    DWORD no_redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(operation, WINHTTP_OPTION_REDIRECT_POLICY,
                     &no_redirect, sizeof(no_redirect));
    static const wchar_t headers[] =
        L"Content-Type: application/json\r\nAccept: application/json\r\n";
    bool ok = WinHttpSendRequest(operation, headers, (DWORD)-1,
        (void*)request.data(), (DWORD)request.size(), (DWORD)request.size(), 0) != FALSE;
    if (ok) ok = WinHttpReceiveResponse(operation, nullptr) != FALSE;
    if (ok) {
        DWORD length = sizeof(status);
        ok = WinHttpQueryHeaders(operation,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &length,
            WINHTTP_NO_HEADER_INDEX) != FALSE;
    }
    while (ok) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(operation, &available)) { ok = false; break; }
        if (!available) break;
        if (response.size() + available > 65536) { ok = false; break; }
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(operation, &chunk[0], available, &read)) { ok = false; break; }
        chunk.resize(read);
        response += chunk;
        if (read == 0) break;
    }
    WinHttpCloseHandle(operation);
    WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return ok;
}
