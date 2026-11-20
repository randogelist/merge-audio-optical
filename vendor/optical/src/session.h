#ifndef CCD6_SESSION_H
#define CCD6_SESSION_H
#include <stdint.h>
#include "trial.h"

typedef struct Ccd6Session Ccd6Session;
Ccd6Session *session_open(unsigned capacity_side);
int session_run(Ccd6Session *session,unsigned side,unsigned speed,const char *csv,
                int benchmark,uint64_t limit,Ccd6Trial *out);
void session_progress(Ccd6Session *session,unsigned side,unsigned trial,unsigned best,
                      unsigned visited,unsigned domain,int exact);
void session_close(Ccd6Session *session);
#endif
