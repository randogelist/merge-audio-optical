#ifndef QFT512_VIEWS_H
#define QFT512_VIEWS_H

typedef enum {
    VIEW_QFT = 0,
    VIEW_MF08,
    VIEW_GR,
    VIEW_PH07,
    VIEW_HALLEY,
    VIEW_BERRY,
    VIEW_COUNT
} View;

/* Stable identifiers for the command line, event log and performance summary. */
static inline const char *view_label(int view)
{
    static const char *const names[VIEW_COUNT] = {"qft", "mf08", "gr", "ph07", "halley", "berry"};
    return (unsigned)view < VIEW_COUNT ? names[view] : "unknown";
}

#endif
