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

/* What comes after the IDs: nothing in a call, else */
#define TELEPHONE 102   /* a count of digits and eight pairs of them, or Codan's ROUTINE and a text. With 4 digit IDs
                         * the count comes after one more ROUTINE */
#define HANGUP_1 104
#define HANGUP_2 105
#define PAIRS (SELCALL_PHONE_MAX / 2)
#define TEXT_OFFSET 27  /* a message's characters are ASCII less this */
#define HEAD_MAX 8      /* specifier, two IDs of three, category */
#define BODY_MAX (HEAD_MAX + 2 + SELCALL_TEXT_MAX + 3)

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

/* The UN sheet has a "vertical parity" and does not say of what. The check of
 * its worked example takes in the symbol before the data, so this one does */
static int phone_check(const uint8_t count_and_pairs[1 + PAIRS]) {
    int v = 0;
    for (int i = 0; i <= PAIRS; i++) v ^= count_and_pairs[i];
    return v;
}

/* The two numbers without which a Codan radio drops a message. They are made of
 * the IDs and the specifier, not of the text. Worked out by xssfox from a Codan
 * 9323 and published in freeselcall (MIT licence, CREDITS.md) */
static uint32_t mix(uint32_t v) {
    static const uint16_t rounds[16] = {0x7ec1, 0xd36b, 0xf24a, 0x2085, 0xf30b, 0x9a5e, 0x9457, 0x0629,
                                        0x9a5f, 0xd2f4, 0xa1bc, 0x3048, 0xd7fc, 0x95a6, 0x0ae5, 0x8241};
    static const uint16_t box[4][16]  = {
        {0x5228, 0x170c, 0xe935, 0x79a5, 0x9042, 0xbf60, 0x4daf, 0xca2b,
          0x8314, 0xf905, 0x697a, 0x505e, 0x18a4, 0xcd2f, 0x4ad3, 0x85f2},
        {0xc120, 0x6b7e, 0x579a, 0x2994, 0x0b06, 0x5ef3, 0xbcd2, 0x48a1,
          0x5f30, 0xf49a, 0xe595, 0x410a, 0xfc82, 0xa6d7, 0x28af, 0x0c52},
        {0xe617, 0x34bd, 0x4279, 0x6090, 0x35bf, 0xa5e9, 0x14ca, 0x0583,
          0xaff9, 0x2b4d, 0xa450, 0x2f18, 0x7acd, 0x5e69, 0x2085, 0x7ec1},
        {0xd36b, 0xf24a, 0x0629, 0xf30b, 0x9a5e, 0x9457, 0x3048, 0x9a5f,
          0xd2f4, 0xa1bc, 0x8241, 0xd7fc, 0x95a6, 0x0ae5, 0x170c, 0xbde6},
    };

    for (int i = 0; i < 16; i++) {
        v ^= rounds[i];
        uint32_t key = ((uint32_t)box[0][v >> 4 & 15] + box[1][v & 15]) ^ box[2][v >> 12 & 15];
        v ^= (key + box[3][v >> 8 & 15]) << 16;
        v = v << 16 | v >> 16;
    }
    v ^= 0xaf34bde6;
    return v << 16 | v >> 16;
}

static void message_check(const uint8_t head[6], uint8_t check[2]) {
    /* head: specifier, called ID, category, own ID */
    uint32_t v = mix((uint32_t)head[0] | (uint32_t)head[1] << 8 | (uint32_t)head[2] << 16 | (uint32_t)head[3] << 24);
    int      digits[4];

    v = mix(v ^ (head[4] | (uint32_t)head[5] << 8));
    /* Its half bytes that are digits, the high one of each byte first; then once more, those over 9 less 10 */
    for (int i = 0, n = 0; n < 4; i++) {
        int d = (int)(v >> (i % 8 / 2 * 8 + (i % 2 ? 0 : 4)) & 15) - (i > 7 ? 10 : 0);
        if (d >= 0 && d < 10) digits[n++] = d;
    }
    check[0] = (uint8_t)(digits[0] * 10 + digits[1]);
    check[1] = (uint8_t)(digits[2] * 10 + digits[3]);
}

/* What goes after the IDs. How many symbols, -1: text does not fit */
static int encode_more(const selcall_t *call, const uint8_t *head, int ids, uint8_t *out) {
    size_t len = strlen(call->text);

    switch (call->kind) {
        case SELCALL_CALL:
        case SELCALL_BEACON: return 0;
        case SELCALL_HANGUP:
            out[0] = HANGUP_1;
            out[1] = HANGUP_2;
            return 2;
        case SELCALL_TELCALL:
            if (!len || len > SELCALL_PHONE_MAX || strspn(call->text, "0123456789") != len) return -1;
            memset(out, 0, 3 + PAIRS);
            out[0] = ids == 2 ? ROUTINE : TELEPHONE;
            out[1] = (uint8_t)len;
            for (size_t i = 0; i < len; i++) out[2 + i / 2] += (uint8_t)((call->text[i] - '0') * (i % 2 ? 1 : 10));
            /* With 4 digit IDs as many pairs as it takes and no check, as a radio on the air has it (tools/selcall).
             * Its number had 10 digits: where the last of an odd count goes is the UN's way */
            if (ids == 2) return 2 + (int)(len + 1) / 2;
            out[2 + PAIRS] = (uint8_t)phone_check(out + 1);
            return 3 + PAIRS;
        case SELCALL_MESSAGE:
            if (!len || len > SELCALL_TEXT_MAX || ids != 2) return -1;
            out[0] = TELEPHONE;
            out[1] = ROUTINE;
            for (size_t i = 0; i < len; i++) {
                if (call->text[i] < ' ' || call->text[i] > '~') return -1;
                out[2 + i] = (uint8_t)(call->text[i] - TEXT_OFFSET);
            }
            out[2 + len] = END;
            message_check(head, out + 3 + len);
            return (int)len + 5;
        default: return -1;
    }
}

size_t selcall_encode(const selcall_t *call, uint8_t symbols[SELCALL_MAX_SYMBOLS]) {
    int     digits = selcall_id_digits(call->to), n = digits / 2, chars = 0;
    uint8_t body[BODY_MAX];

    if (!digits || selcall_id_digits(call->from) != digits) return 0;
    if (call->kind == SELCALL_BEACON) body[chars++] = n == 2 ? FMT_BEACON_4 : FMT_BEACON_6;
    else body[chars++] = n == 2 ? FMT_CALL_4 : FMT_CALL_6;
    for (int i = 0; i < n; i++) body[chars++] = (uint8_t)((call->to[2 * i] - '0') * 10 + call->to[2 * i + 1] - '0');
    body[chars++] = ROUTINE;
    for (int i = 0; i < n; i++) body[chars++] = (uint8_t)((call->from[2 * i] - '0') * 10 + call->from[2 * i + 1] - '0');
    int more = encode_more(call, body, n, body + chars);
    if (more < 0) return 0;
    chars += more;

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
#define ODD_PHASING 10  /* and for a kind never seen before, which has little else to know it by */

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
    int specifier = character(rx, tuning, count, 0), category = character(rx, tuning, count, n + 1);
    /* In an ID there are no symbols from 100 on: one in the category's place says how long the IDs are */
    if (specifier < ROUTINE || category < ROUTINE) return false;
    bool odd = category != ROUTINE;
    memset(call, 0, sizeof(*call));

    switch (specifier) {
        case FMT_CALL_4:
        case FMT_CALL_6:   call->kind = SELCALL_CALL; break;
        case FMT_BEACON_4:
        case FMT_BEACON_6: call->kind = SELCALL_BEACON; break;
        default:           odd = true;
    }
    if (!read_id(rx, tuning, count, 1, n, call->to) || !read_id(rx, tuning, count, n + 2, n, call->from)) return false;

    /* The first of what a telcall, a message and the like carry is here, where a call ends */
    int end = character(rx, tuning, count, 2 * n + 2);
    if (end < 0) return false;
    odd |= end < ROUTINE;
    if (odd && right < ODD_PHASING) return false;
    if (odd || end != END) call->kind = SELCALL_OTHER;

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

static bool alike(const selcall_t *a, const selcall_t *b) {
    return a->kind == b->kind && !strcmp(a->to, b->to) && !strcmp(a->from, b->from);
}

static void vote(selcall_rx_t *rx, const selcall_t *call) {
    int r = 0;

    if (!rx->wait) {
        memset(rx->read, 0, sizeof(rx->read));
        rx->wait = 2 * SELCALL_RX_CLOCKS;
    }
    while (r < SELCALL_RX_READINGS && rx->read[r].votes && !alike(&rx->read[r].call, call)) r++;
    if (r == SELCALL_RX_READINGS) return;
    if (!rx->read[r].votes++ || call->quality > rx->read[r].call.quality) {
        rx->read[r].call = *call;
        rx->read[r].age  = 0;
    }
}

/* ---- A kind that goes on after the IDs ---- */

#define SYMBOL_STEPS (10 * SELCALL_RX_CLOCKS)
#define LATE 2          /* clocks tried before and after the best one */
#define LOST_MAX 8      /* so many symbols in a row that are none: the signal is gone */
#define BAD 255
#define WEAK 0.35f
#define AGREE 5         /* of 15 readings: noise alone looks like a symbol now and then */

/* The symbol that has just ended, as most of the clocks and tunings near have it */
static float level_of(const float bits[10]) {
    float sum = 0;
    for (int i = 0; i < 10; i++) sum += fabsf(bits[i]);
    return sum / 10;
}

/* Bit i of the symbol that ended so many steps ago */
static float bit_at(const selcall_rx_t *rx, int tuning, unsigned steps, int i) {
    return rx->soft[tuning][(rx->step + SELCALL_RX_STEPS - 1 - (unsigned)(9 - i) * SELCALL_RX_CLOCKS - steps) % SELCALL_RX_STEPS];
}

static uint8_t symbol_voted(const selcall_rx_t *rx, int tuning) {
    uint8_t votes[128] = {0};
    int     best = -1;
    float   middle[10];

    for (int i = 0; i < 10; i++) middle[i] = bit_at(rx, tuning, LATE, i);
    if (level_of(middle) < WEAK * rx->level) return BAD;

    for (int t = tuning - 1; t <= tuning + 1; t++) {
        if (t < 0 || t >= SELCALL_RX_TUNINGS) continue;
        for (int late = 0; late <= 2 * LATE; late++) {
            float bits[10];
            for (int i = 0; i < 10; i++) bits[i] = bit_at(rx, t, (unsigned)late, i);
            int v = symbol(bits);
            if (v >= 0 && ++votes[v] > (best < 0 ? 0 : votes[best])) best = v;
        }
    }
    return best < 0 || votes[best] < AGREE ? BAD : (uint8_t)best;
}

/* Character j of the whole call from raw, which starts at the first specifier */
static uint8_t raw_char(const selcall_t *call, int j) {
    int dx = 2 * j, copy = dx + COPY;
    uint8_t a = dx < call->raw_n ? call->raw[dx] : BAD, b = copy < call->raw_n ? call->raw[copy] : BAD;
    return a == b || b == BAD ? a : a == BAD ? b : BAD;     /* rather lost than wrong */
}

static void put_digit(char *text, int i, int pair) {
    text[i] = pair > 99 ? '?' : (char)('0' + (i % 2 ? pair % 10 : pair / 10));
}

static void read_more(selcall_t *call, int chars) {
    uint8_t first = raw_char(call, chars), second = raw_char(call, chars + 1);
    uint8_t specifier = raw_char(call, 0), category = raw_char(call, chars / 2);

    /* Of a specifier or category not known what follows is not known either. One lost is no other one */
    if (specifier != FMT_CALL_4 && specifier != FMT_CALL_6 && specifier != FMT_BEACON_4 && specifier != FMT_BEACON_6 &&
        specifier != BAD) return;
    if (category != ROUTINE && category != BAD) return;
    if (first == HANGUP_1 && second == HANGUP_2) {
        call->kind     = SELCALL_HANGUP;
        call->check_ok = true;
    } else if (first == ROUTINE && second >= 1 && second <= SELCALL_PHONE_MAX && chars == 6) {
        int  pairs = (second + 1) / 2;
        bool whole = raw_char(call, chars + 2 + pairs) == END;
        for (int i = 0; i < second; i++) {
            int pair = raw_char(call, chars + 2 + i / 2);
            put_digit(call->text, i, pair);
            if (pair > 99) whole = false;
        }
        call->kind     = SELCALL_TELCALL;
        call->check_ok = whole;     /* it has no check: the digits are all there, and the end where the count has it */
    } else if (first == TELEPHONE && second >= 1 && second <= SELCALL_PHONE_MAX) {
        uint8_t data[1 + PAIRS];
        for (int i = 0; i <= PAIRS; i++) data[i] = raw_char(call, chars + 1 + i);
        for (int i = 0; i < second; i++) put_digit(call->text, i, data[1 + i / 2]);
        call->kind     = SELCALL_TELCALL;
        call->check_ok = phone_check(data) == raw_char(call, chars + 2 + PAIRS);
    } else if (first == TELEPHONE && second == ROUTINE) {
        uint8_t head[6], check[2];
        int     n = 0;
        for (; n < SELCALL_TEXT_MAX; n++) {
            int v = raw_char(call, chars + 2 + n);
            if (v == END || 2 * (chars + 2 + n) >= call->raw_n) break;
            v += TEXT_OFFSET;
            call->text[n] = v >= ' ' && v <= '~' ? (char)v : '?';
        }
        call->kind = SELCALL_MESSAGE;
        if (chars != (int)sizeof(head)) return;
        for (int i = 0; i < (int)sizeof(head); i++) head[i] = raw_char(call, i);
        message_check(head, check);
        call->check_ok = raw_char(call, chars + 3 + n) == check[0] && raw_char(call, chars + 4 + n) == check[1];
    }
}

static void follow(selcall_rx_t *rx, selcall_heard_fn heard, void *ctx) {
    selcall_t *c = &rx->more;

    if (--rx->due > 0) return;
    rx->due = SYMBOL_STEPS;
    uint8_t v = symbol_voted(rx, c->off_hz / TUNING_HZ + SELCALL_RX_TUNINGS / 2);
    c->raw[c->raw_n++] = v;
    rx->lost = v == BAD ? rx->lost + 1 : 0;

    /* The end: 117 in three places for a first copy and in the last for a second. The phone number's check can be 117 as
     * well, and then the end seems to be there a character early: one more has to come. Only there: a telcall of another
     * length than ours ends where it does */
    int  n = c->raw_n, whole = 2 * (rx->chars + 3 + PAIRS) + COPY + 1;
    bool end = n >= 6 && (c->raw[n - 1] == END) + (c->raw[n - 2] == END) + (c->raw[n - 4] == END) + (c->raw[n - 6] == END) >= 3 &&
               c->raw[n - 1] == END && c->raw[n - 2] == END;
    if (end && raw_char(c, rx->chars) == TELEPHONE && raw_char(c, rx->chars + 1) <= SELCALL_PHONE_MAX &&
        n >= whole - 2 && n < whole) end = false;
    if (!end && rx->lost < LOST_MAX && n < SELCALL_MAX_SYMBOLS - PHASING) return;
    if (!end) c->raw_n -= rx->lost;
    rx->following = false;
    read_more(c, rx->chars);
    heard(c, ctx);
}

/* From the specifier on, the symbols so far are in soft: the reading that won ended age steps ago */
static void follow_start(selcall_rx_t *rx, const selcall_t *call, int age) {
    int tuning = call->off_hz / TUNING_HZ + SELCALL_RX_TUNINGS / 2;
    int ids    = selcall_id_digits(call->to) / 2;
    int count  = DX(2 * ids + 2) + COPY + 1;

    rx->more       = *call;
    rx->more.raw_n = 0;
    rx->level      = 0;
    for (int twice = 0; twice < 2; twice++) {   /* the level first */
        for (int p = PHASING; p < count; p++) {
            float bits[10];
            for (int i = 0; i < 10; i++) bits[i] = bit_at(rx, tuning, (unsigned)((count - 1 - p) * SYMBOL_STEPS + age), i);
            if (!twice) {
                rx->level += level_of(bits) / (float)(count - PHASING);
                continue;
            }
            int v = level_of(bits) < WEAK * rx->level ? -1 : symbol(bits);
            rx->more.raw[rx->more.raw_n++] = v < 0 ? BAD : (uint8_t)v;
        }
    }
    rx->chars     = 2 * ids + 2;
    rx->lost      = 0;
    rx->due       = SYMBOL_STEPS - age + LATE;
    rx->following = true;
}

/* Three readings alike and at least half of them all. At an SNR of -7 dB a
 * call in twelve came out wrong without this (tools/selcall) */
static void count_votes(selcall_rx_t *rx, selcall_heard_fn heard, void *ctx) {
    int all = 0, best = 0;

    for (int r = 0; r < SELCALL_RX_READINGS; r++) {
        all += rx->read[r].votes;
        if (rx->read[r].votes > rx->read[best].votes) best = r;
    }
    if (rx->read[best].votes < 3 || 2 * rx->read[best].votes < all) return;
    if (rx->read[best].call.kind == SELCALL_OTHER) follow_start(rx, &rx->read[best].call, rx->read[best].age);
    else heard(&rx->read[best].call, ctx);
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

    if (rx->following) {
        follow(rx, heard, ctx);
        return;
    }
    for (int r = 0; r < SELCALL_RX_READINGS && rx->wait; r++) rx->read[r].age++;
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
