#ifndef XY400_BIDIR_SELFTEST_H
#define XY400_BIDIR_SELFTEST_H

#include "codec.h"

/* Returns nonzero if every forward and reverse check succeeds. */
int bi_selftest(const BiCodec *codec);

#endif
