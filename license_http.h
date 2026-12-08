#pragma once

#include <windows.h>
#include <string>

/* Sends one JSON POST to the configured HTTPS license service. */
bool license_http_post(const std::string& request, std::string& response, DWORD& status);
