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
/* b) Hangup call and c) Telephone Format, the number 0412345678 */
static const uint8_t un_hangup[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104, 126,
                                    126, 12,  126, 34,  126, 56,  12,  100, 34,  65,  56,  43,  100,
                                    21,  65,  104, 43,  105, 21,  117, 104, 117, 105, 117, 117};
#define PV (10 ^ 4 ^ 12 ^ 34 ^ 56 ^ 78)
static const uint8_t un_telcall[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104, 126, 126, 12, 126,
                                     34,  126, 56,  12,  100, 34,  65,  56,  43,  100, 21,  65,  102, 43,  10, 21,
                                     4,   102, 12,  10,  34,  4,   56,  12,  78,  34,  0,   56,  0,   78,  0,  0,
                                     PV,  0,   117, 0,   117, PV,  117, 117};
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

/* A telcall and its hangup as a radio sent them on the air, from the sound of the HF Radio Austravel Safety Net's video
 * "How to make a HF Radio phone call" (youtube.com/watch?v=P3v0qkcoUes, at 88.8 and 146.5 s), with other IDs and
 * another number here: 1234 has 5678 dial 0412345678 */
static const uint8_t air_telcall[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104, 120, 120, 56,
                                      120, 78,  120, 100, 56,  12,  78,  34,  100, 100, 12,  10,  34,  4,   100,
                                      12,  10,  34,  4,   56,  12,  78,  34,  117, 56,  117, 78,  117, 117};
static const uint8_t air_hangup[] = {125, 109, 125, 108, 125, 107, 125, 106, 125, 105, 125, 104,
                                     120, 120, 56,  120, 78,  120, 100, 56,  12,  78,  34,  100,
                                     104, 12,  105, 34,  117, 104, 117, 105, 117, 117};

static void published(void) {
    uint8_t beacon[sizeof(hflink_4)], s[SELCALL_MAX_SYMBOLS];

    frame(SELCALL_CALL, "5678", "1234", hflink_4, sizeof(hflink_4));
    memcpy(beacon, hflink_4, sizeof(beacon));
    for (size_t i = 0; i < sizeof(beacon); i++)
        if (beacon[i] == 120) beacon[i] = 123;
    frame(SELCALL_BEACON, "5678", "1234", beacon, sizeof(beacon));
    frame(SELCALL_CALL, "123456", "654321", un_call, sizeof(un_call));
    frame(SELCALL_BEACON, "123456", "654321", un_beacon, sizeof(un_beacon));

    frame(SELCALL_HANGUP, "5678", "1234", air_hangup, sizeof(air_hangup));
    selcall_t t = make(SELCALL_TELCALL, "5678", "1234");
    strcpy(t.text, "0412345678");
    assert(selcall_encode(&t, s) == sizeof(air_telcall) && !memcmp(s, air_telcall, sizeof(air_telcall)));
    strcpy(t.text, "13111");    /* an odd count */
    assert(selcall_encode(&t, s) == 12 + 2 * (8 + 3) + 6 && s[26] == 5 && s[28] == 13 && s[30] == 11 && s[32] == 10);

    selcall_t c6 = make(SELCALL_HANGUP, "123456", "654321");
    assert(selcall_encode(&c6, s) == sizeof(un_hangup) && !memcmp(s, un_hangup, sizeof(un_hangup)));
    c6.kind = SELCALL_TELCALL;
    strcpy(c6.text, "0412345678");
    assert(selcall_encode(&c6, s) == sizeof(un_telcall) && !memcmp(s, un_telcall, sizeof(un_telcall)));

    /* Codan's message: the places of freeselcall's sel_call_modulate, and KiwiSDR's note of one on the air,
     * 123 100 102 100, the text, 117, two symbols, 117 117 */
    selcall_t m = make(SELCALL_MESSAGE, "1234", "5022");
    strcpy(m.text, "Hi 7");
    size_t         n      = selcall_encode(&m, s);
    const uint8_t *w      = s + 12;
    const uint8_t  head[] = {120, 120, 12, 120, 34, 120, 100, 12, 50, 34, 22, 100, 102, 50, 100, 22};
    assert(n == 12 + 28 + 2 * 4 && !memcmp(w, head, sizeof(head)) && w[17] == 102 && w[19] == 100);
    for (int i = 0; i < 4; i++) assert(w[16 + 2 * i] == m.text[i] - 27 && w[21 + 2 * i] == m.text[i] - 27);
    w += 16 + 2 * 4;
    assert(w[0] == 117 && w[5] == 117 && w[6] == 117 && w[8] == 117 && w[10] == 117 && w[11] == 117);
    assert(w[2] == w[7] && w[4] == w[9] && w[2] < 100 && w[4] < 100);

    static const struct {
        selcall_kind_t kind;
        const char    *id, *text;
    } bad[] = {{SELCALL_TELCALL, "1234", ""},       {SELCALL_TELCALL, "1234", "12345678901234567"},
               {SELCALL_TELCALL, "1234", "+61412"}, {SELCALL_MESSAGE, "1234", ""},
               {SELCALL_MESSAGE, "123456", "Hi"},   {SELCALL_MESSAGE, "1234", "caf\xc3\xa9"}};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        selcall_t b = make(bad[i].kind, bad[i].id, bad[i].id);
        strcpy(b.text, bad[i].text);
        assert(!selcall_encode(&b, s));
    }

    static const char *const wrong[][2] = {{"123", "1234"}, {"1234", "123456"}, {"12a4", "1234"}, {"", "1234"}};
    for (size_t i = 0; i < sizeof(wrong) / sizeof(*wrong); i++) {
        selcall_t c = make(SELCALL_CALL, wrong[i][0], wrong[i][1]);
        assert(!selcall_encode(&c, s));
    }
    selcall_t other = make(SELCALL_OTHER, "1234", "5678");
    assert(!selcall_encode(&other, s));
    puts("Published 4 and 6 digit frames, telcall and hangup too OK");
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
    double tail_s;                  /* noise after it */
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
    static float        audio[11025 * 26];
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
    for (int i = 0; i < 2000 + a.tail_s * 11025; i++) audio[used++] = 0;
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
    return a->kind == b->kind && !strcmp(a->to, b->to) && !strcmp(a->from, b->from) && !strcmp(a->text, b->text);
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

static void bits(void) {
    for (size_t i = 0; i < sizeof(table) / sizeof(*table); i++)
        for (int b = 0; b < 10; b++) assert(bit_of(table[i].symbol, b) == (table[i].bits[b] == 'Y'));

    assert(share((air_t){.preamble = 200}) == 100);
    assert(share((air_t){.preamble = 0}) == 100);
    puts("Clean calls, any clock phase and block size: 100 of 100");
}

static void tuning(void) {
    for (int off = -80; off <= 80; off += 10) {
        int n = share((air_t){.off_hz = off, .noise = 0.3, .preamble = 200});
        printf("  %+3d Hz off, tones 3 dB under the noise of 5.5 kHz: %d of 100\n", off, n);
        assert(n >= 97);
    }
    assert(!wrong);
}

static void noise(void) {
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
}

static void fades(void) {
    /* Any 400 ms hole after the phasing: each character's other copy is outside it */
    for (int from = 12; from <= 26; from++)
        assert(share((air_t){.noise = 0.05, .fade_from = from, .fade_to = from + 4, .preamble = 200}) == 100);
    assert(!wrong);
    puts("A 400 ms fade anywhere in the message: 100 of 100");
}

static void example(void) {

    assert(receive(un_example, sizeof(un_example), (air_t){.preamble = 200}) == 1);
    assert(got.kind == SELCALL_OTHER && !strcmp(got.to, "000000") && !strcmp(got.from, "123456"));
    assert(got.raw_n == (int)sizeof(un_example) - 12 && !memcmp(got.raw, un_example + 12, (size_t)got.raw_n));
    puts("The UN's emergency call example: another kind of call, from 123456, all its symbols kept");
}

/* What no source tells of is kept too, to learn from: another specifier, another category, a number with nothing before
 * it. Made from a call's characters, each sent twice */
static void unknown(void) {
    static const struct {
        const char *what, *to, *from;
        int         n;
        uint8_t     chars[16];
    } odd[] = {
        {"specifier", "3399", "8899", 12, {114, 33, 99, 100, 88, 99, 102, 4, 12, 34, 56, 78}},
        {"category", "3399", "8899", 11, {120, 33, 99, 106, 88, 99, 4, 12, 34, 56, 78}},
        {"number at once", "3399", "8899", 11, {120, 33, 99, 100, 88, 99, 4, 12, 34, 56, 78}},
        {"length of a telcall", "3399", "8899", 12, {120, 33, 99, 100, 88, 99, 102, 4, 12, 34, 56, 78}},
        {"6 digits", "330099", "880099", 13, {116, 33, 0, 99, 100, 88, 0, 99, 4, 12, 34, 56, 78}},
    };

    for (size_t i = 0; i < sizeof(odd) / sizeof(*odd); i++) {
        uint8_t s[SELCALL_MAX_SYMBOLS];
        int     n = 12 + 2 * odd[i].n + 6;
        for (int p = 0; p < 12; p++) s[p] = p % 2 ? (uint8_t)(109 - p / 2) : 125;
        for (int p = 12; p < n; p++) s[p] = 117;
        s[13] = s[15] = odd[i].chars[0];
        for (int j = 0; j < odd[i].n; j++) s[12 + 2 * j] = s[17 + 2 * j] = odd[i].chars[j];
        for (int trial = 0; trial < 20; trial++) {
            assert(receive(s, (size_t)n, (air_t){.preamble = 200, .lead_s = uniform(), .noise = trial ? 0.2 : 0}) == 1);
            assert(got.kind == (i == 3 ? SELCALL_TELCALL : SELCALL_OTHER) && !got.check_ok && !strcmp(got.to, odd[i].to) && !strcmp(got.from, odd[i].from));
            assert(got.raw_n == n - 12 && !memcmp(got.raw, s + 12, (size_t)got.raw_n));
        }
        printf("Unknown %s: kept whole\n", odd[i].what);
    }
}

/* The kinds that go on after the IDs. Counts those read without a mistake, those with a '?', and in wrong those with
 * another number or letter that the check did not catch */
static int lost, unchecked;
static int long_share(air_t a, int trials) {
    int right = 0;

    lost = wrong = unchecked = 0;
    for (int i = 0; i < trials; i++) {
        uint8_t   s[SELCALL_MAX_SYMBOLS];
        selcall_t c      = {.kind = (selcall_kind_t[]){SELCALL_TELCALL, SELCALL_MESSAGE, SELCALL_HANGUP}[i % 3]};
        int       digits = i & 2 && c.kind != SELCALL_MESSAGE ? 6 : 4, len = 0;
        for (int d = 0; d < digits; d++) {
            c.to[d]   = (char)('0' + (int)(uniform() * 10));
            c.from[d] = (char)('0' + (int)(uniform() * 10));
        }
        if (c.kind == SELCALL_TELCALL) len = 1 + (int)(uniform() * 16);
        if (c.kind == SELCALL_MESSAGE) len = 1 + (int)(uniform() * 64);
        for (int d = 0; d < len; d++)
            c.text[d] = (char)(c.kind == SELCALL_TELCALL ? '0' + (int)(uniform() * 10) : ' ' + (int)(uniform() * 95));
        a.lead_s = uniform();
        size_t n = selcall_encode(&c, s);
        assert(n);
        int k = receive(s, n, a);
        assert(k <= 1);
        if (!k) continue;
        if (same(&got, &c)) {
            right++;
            unchecked += !got.check_ok;
            continue;
        }
        bool sure = got.kind == c.kind && got.check_ok && strlen(got.text) == strlen(c.text);
        for (size_t d = 0; sure && c.text[d]; d++) sure = got.text[d] == c.text[d] || got.text[d] == '?';
        if (got.kind != c.kind || sure) lost++;
        else if (got.check_ok && c.kind == SELCALL_TELCALL) wrong++;
        else lost++;
    }
    return right;
}

static void long_clean(void) {
    assert(long_share((air_t){.preamble = 200}, 150) == 150 && !unchecked);
    assert(long_share((air_t){.preamble = 200, .off_hz = 60, .noise = 0.1}, 90) == 90 && !unchecked);
    assert(long_share((air_t){.preamble = 200, .off_hz = -75, .noise = 0.1}, 90) == 90 && !unchecked);
    puts("Telcalls, messages and hangups, on and off frequency: all, with their checks right");
    for (int from = 30; from <= 50; from += 4)
        assert(long_share((air_t){.noise = 0.05, .fade_from = from, .fade_to = from + 4, .preamble = 200,
                                  .tail_s = 1}, 30) == 30);     /* one that hides the end: over when nothing follows */
    puts("A 400 ms fade after the IDs: all");
}

static void long_noise(void) {
    for (int db = 2; db >= -6; db -= 2) {
        double rms = 0.3 / sqrt(2) / pow(10, db / 20.0) * sqrt(5512.5 / 2500);
        int    n   = long_share((air_t){.noise = rms, .preamble = 100, .tail_s = 1}, 90);
        printf("  SNR %2d dB in 2500 Hz: %d of 90 whole, %d in part, %d numbers wrong with their check right\n", db, n, lost,
               wrong);
        if (db >= 0) assert(n >= 85);
        assert(!wrong);
    }
}

static void long_ends(void) {
    /* A number whose check is 117 itself, where the end seems to come early */
    selcall_t c = make(SELCALL_TELCALL, "123456", "502212");
    uint8_t   s[SELCALL_MAX_SYMBOLS];
    bool      tried = false;
    for (int v = 0; v < 10000 && !tried; v++) {
        snprintf(c.text, sizeof(c.text), "%04d", v);
        size_t n = selcall_encode(&c, s);
        tried    = s[12 + 2 * (8 + 10)] == 117;
        if (tried) assert(receive(s, n, (air_t){.preamble = 100}) == 1 && same(&got, &c) && got.check_ok);
    }
    assert(tried);

    /* Gone in the middle: what came is handed out soon, and the next call is heard */
    c = make(SELCALL_MESSAGE, "1234", "5022");
    strcpy(c.text, "The quick brown fox jumps over the lazy dog");
    size_t n = selcall_encode(&c, s);
    assert(n && receive(s, 80, (air_t){.preamble = 100, .noise = 0.1, .tail_s = 3}) == 1);
    assert(got.kind == SELCALL_MESSAGE && !got.check_ok && !strncmp(got.text, "The quick brown", 15));
    puts("A check that looks like the end, and a message cut off OK");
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

/* One part by its name, or all of them: make runs the parts side by side */
int main(int argc, char **argv) {
    static const struct {
        const char *name;
        void (*run)(void);
    } parts[] = {{"published", published},   {"matches", matches},       {"bits", bits},
                 {"tuning", tuning},         {"noise", noise},           {"fades", fades},
                 {"example", example},       {"loopback", loopback},     {"quiet", nothing_there},
                 {"long_clean", long_clean}, {"long_noise", long_noise}, {"long_ends", long_ends},
                 {"unknown", unknown}};
    int ran = 0;

    for (size_t i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        if (argc > 1 && strcmp(argv[1], parts[i].name)) continue;
        parts[i].run();
        ran++;
    }
    assert(ran);
}
