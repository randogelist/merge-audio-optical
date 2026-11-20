#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <errno.h>
#include <share.h>
#include <stdlib.h>
#include "paths.h"

wchar_t *ccd6_wide(const char *text)
{
    int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,NULL,0);
    if (!count) {errno=EINVAL;return NULL;}
    wchar_t *wide=malloc((size_t)count*sizeof(*wide));
    if (wide && !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text,-1,wide,count)) {
        free(wide);errno=EINVAL;return NULL;
    }
    return wide;
}

FILE *ccd6_fopen_utf8(const char *path,const wchar_t *mode)
{
    wchar_t *wide=ccd6_wide(path);
    if (!wide) return NULL;
    FILE *result=_wfopen(wide,mode);
    free(wide);
    return result;
}

FILE *ccd6_append_utf8(const char *path)
{
    wchar_t *wide=ccd6_wide(path);
    if (!wide) return NULL;
    FILE *result=_wfsopen(wide,L"a+b",_SH_DENYWR);
    free(wide);
    return result;
}

int ccd6_entry(int argc,char **argv);

int wmain(int argc,wchar_t **wide)
{
    char **argv=calloc((size_t)argc+1,sizeof(*argv));
    if (!argv) return 1;
    int result=1;
    for (int i=0;i<argc;++i) {
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide[i],-1,NULL,0,NULL,NULL);
        if (!n || !(argv[i]=malloc((size_t)n)) ||
            !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide[i],-1,argv[i],n,NULL,NULL))
            goto done;
    }
    result=ccd6_entry(argc,argv);
done:
    for (int i=0;i<argc;++i) free(argv[i]);
    free(argv);
    return result;
}
