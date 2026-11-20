#ifndef QFT512_CCD6_PATHS_H
#define QFT512_CCD6_PATHS_H
#include <stdio.h>
#include <wchar.h>
wchar_t *ccd6_wide(const char *text);
FILE *ccd6_fopen_utf8(const char *path,const wchar_t *mode);
FILE *ccd6_append_utf8(const char *path);
#endif
