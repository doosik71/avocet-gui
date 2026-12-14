#ifndef AVOCET_GUI_FEATURE_PROBE_H
#define AVOCET_GUI_FEATURE_PROBE_H

#include <stdint.h>

struct ProbePoint {
    int x;
    int y;
};

int avocet_gui_probe_answer(void);
int probe_sum(const int *values, int length);
void probe_increment(int *values, int length);
struct ProbePoint probe_point(int x, int y);
struct ProbePoint probe_translate(struct ProbePoint point, int dx, int dy);
int64_t probe_register(int64_t (*callback)(void *, int64_t), void *context, int64_t marker);
int64_t probe_dispatch(int64_t value);
void probe_unregister(void);

#endif
