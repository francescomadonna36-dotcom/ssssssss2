#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <bcrypt.h>
#include <cstdio>
#include <string>
#include <vector>
#include "license_device.h"

#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

static std::string to_hex(const unsigned char* bytes, size_t count) {
    static const char digits[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(count * 2);
    for (size_t i = 0; i < count; ++i) {
        result += digits[bytes[i] >> 4];
        result += digits[bytes[i] & 15];
    }
    return result;
}

bool license_device_token(const wchar_t* path, std::string& token_hex) {
    token_hex.clear();
    if (!path || !*path) return false;
    const DWORD attributes = GetFileAttributesW(path);
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        FILE* file = _wfopen(path, L"rb");
        if (!file) return false;
        bool ok = _fseeki64(file, 0, SEEK_END) == 0;
        __int64 size = ok ? _ftelli64(file) : -1;
        if (size < 1 || size > 8192 || _fseeki64(file, 0, SEEK_SET) != 0) ok = false;
        std::vector<unsigned char> bytes(ok ? (size_t)size : 0);
        if (ok) ok = fread(bytes.data(), 1, bytes.size(), file) == bytes.size();
        fclose(file);
        if (!ok) return false;
        DATA_BLOB input = {(DWORD)bytes.size(), bytes.data()};
        DATA_BLOB output = {};
        if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                                CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
        if (output.cbData == 32) token_hex = to_hex(output.pbData, 32);
        SecureZeroMemory(output.pbData, output.cbData);
        LocalFree(output.pbData);
        return token_hex.size() == 64;
    }
    if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;

    unsigned char raw[32] = {};
    if (BCryptGenRandom(nullptr, raw, sizeof(raw),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return false;
    DATA_BLOB input = {sizeof(raw), raw};
    DATA_BLOB output = {};
    if (!CryptProtectData(&input, L"Hexa license device", nullptr, nullptr,
                          nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        SecureZeroMemory(raw, sizeof(raw));
        return false;
    }
    wchar_t temporary[MAX_PATH + 32] = {};
    bool ok = swprintf_s(temporary, _countof(temporary), L"%ls.%lu.tmp",
                          path, GetCurrentProcessId()) > 0;
    HANDLE file = ok ? CreateFileW(temporary, GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr)
                     : INVALID_HANDLE_VALUE;
    if (file == INVALID_HANDLE_VALUE) ok = false;
    DWORD written = 0;
    if (ok) ok = WriteFile(file, output.pbData, output.cbData, &written, nullptr) &&
                 written == output.cbData && FlushFileBuffers(file);
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (ok) ok = MoveFileExW(temporary, path,
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!ok && temporary[0]) DeleteFileW(temporary);
    if (ok) token_hex = to_hex(raw, sizeof(raw));
    SecureZeroMemory(raw, sizeof(raw));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return ok;
}
