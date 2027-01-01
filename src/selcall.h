// SPDX-License-Identifier: LGPL-2.1-or-later
//
// HF selcall to CCIR 493-4, as Codan and Barrett radios use it: 4 and 6 digit
// calls and beacon calls, made and read. No radio and no window in here.
//
// 100 baud FSK in USB, 0 = 1700 Hz and 1 = 1870 Hz. A symbol is 7 bits, the
// lowest first, then how many of them are 0, the highest bit first. Every
// symbol after the phasing goes out twice, the copy five symbols later.
//
// 4 digits: http://hflink.com/selcall/selcall_4_digit_ccir_493_4_hflink_a.jpg
// 6 digits: http://hflink.com/selcall/UN_OPEN_6_DIGIT_SELCALL_TYPE_CCIR_493_4.pdf
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SELCALL_TX_RATE 44100
#define SELCALL_RX_RATE 11025
#define SELCALL_TONE_0 1700
#define SELCALL_TONE_1 1870
#define SELCALL_TONE_HZ ((SELCALL_TONE_0 + SELCALL_TONE_1) / 2)

#define SELCALL_ID_LEN 7        /* 6 digits and the end */
#define SELCALL_MAX_SYMBOLS 34  /* a 6 digit call with its phasing */

typedef enum {
    SELCALL_CALL,       /* rings the station */
    SELCALL_BEACON,     /* channel test: the station's radio answers with tones */
    SELCALL_OTHER,      /* received only: a telcall, page, hangup... not read any further */
} selcall_kind_t;

typedef struct {
    selcall_kind_t kind;
    char           to[SELCALL_ID_LEN];
    char           from[SELCALL_ID_LEN];
    float          quality;     /* 0 to 1 */
    int            off_hz;      /* about how far the tones are above where they belong */
} selcall_t;

/* 4 or 6 for an ID of that many digits, else 0 */
int selcall_id_digits(const char *id);

typedef enum {
    SELCALL_NOT_MINE,
    SELCALL_MINE,
    SELCALL_GROUP,      /* my ID with its last one, two or three digits 0: sub-group, group or all call */
} selcall_match_t;

selcall_match_t selcall_match(const char *to, const char *my_id);

/* The symbols in the order they are sent. How many, 0 when an ID is wrong,
 * the two differ in length, or kind can't be sent */
size_t selcall_encode(const selcall_t *call, uint8_t symbols[SELCALL_MAX_SYMBOLS]);

typedef struct {
    uint8_t  symbols[SELCALL_MAX_SYMBOLS];
    size_t   count;
    unsigned dots;      /* bits of 0101 first: for the other radio to stop its scan on */
    size_t   sample;
    double   phase;
} selcall_tx_t;

/* False as selcall_encode */
bool selcall_tx_start(selcall_tx_t *tx, const selcall_t *call, unsigned preamble_s);
float selcall_tx_seconds(const selcall_tx_t *tx);
/* A tx_fill_fn_t (tx_player.h), at SELCALL_TX_RATE */
size_t selcall_tx_fill(int16_t *audio, size_t n, void *ctx);

/* The receiver tries eight bit clocks on five tunings at once. Their readings
 * of a call vote on what it says: in noise a single one can have a wrong ID.
 * Start with it zeroed, and zero it after a break. */
#define SELCALL_RX_CLOCKS 8
#define SELCALL_RX_TUNINGS 5
#define SELCALL_RX_READINGS 8
#define SELCALL_RX_STEPS (SELCALL_MAX_SYMBOLS * 10 * SELCALL_RX_CLOCKS)

typedef struct {
    struct {
        float re, im;                       /* oscillator */
        float i, q;                         /* this step */
        float si[SELCALL_RX_CLOCKS], sq[SELCALL_RX_CLOCKS];
    } tone[SELCALL_RX_TUNINGS][2];
    float     soft[SELCALL_RX_TUNINGS][SELCALL_RX_STEPS];    /* > 0: a 1 */
    unsigned  acc, step;
    struct {
        selcall_t call;
        int       votes;
    } read[SELCALL_RX_READINGS];
    int       wait;     /* steps until the votes are counted, 0 none */
} selcall_rx_t;

typedef void (*selcall_heard_fn)(const selcall_t *call, void *ctx);
void selcall_rx_audio(selcall_rx_t *rx, const float *audio, size_t n, selcall_heard_fn heard, void *ctx);
