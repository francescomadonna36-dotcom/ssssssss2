#pragma once

#include <string>

/* A random installation token protected for this Windows user by DPAPI. */
bool license_device_token(const wchar_t* path, std::string& token_hex);
