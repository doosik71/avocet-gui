#include "include/feature_probe.h"

static int64_t (*registered_callback)(void *, int64_t);
static void *registered_context;

int avocet_gui_probe_answer(void) {
    return 42;
}

int probe_sum(const int *values, int length) {
    int total = 0;
    for (int index = 0; index < length; ++index) {
        total += values[index];
    }
    return total;
}

void probe_increment(int *values, int length) {
    for (int index = 0; index < length; ++index) {
        values[index] += index + 1;
    }
}

struct ProbePoint probe_point(int x, int y) {
    struct ProbePoint point = {x, y};
    return point;
}

struct ProbePoint probe_translate(struct ProbePoint point, int dx, int dy) {
    return probe_point(point.x + dx, point.y + dy);
}

int64_t probe_register(int64_t (*callback)(void *, int64_t), void *context, int64_t marker) {
    registered_callback = callback;
    registered_context = context;
    return marker;
}

int64_t probe_dispatch(int64_t value) {
    return registered_callback ? registered_callback(registered_context, value) : -1;
}

void probe_unregister(void) {
    registered_callback = 0;
    registered_context = 0;
}
