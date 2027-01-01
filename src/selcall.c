// SPDX-License-Identifier: LGPL-2.1-or-later
//
// HF selcall, CCIR 493-4 (selcall.h)

#include "selcall.h"

#include <math.h>
#include <string.h>

#define TAU (2.0 * M_PI)

/* Format specifiers. The UN's 6 digit sheets draw 126 for a call, but their
 * worked example has 120: both are read, 126 is sent. */
#define FMT_CALL_4 120
#define FMT_CALL_6 126
#define FMT_BEACON_4 123
#define FMT_BEACON_6 125
#define ROUTINE 100
#define END 117
#define PHASE_DX 125

#define PHASING 12      /* symbols: 125 and the countdown 109..104 in turn */
#define COPY 5          /* the second copy comes so many symbols later */
#define DX(j) (PHASING + 2 * (j))

static int phasing(int p) {
    return p % 2 ? 109 - p / 2 : PHASE_DX;
}

int selcall_id_digits(const char *id) {
    size_t n = strspn(id, "0123456789");
    return !id[n] && (n == 4 || n == 6) ? (int)n : 0;
}

selcall_match_t selcall_match(const char *to, const char *my_id) {
    int digits = selcall_id_digits(my_id), same = 0;

    if (!digits || selcall_id_digits(to) != digits) return SELCALL_NOT_MINE;
    if (!strcmp(to, my_id)) return SELCALL_MINE;
    while (to[same] == my_id[same]) same++;
    return same >= digits - 3 && strspn(to + same, "0") == (size_t)(digits - same) ? SELCALL_GROUP : SELCALL_NOT_MINE;
}

/* ---- Sending ---- */

static unsigned symbol_bits(unsigned v) {       /* bit 0 is sent first */
    unsigned zeros = 7 - (unsigned)__builtin_popcount(v & 127);
    return (v & 127) | (zeros >> 2 & 1) << 7 | (zeros >> 1 & 1) << 8 | (zeros & 1) << 9;
}

size_t selcall_encode(const selcall_t *call, uint8_t symbols[SELCALL_MAX_SYMBOLS]) {
    int     digits = selcall_id_digits(call->to), n = digits / 2, chars = 0;
    uint8_t body[8];

    if (!digits || selcall_id_digits(call->from) != digits) return 0;
    if (call->kind == SELCALL_CALL) body[chars++] = n == 2 ? FMT_CALL_4 : FMT_CALL_6;
    else if (call->kind == SELCALL_BEACON) body[chars++] = n == 2 ? FMT_BEACON_4 : FMT_BEACON_6;
    else return 0;
    for (int i = 0; i < n; i++) body[chars++] = (uint8_t)((call->to[2 * i] - '0') * 10 + call->to[2 * i + 1] - '0');
    body[chars++] = ROUTINE;
    for (int i = 0; i < n; i++) body[chars++] = (uint8_t)((call->from[2 * i] - '0') * 10 + call->from[2 * i + 1] - '0');

    /* The places no character or copy has: the specifier twice more at the
     * start, the end of the call at its end */
    size_t count = (size_t)(DX(chars) + COPY + 1);
    for (int p = 0; p < PHASING; p++) symbols[p] = (uint8_t)phasing(p);
    symbols[PHASING + 1] = symbols[PHASING + 3] = body[0];
    for (size_t p = (size_t)DX(chars); p < count; p++) symbols[p] = END;
    for (int j = 0; j < chars; j++) symbols[DX(j)] = symbols[DX(j) + COPY] = body[j];
    return count;
}

#define TX_BIT (SELCALL_TX_RATE / 100)
#define EDGE (SELCALL_TX_RATE / 200)    /* 5 ms at the start and the end: no key clicks */
_Static_assert(SELCALL_TX_RATE % 100 == 0, "a whole number of samples to a bit");

bool selcall_tx_start(selcall_tx_t *tx, const selcall_t *call, unsigned preamble_s) {
    memset(tx, 0, sizeof(*tx));
    tx->count = selcall_encode(call, tx->symbols);
    tx->dots  = preamble_s * 100;
    return tx->count > 0;
}

static size_t tx_samples(const selcall_tx_t *tx) {
    return (tx->dots + tx->count * 10) * TX_BIT;
}

float selcall_tx_seconds(const selcall_tx_t *tx) {
    return (float)tx_samples(tx) / SELCALL_TX_RATE;
}

size_t selcall_tx_fill(int16_t *audio, size_t n, void *ctx) {
    selcall_tx_t *tx    = ctx;
    size_t        total = tx_samples(tx), out = 0;

    for (; out < n && tx->sample < total; out++, tx->sample++) {
        size_t bit  = tx->sample / TX_BIT, left = total - 1 - tx->sample;
        size_t edge = tx->sample < left ? tx->sample : left;
        bool   one  = bit & 1;
        float  gain = edge < EDGE ? 0.5f - 0.5f * cosf((float)M_PI * edge / EDGE) : 1.0f;

        if (bit >= tx->dots) {
            bit -= tx->dots;
            one  = symbol_bits(tx->symbols[bit / 10]) >> bit % 10 & 1;
        }
        audio[out] = (int16_t)(30000.0f * gain * sin(tx->phase));
        tx->phase += TAU * (one ? SELCALL_TONE_1 : SELCALL_TONE_0) / SELCALL_TX_RATE;
        if (tx->phase >= TAU) tx->phase -= TAU;
    }
    return out;
}

/* ---- Receiving ---- */

#define TUNING_HZ 35    /* between two tunings: -70 to 70 Hz */
#define MIN_PHASING 3   /* phasing symbols that must be right, of 12 */

/* A call is read backwards from its last bit, so a step needs no state: it is
 * the end of a call or it is not. b: how many bits ago */
static float soft(const selcall_rx_t *rx, int tuning, int b) {
    unsigned at = rx->step + SELCALL_RX_STEPS - 1 - (unsigned)b * SELCALL_RX_CLOCKS;
    return rx->soft[tuning][at % SELCALL_RX_STEPS];
}

static int symbol(const float bits[10]) {
    unsigned v = 0;
    for (int i = 0; i < 10; i++) v |= (unsigned)(bits[i] > 0) << i;
    return symbol_bits(v) == v ? (int)(v & 127) : -1;
}

/* Symbol p of a call of count symbols that ends now */
static int symbol_at(const selcall_rx_t *rx, int tuning, int count, int p, float bits[10]) {
    for (int i = 0; i < 10; i++) bits[i] = soft(rx, tuning, 10 * (count - p) - 1 - i);
    return symbol(bits);
}

/* Character j from its two copies: added up, where fading took one of them the
 * other counts for more. Else the copy that is right. */
static int character(const selcall_rx_t *rx, int tuning, int count, int j) {
    float dx[10], copy[10], sum[10];
    int   a = symbol_at(rx, tuning, count, DX(j), dx);
    int   b = symbol_at(rx, tuning, count, DX(j) + COPY, copy);

    for (int i = 0; i < 10; i++) sum[i] = dx[i] + copy[i];
    int v = symbol(sum);
    return v >= 0 ? v : a >= 0 ? a : b;
}

static bool read_id(const selcall_rx_t *rx, int tuning, int count, int j, int n, char *id) {
    for (int i = 0; i < n; i++) {
        int v = character(rx, tuning, count, j + i);
        if (v < 0 || v > 99) return false;
        *id++ = (char)('0' + v / 10);
        *id++ = (char)('0' + v % 10);
    }
    *id = 0;
    return true;
}

/* A call with IDs of n symbols that ended with this step */
static bool read_call(const selcall_rx_t *rx, int tuning, int n, selcall_t *call) {
    int   count = DX(2 * n + 2) + COPY + 1, right = 0, countdown = 0;
    float bits[10];

    for (int p = 0; p < PHASING; p++) {
        if (symbol_at(rx, tuning, count, p, bits) != phasing(p)) continue;
        right++;
        countdown += p % 2;     /* 125s alone don't say where in the phasing they are */
    }
    if (right < MIN_PHASING || !countdown) return false;
    if (character(rx, tuning, count, n + 1) != ROUTINE) return false;

    switch (character(rx, tuning, count, 0)) {
        case FMT_CALL_4:
        case FMT_CALL_6:   call->kind = SELCALL_CALL; break;
        case FMT_BEACON_4:
        case FMT_BEACON_6: call->kind = SELCALL_BEACON; break;
        default:           return false;
    }
    if (!read_id(rx, tuning, count, 1, n, call->to) || !read_id(rx, tuning, count, n + 2, n, call->from)) return false;

    /* What a telcall, a page and the like carry comes here, where a call ends */
    int end = character(rx, tuning, count, 2 * n + 2);
    if (end < ROUTINE) return false;
    if (end != END) call->kind = SELCALL_OTHER;

    /* A clean signal has all its bits about equally strong */
    float mean = 0, spread = 0;
    for (int b = 0; b < count * 10; b++) mean += fabsf(soft(rx, tuning, b));
    mean /= (float)(count * 10);
    for (int b = 0; b < count * 10; b++) spread += fabsf(fabsf(soft(rx, tuning, b)) - mean);
    spread /= (float)(count * 10);
    call->quality = mean > 0 ? fmaxf(0, 1 - spread / mean) : 0;
    call->off_hz  = (tuning - SELCALL_RX_TUNINGS / 2) * TUNING_HZ;
    return true;
}

static void oscillators(selcall_rx_t *rx) {
    for (int t = 0; t < SELCALL_RX_TUNINGS; t++)
        for (int k = 0; k < 2; k++) rx->tone[t][k].re = 1;
}

static void vote(selcall_rx_t *rx, const selcall_t *call) {
    int r = 0;

    if (!rx->wait) {
        memset(rx->read, 0, sizeof(rx->read));
        rx->wait = 2 * SELCALL_RX_CLOCKS;
    }
    for (; r < SELCALL_RX_READINGS && rx->read[r].votes; r++) {
        const selcall_t *was = &rx->read[r].call;
        if (was->kind == call->kind && !strcmp(was->to, call->to) && !strcmp(was->from, call->from)) break;
    }
    if (r == SELCALL_RX_READINGS) return;
    if (!rx->read[r].votes++ || call->quality > rx->read[r].call.quality) rx->read[r].call = *call;
}

/* Three readings alike and at least half of them all. At an SNR of -7 dB a
 * call in twelve came out wrong without this (tools/selcall) */
static void count_votes(selcall_rx_t *rx, selcall_heard_fn heard, void *ctx) {
    int all = 0, best = 0;

    for (int r = 0; r < SELCALL_RX_READINGS; r++) {
        all += rx->read[r].votes;
        if (rx->read[r].votes > rx->read[best].votes) best = r;
    }
    if (rx->read[best].votes >= 3 && 2 * rx->read[best].votes >= all) heard(&rx->read[best].call, ctx);
}

/* One step: an eighth of a bit has come in */
static void step(selcall_rx_t *rx, selcall_heard_fn heard, void *ctx) {
    unsigned clock = rx->step % SELCALL_RX_CLOCKS;

    for (int t = 0; t < SELCALL_RX_TUNINGS; t++) {
        float level[2];

        for (int k = 0; k < 2; k++) {
            float i = 0, q = 0;
            __typeof__(rx->tone[t][k]) *tone = &rx->tone[t][k];

            tone->si[clock] = tone->i;
            tone->sq[clock] = tone->q;
            tone->i = tone->q = 0;
            for (int s = 0; s < SELCALL_RX_CLOCKS; s++) {
                i += tone->si[s];
                q += tone->sq[s];
            }
            level[k] = hypotf(i, q);
            /* The rotation below drifts off the unit circle */
            float r = 1 / hypotf(tone->re, tone->im);
            tone->re *= r;
            tone->im *= r;
        }
        rx->soft[t][rx->step % SELCALL_RX_STEPS] = level[1] - level[0];
    }
    rx->step++;
    if (rx->step == 2 * SELCALL_RX_STEPS) rx->step = SELCALL_RX_STEPS;

    for (int t = 0; t < SELCALL_RX_TUNINGS; t++) {
        for (int n = 2; n <= 3; n++) {
            selcall_t call;
            if (!read_call(rx, t, n, &call)) continue;
            vote(rx, &call);
        }
    }
    if (rx->wait && !--rx->wait) count_votes(rx, heard, ctx);
}

void selcall_rx_audio(selcall_rx_t *rx, const float *audio, size_t n, selcall_heard_fn heard, void *ctx) {
    float turn[SELCALL_RX_TUNINGS][2][2];

    for (int t = 0; t < SELCALL_RX_TUNINGS; t++) {
        for (int k = 0; k < 2; k++) {
            double w = TAU * ((k ? SELCALL_TONE_1 : SELCALL_TONE_0) + (t - SELCALL_RX_TUNINGS / 2) * TUNING_HZ) /
                       SELCALL_RX_RATE;
            turn[t][k][0] = (float)cos(w);
            turn[t][k][1] = (float)sin(w);
        }
    }
    if (rx->tone[0][0].re == 0 && rx->tone[0][0].im == 0) oscillators(rx);

    for (size_t j = 0; j < n; j++) {
        for (int t = 0; t < SELCALL_RX_TUNINGS; t++) {
            for (int k = 0; k < 2; k++) {
                __typeof__(rx->tone[t][k]) *tone = &rx->tone[t][k];
                float re = tone->re, im = tone->im;

                tone->i += audio[j] * re;
                tone->q += audio[j] * im;
                tone->re = re * turn[t][k][0] - im * turn[t][k][1];
                tone->im = re * turn[t][k][1] + im * turn[t][k][0];
            }
        }
        /* 110.25 samples to a bit, eight steps to a bit */
        rx->acc += 100 * SELCALL_RX_CLOCKS;
        if (rx->acc >= SELCALL_RX_RATE) {
            rx->acc -= SELCALL_RX_RATE;
            step(rx, heard, ctx);
        }
    }
}
