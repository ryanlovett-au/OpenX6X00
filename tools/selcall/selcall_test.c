// SPDX-License-Identifier: LGPL-2.1-or-later
#include "selcall.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Published calls ---- */

/* HFLink, selcall_4_digit_ccir_493_4_hflink_a.jpg: 1234 calls 5678 */
static const uint8_t hflink_4[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104, 120, 120, 56,
                                   120, 78,  120, 100, 56,  12,  78,  34,  100, 117, 12,  117, 34,  117, 117};
/* The UN sheet on HFLink, a) Selcall and g) Beacon Call, with A = 12 34 56 and I = 65 43 21 */
static const uint8_t un_call[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104,
                                  126, 126, 12,  126, 34,  126, 56,  12,  100, 34,  65,  56,
                                  43,  100, 21,  65,  117, 43,  117, 21,  117, 117};
static const uint8_t un_beacon[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104,
                                    125, 125, 12,  125, 34,  125, 56,  12,  100, 34,  65,  56,
                                    43,  100, 21,  65,  117, 43,  117, 21,  117, 117};
/* Its worked example, an emergency call with a position from 123456, after the phasing */
static const uint8_t un_example[] = {
    125,  109,  125,  108,  125,  107,  125,  106,  125,  105,  125,  104,  0x78, 0x78, 0x00, 0x78, 0x00, 0x78, 0x00,
    0x00, 0x64, 0x00, 0x0c, 0x00, 0x22, 0x64, 0x38, 0x0c, 0x7a, 0x22, 0x02, 0x38, 0x03, 0x7a, 0x14, 0x02, 0x39, 0x03,
    0x0e, 0x14, 0x0b, 0x39, 0x36, 0x0e, 0x50, 0x0b, 0x24, 0x36, 0x6b, 0x50, 0x75, 0x24, 0x75, 0x6b, 0x75, 0x75};
/* HFLink's table of the characters, selcall_ccir_493_character_bit_code_table_hflink_a.jpg */
static const struct {
    int         symbol;
    const char *bits;
} table[] = {{0, "BBBBBBBYYY"},   {1, "YBBBBBBYYB"},   {12, "BBYYBBBYBY"},  {56, "BBBYYYBYBB"},
             {99, "YYBBBYYBYY"},  {100, "BBYBBYYYBB"}, {117, "YBYBYYYBYB"}, {120, "BBBYYYYBYY"},
             {123, "YYBYYYYBBY"}, {125, "YBYYYYYBBY"}, {126, "BYYYYYYBBY"}, {127, "YYYYYYYBBB"}};

static selcall_t make(selcall_kind_t kind, const char *to, const char *from) {
    selcall_t c = {.kind = kind};
    snprintf(c.to, sizeof(c.to), "%s", to);
    snprintf(c.from, sizeof(c.from), "%s", from);
    return c;
}

static void frame(selcall_kind_t kind, const char *to, const char *from, const uint8_t *want, size_t n) {
    uint8_t   got[SELCALL_MAX_SYMBOLS];
    selcall_t c = make(kind, to, from);
    assert(selcall_encode(&c, got) == n && !memcmp(got, want, n));
}

static void published(void) {
    uint8_t beacon[sizeof(hflink_4)], s[SELCALL_MAX_SYMBOLS];

    frame(SELCALL_CALL, "5678", "1234", hflink_4, sizeof(hflink_4));
    memcpy(beacon, hflink_4, sizeof(beacon));
    for (size_t i = 0; i < sizeof(beacon); i++)
        if (beacon[i] == 120) beacon[i] = 123;
    frame(SELCALL_BEACON, "5678", "1234", beacon, sizeof(beacon));
    frame(SELCALL_CALL, "123456", "654321", un_call, sizeof(un_call));
    frame(SELCALL_BEACON, "123456", "654321", un_beacon, sizeof(un_beacon));

    static const char *const wrong[][2] = {{"123", "1234"}, {"1234", "123456"}, {"12a4", "1234"}, {"", "1234"}};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(*wrong); i++) {
        selcall_t c = make(SELCALL_CALL, wrong[i][0], wrong[i][1]);
        assert(!selcall_encode(&c, s));
    }
    selcall_t other = make(SELCALL_OTHER, "1234", "5678");
    assert(!selcall_encode(&other, s));
    puts("Published 4 and 6 digit frames OK");
}

static void matches(void) {
    assert(selcall_match("1234", "1234") == SELCALL_MINE);
    assert(selcall_match("1230", "1234") == SELCALL_GROUP);
    assert(selcall_match("1200", "1234") == SELCALL_GROUP);
    assert(selcall_match("1000", "1234") == SELCALL_GROUP);
    assert(selcall_match("0000", "1234") == SELCALL_NOT_MINE);
    assert(selcall_match("2000", "1234") == SELCALL_NOT_MINE);
    assert(selcall_match("1204", "1234") == SELCALL_NOT_MINE);
    assert(selcall_match("123000", "123456") == SELCALL_GROUP);
    assert(selcall_match("120000", "123456") == SELCALL_NOT_MINE);
    assert(selcall_match("1234", "123456") == SELCALL_NOT_MINE);
    assert(selcall_match("", "") == SELCALL_NOT_MINE);
    puts("Own, group and all call IDs OK");
}

/* ---- On the air: a modulator of the test's own ---- */

static uint32_t seed = 1;
static double uniform(void) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 8) / 16777216.0;
}
static double gauss(void) {
    return sqrt(-2 * log(1 - uniform())) * cos(2 * M_PI * uniform());
}

typedef struct {
    double off_hz, noise, lead_s;   /* noise: rms, the signal's peak is 0.3 */
    int    fade_from, fade_to;      /* symbols lost */
    int    preamble;                /* bits */
} air_t;

static selcall_t got;
static int       calls;
static void heard(const selcall_t *c, void *ctx) {
    (void)ctx;
    got = *c;
    calls++;
}

static int bit_of(int v, int i) {
    int zeros = 0;
    if (i < 7) return v >> i & 1;
    for (int b = 0; b < 7; b++) zeros += !(v >> b & 1);
    return zeros >> (9 - i) & 1;
}

static int receive(const uint8_t *symbols, size_t n, air_t a) {
    static selcall_rx_t rx;
    static float        audio[11025 * 20];
    size_t              used = 0;
    double              phase = uniform() * 6, t = 0;

    memset(&rx, 0, sizeof(rx));
    calls = 0;
    for (size_t i = 0; i < (size_t)(a.lead_s * 11025); i++) audio[used++] = 0;
    for (size_t total = (a.preamble + n * 10) * 11025 / 100; t < total; t++) {
        int    bit  = (int)(t * 100 / 11025);
        int    one  = bit < a.preamble ? bit & 1 : bit_of(symbols[(bit - a.preamble) / 10], (bit - a.preamble) % 10);
        int    sym  = (bit - a.preamble) / 10;
        double gain = bit >= a.preamble && sym >= a.fade_from && sym < a.fade_to ? 0 : 0.3;
        phase += 2 * M_PI * ((one ? 1870 : 1700) + a.off_hz) / 11025;
        audio[used++] = (float)(gain * sin(phase));
    }
    for (int i = 0; i < 2000; i++) audio[used++] = 0;
    for (size_t i = 0; i < used; i++) audio[i] += (float)(a.noise * gauss());
    for (size_t i = 0; i < used;) {
        size_t block = 1 + (size_t)(uniform() * 700);
        if (block > used - i) block = used - i;
        selcall_rx_audio(&rx, audio + i, block, heard, NULL);
        i += block;
    }
    return calls;
}

static bool same(const selcall_t *a, const selcall_t *b) {
    return a->kind == b->kind && !strcmp(a->to, b->to) && !strcmp(a->from, b->from);
}

/* How many of 100 random calls come through, and in wrong how many with something else in them */
static int wrong;
static int share(air_t a) {
    int right = 0;

    for (int i = 0; i < 100; i++) {
        uint8_t   s[SELCALL_MAX_SYMBOLS];
        selcall_t c = {.kind = i & 1 ? SELCALL_BEACON : SELCALL_CALL};
        int       digits = i & 2 ? 6 : 4;
        for (int d = 0; d < digits; d++) {
            c.to[d]   = (char)('0' + (int)(uniform() * 10));
            c.from[d] = (char)('0' + (int)(uniform() * 10));
        }
        a.lead_s = uniform();
        size_t n = selcall_encode(&c, s);
        int    k = receive(s, n, a);
        assert(k <= 1);
        if (k) {
            if (same(&got, &c)) right++;
            else wrong++;
        }
    }
    return right;
}

static void on_air(void) {
    for (size_t i = 0; i < sizeof(table) / sizeof(*table); i++)
        for (int b = 0; b < 10; b++) assert(bit_of(table[i].symbol, b) == (table[i].bits[b] == 'Y'));

    assert(share((air_t){.preamble = 200}) == 100);
    assert(share((air_t){.preamble = 0}) == 100);
    puts("Clean calls, any clock phase and block size: 100 of 100");
    for (int off = -80; off <= 80; off += 10) {
        int n = share((air_t){.off_hz = off, .noise = 0.3, .preamble = 200});
        printf("  %+3d Hz off, tones 3 dB under the noise of 5.5 kHz: %d of 100\n", off, n);
        assert(n >= 97);
    }
    assert(!wrong);
    for (int db = 0; db >= -10; db -= 2) {
        /* in 2500 Hz, as the other modes' SNR: the noise here fills 5512 Hz */
        double rms = 0.3 / sqrt(2) / pow(10, db / 20.0) * sqrt(5512.5 / 2500);
        int    n   = share((air_t){.noise = rms, .preamble = 200});
        printf("  SNR %3d dB in 2500 Hz: %d of 100\n", db, n);
        if (db >= -4) assert(n >= 98);
    }
    wrong = 0;
    for (int i = 0; i < 5; i++) share((air_t){.noise = 0.3 / sqrt(2) * pow(10, 0.35) * sqrt(5512.5 / 2500), .preamble = 50});
    printf("Wrong IDs at -7 dB, where calls are half lost: %d of 500\n", wrong);
    assert(wrong <= 5);
    wrong = 0;
    /* Any 400 ms hole after the phasing: each character's other copy is outside it */
    for (int from = 12; from <= 26; from++)
        assert(share((air_t){.noise = 0.05, .fade_from = from, .fade_to = from + 4, .preamble = 200}) == 100);
    assert(!wrong);
    puts("A 400 ms fade anywhere in the message: 100 of 100");

    assert(receive(un_example, sizeof(un_example), (air_t){.preamble = 200}) == 1);
    assert(got.kind == SELCALL_OTHER && !strcmp(got.to, "000000") && !strcmp(got.from, "123456"));
    puts("The UN's emergency call example: another kind of call, from 123456");
}

/* The transmitter into the receiver, as the radio has them */
static void loopback(void) {
    selcall_t           c = make(SELCALL_CALL, "1234", "5022");
    static selcall_rx_t rx;
    selcall_tx_t        tx;
    int16_t             block[997];
    float               audio[997];
    size_t              n, total = 0, used;
    int                 peak = 0;

    assert(selcall_tx_start(&tx, &c, 6));
    memset(&rx, 0, sizeof(rx));
    calls = 0;
    while ((n = selcall_tx_fill(block, 997, &tx))) {
        used = 0;
        for (size_t i = 0; i < n; i++, total++) {
            if (abs(block[i]) > peak) peak = abs(block[i]);
            if (total == 0) assert(block[i] == 0);
            if (total % 4 == 0) audio[used++] = block[i] / 32768.0f;
        }
        selcall_rx_audio(&rx, audio, used, heard, NULL);
    }
    assert(total == 44100 * 9 && fabsf(selcall_tx_seconds(&tx) - 9) < 0.001f);
    assert(peak > 29900 && peak <= 30000);
    memset(audio, 0, sizeof(audio));
    for (int i = 0; i < 5; i++) selcall_rx_audio(&rx, audio, 997, heard, NULL);
    assert(calls == 1 && same(&got, &c) && got.off_hz == 0);
    puts("Transmitter to receiver, 6 s preamble, 9 s in all OK");
}

static void nothing_there(void) {
    static selcall_rx_t rx;
    float               audio[1000];

    memset(&rx, 0, sizeof(rx));
    calls = 0;
    for (int i = 0; i < 11025 * 1800 / 1000; i++) {
        for (int j = 0; j < 1000; j++) audio[j] = (float)(0.2 * gauss());
        selcall_rx_audio(&rx, audio, 1000, heard, NULL);
    }
    assert(calls == 0);
    puts("Half an hour of noise: no call");
}

int main(void) {
    published();
    matches();
    on_air();
    loopback();
    nothing_there();
}
