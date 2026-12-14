#ifndef SCANNER_H
#define SCANNER_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
uint32_t freq_hz;
} scanner_hit_t;

typedef struct {
bool running;
uint32_t start_hz;
uint32_t stop_hz;
uint32_t current_freq;
} scanner_t;

static inline void scanner_init(scanner_t *s) {
if (!s) return;
s->running = false;
s->start_hz = 0;
s->stop_hz = 0;
s->current_freq = 0;
}

static inline void scanner_start(scanner_t *s, uint32_t start_hz, uint32_t stop_hz) {
if (!s) return;
s->start_hz = start_hz;
s->stop_hz = stop_hz;
s->current_freq = start_hz;
s->running = true;
}

static inline void scanner_stop(scanner_t *s) {
if (!s) return;
s->running = false;
}

static inline void scanner_tick(scanner_t *s) {
if (!s || !s->running) return;
s->current_freq += 25000;
if (s->current_freq > s->stop_hz) {
    s->current_freq = s->start_hz;
}
}

static inline const scanner_hit_t *scanner_get_hits(const scanner_t *s, int *n_hits) {
(void)s;
if (n_hits) *n_hits = 0;
return 0;
}

#endif /* SCANNER_H */
