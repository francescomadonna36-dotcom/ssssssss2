#ifndef RR_DIAG_H
#define RR_DIAG_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>

int rr_data_directory(wchar_t* out, size_t count);

/* One diagnostic file per run under %LOCALAPPDATA%\undetected.core. No license keys,
 * HWIDs, memory contents or player names are written to this file. */
void rr_diag_begin(const char* version);
void rr_diag(const char* format, ...);

#ifdef __cplusplus
}
#endif
#endif
