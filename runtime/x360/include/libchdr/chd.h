/* Xbox 360 stand-in for libchdr: CHD images are not supported on the console (convert the disc
 * to .iso on the PC); rt_io.c then reports the error and the launcher-made .iso is used. */
#pragma once
typedef struct chd_file chd_file;
typedef int chd_error;
enum { CHDERR_NONE = 0, CHDERR_UNSUPPORTED = 1 };
#define CHD_OPEN_READ 1
typedef struct { unsigned int hunkbytes; unsigned long long logicalbytes; } chd_header;
static inline chd_error chd_open(const char *p, int m, chd_file *parent, chd_file **out) { (void)p; (void)m; (void)parent; *out = 0; return CHDERR_UNSUPPORTED; }
static inline const char *chd_error_string(chd_error e) { (void)e; return "CHD is not supported on the Xbox 360, use an .iso"; }
static inline const chd_header *chd_get_header(chd_file *f) { (void)f; return 0; }
static inline chd_error chd_read(chd_file *f, unsigned int hunk, void *buf) { (void)f; (void)hunk; (void)buf; return CHDERR_UNSUPPORTED; }
