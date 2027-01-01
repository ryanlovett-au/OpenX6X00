// SPDX-License-Identifier: LGPL-2.1-or-later
//
// HF selcall window: calls, beacon calls, telcalls, hangups and messages to
// Codan, Barrett and other CCIR 493-4 radios (selcall.h), sent and received. It
// sends what the operator asks for and never answers a call by itself.

#include "dialog_selcall.h"

#include "app_frame.h"
#include "audio.h"
#include "backlight.h"
#include "board.h"
#include "dsp.h"
#include "gui_events.h"
#include "key_input.h"
#include "msg_box.h"
#include "radio.h"
#include "selcall.h"
#include "text_popup.h"
#include "tx_player.h"
#include "voice.h"
#include "voice_focus.h"

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

_Static_assert(SELCALL_RX_RATE == AUDIO_CAPTURE_RATE / AUDIO_DECIM, "selcall input rate");
_Static_assert(SELCALL_TX_RATE == AUDIO_PLAY_RATE, "selcall output rate");

#define SETUP_PATH BOARD_DATA "/selcall.conf"
#define LOG_PATH BOARD_DATA "/selcall_log.txt"
#define LOG_MAX (256 * 1024)

static dialog_t dialog;
dialog_t *dialog_selcall = &dialog;
static app_frame_t frame;
static lv_obj_t *table, *empty;
static lv_timer_t *timer;
static bool editing;

/* ---- Settings: an ID of each length, as a radio can have both ---- */

static char id_4[SELCALL_ID_LEN], id_6[SELCALL_ID_LEN], last_to[SELCALL_ID_LEN];
static char last_phone[SELCALL_PHONE_MAX + 1];
static unsigned preamble_s;
static const unsigned preambles[] = {2, 6, 20};     /* HFLink's: for a fixed channel, and for stations that scan */

static void setup_read(void) {
    char  line[40], value[SELCALL_ID_LEN], phone[SELCALL_PHONE_MAX + 1];
    FILE *f = fopen(SETUP_PATH, "r");

    id_4[0] = id_6[0] = last_to[0] = last_phone[0] = 0;
    preamble_s = 6;
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        unsigned s;
        if (sscanf(line, "id4=%6[0-9]", value) == 1 && selcall_id_digits(value) == 4) strcpy(id_4, value);
        if (sscanf(line, "id6=%6[0-9]", value) == 1 && selcall_id_digits(value) == 6) strcpy(id_6, value);
        if (sscanf(line, "to=%6[0-9]", value) == 1 && selcall_id_digits(value)) strcpy(last_to, value);
        if (sscanf(line, "phone=%16[0-9]", phone) == 1) strcpy(last_phone, phone);
        if (sscanf(line, "preamble=%u", &s) == 1)
            for (size_t i = 0; i < sizeof(preambles) / sizeof(*preambles); i++)
                if (preambles[i] == s) preamble_s = s;
    }
    fclose(f);
}

static void setup_save(void) {
    FILE *f = fopen(SETUP_PATH ".tmp", "w");
    bool  ok;

    if (!f) return;
    ok = fprintf(f, "id4=%s\nid6=%s\nto=%s\nphone=%s\npreamble=%u\n", id_4, id_6, last_to, last_phone, preamble_s) > 0;
    ok = fclose(f) == 0 && ok;
    if (ok) rename(SETUP_PATH ".tmp", SETUP_PATH);
    else remove(SETUP_PATH ".tmp");
}

static const char *my_id(const char *to) {
    return selcall_id_digits(to) == 6 ? id_6 : id_4;
}

/* The tones are the same in both, the other way up on the air: both stations need the same one */
static bool lsb(void) { return cparam_i_get(cfg_cur_mode) == radio_mode_lsb; }

/* A selcall sets up a voice call: the radio is on the main screen's frequency, in LSB or USB with the mic on the PTT,
 * and stays so on close. Only the tones go out as data (tx_player.c takes LSB-D or USB-D for them). Another mode, as
 * it opens or from a key, a band or a memory: back to SSB, there are no selcalls in it */
static void voice_mode(void) {
    int32_t mode = cparam_i_get(cfg_cur_mode);
    bool    low;

    if (mode == radio_mode_lsb || mode == radio_mode_usb) return;
    if (mode == radio_mode_lsb_dig || mode == radio_mode_usb_dig) low = mode == radio_mode_lsb_dig;
    else low = cfg_default_mode(cparam_i_get(cfg_fg_freq)) == radio_mode_lsb;
    cparam_i_set(cfg_cur_mode, low ? radio_mode_lsb : radio_mode_usb);
}

/* ---- The calls sent and heard, the newest first ---- */

#define ROWS 50
#define COLS 5
#define NOTE_W (APP_FRAME_W - 612)
#define PAD 8

typedef struct {
    time_t          at;
    selcall_t       call;
    selcall_match_t match;
    bool            sent;
} row_t;

static row_t rows[ROWS];
static int   rows_n, sel;

static const char *kind_name(selcall_kind_t kind) {
    switch (kind) {
        case SELCALL_CALL: return _("Call");
        case SELCALL_BEACON: return _("Beacon");
        case SELCALL_TELCALL: return _("Telcall");
        case SELCALL_HANGUP: return _("Hangup");
        case SELCALL_MESSAGE: return _("Message");
        default: return _("Other");
    }
}

/* As much of a text as fits on the line; all of it is in the status line */
static const char *cut(const char *text) {
    static char shown[SELCALL_TEXT_MAX + 4];
    lv_point_t  size;

    for (int n = (int)strlen(text); n > 0; n--) {
        snprintf(shown, sizeof(shown), "%.*s%s", n, text, text[n] ? "..." : "");
        lv_txt_get_size(&size, shown, &sony_24, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x <= NOTE_W - 2 * PAD) break;
    }
    return shown;
}

static const char *row_note(const row_t *r) {
    if (r->call.text[0]) return cut(r->call.text);
    return r->sent ? _("sent") : r->match == SELCALL_MINE ? _("for you") : r->match == SELCALL_GROUP ? _("group") : "";
}

static void rows_show(void) {
    if (!rows_n) return;
    lv_obj_add_flag(empty, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(table, LV_OBJ_FLAG_HIDDEN);
    lv_table_set_row_cnt(table, (uint16_t)rows_n);
    for (int i = 0; i < rows_n; i++) {
        char      text[24];
        struct tm tm;

        localtime_r(&rows[i].at, &tm);
        strftime(text, sizeof(text), "%H:%M:%S", &tm);
        lv_table_set_cell_value(table, (uint16_t)i, 0, text);
        lv_table_set_cell_value(table, (uint16_t)i, 1, kind_name(rows[i].call.kind));
        snprintf(text, sizeof(text), _("from %s"), rows[i].call.from);
        lv_table_set_cell_value(table, (uint16_t)i, 2, text);
        snprintf(text, sizeof(text), _("to %s"), rows[i].call.to);
        lv_table_set_cell_value(table, (uint16_t)i, 3, text);
        lv_table_set_cell_value(table, (uint16_t)i, 4, row_note(&rows[i]));
        lv_table_add_cell_ctrl(table, (uint16_t)i, 4, LV_TABLE_CELL_CTRL_TEXT_CROP);
    }
}

static void row_scroll(void) {
    lv_coord_t h = ((lv_table_t *)table)->row_h[0];     /* all alike: a line each */

    lv_obj_scroll_to_y(table, LV_MAX(0, sel * h + h / 2 - lv_obj_get_content_height(table) / 2), LV_ANIM_OFF);
    lv_obj_invalidate(table);
}

static void row_add(const selcall_t *call, selcall_match_t match, bool was_sent) {
    if (rows_n < ROWS) rows_n++;
    memmove(rows + 1, rows, (size_t)(rows_n - 1) * sizeof(*rows));
    rows[0] = (row_t){.at = time(NULL), .call = *call, .match = match, .sent = was_sent};
    if (sel && sel < rows_n - 1) sel++;     /* the one chosen stays chosen */
    rows_show();
    row_scroll();
}

static void row_draw(lv_event_t *e) {
    lv_obj_draw_part_dsc_t *d = lv_event_get_draw_part_dsc(e);

    if (d->part != LV_PART_ITEMS) return;
    int  row  = (int)d->id / COLS;
    bool mine = row < rows_n && !rows[row].sent && rows[row].match != SELCALL_NOT_MINE;
    d->rect_dsc->bg_opa   = LV_OPA_COVER;
    d->rect_dsc->bg_color = row == sel ? TC(sel_bg) : mine ? TC(near_bg) : TC(panel);
    d->label_dsc->color   = row == sel ? TC(sel_text) : TC(text);
}

static void status(void);

static void row_step(int by) {
    int to = sel + by;

    if (to < 0 || to >= rows_n) return;
    sel = to;
    row_scroll();
    status();
    voice_delay_say_text_fmt("%s from %s to %s. %s", kind_name(rows[sel].call.kind), rows[sel].call.from, rows[sel].call.to,
                             rows[sel].call.text);
}

/* ---- The receiver: the audio thread reads, the UI takes what it read ---- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool listening;
static selcall_rx_t rx;
static selcall_t waiting[8];
static int waiting_n;

static void heard(const selcall_t *call, void *ctx) {
    (void)ctx;
    if (waiting_n < (int)(sizeof(waiting) / sizeof(*waiting))) waiting[waiting_n++] = *call;
}

static void audio_cb(unsigned n, float *samples) {
    pthread_mutex_lock(&lock);
    if (listening) selcall_rx_audio(&rx, samples, n, heard, NULL);
    pthread_mutex_unlock(&lock);
}

static void listen_again(void) {
    pthread_mutex_lock(&lock);
    memset(&rx, 0, sizeof(rx));
    listening = true;
    pthread_mutex_unlock(&lock);
}

static void listen_stop(void) {
    pthread_mutex_lock(&lock);
    listening = false;
    pthread_mutex_unlock(&lock);
}

/* ---- One worker at a time: a call going out, or the ring of one that came ----
 * Only the UI starts and joins it. */

static enum { IDLE, SENDING, RINGING } work;
static pthread_t worker;
static atomic_bool stop, done;
static selcall_tx_t tx;
static selcall_t tx_call;
static bool tx_ok;
static uint32_t tx_tick;

static bool stopped(void *ctx) {
    (void)ctx;
    return atomic_load(&stop);
}

static void *send_thread(void *arg) {
    /* The tones at their own pitch, with no VFO shift */
    tx_ok = !stopped(NULL) && tx_player_stream(selcall_tx_fill, arg, TX_PLAYER_AUDIO_HZ, tx_player_base_gain_offset(),
                                               stopped, NULL);
    atomic_store(&done, true);
    return NULL;
}

/* Three double rings. The base plays our audio only in its play mode and the
 * receiver is not heard meanwhile; the operator's PTT ends it. */
static void *ring_thread(void *arg) {
    enum { BLOCK = 1024 };
    const unsigned burst = AUDIO_PLAY_RATE * 3 / 10, gap = AUDIO_PLAY_RATE / 5, pause = AUDIO_PLAY_RATE * 6 / 10;
    const unsigned period = 2 * burst + gap + pause;
    static int16_t block[BLOCK];
    bool           headphones = audio_play_bt_begin(), cut = false;

    (void)arg;
    if (!headphones) radio_speaker_play(true);
    for (unsigned at = 0; at < 3 * period; at += BLOCK) {
        cut = stopped(NULL) || radio_get_ptt();
        if (cut) break;
        for (unsigned i = 0; i < BLOCK; i++) {
            unsigned k = (at + i) % period, in = k < burst ? k : k - burst - gap;
            bool     on   = k < burst || (k >= burst + gap && in < burst);
            unsigned edge = on ? LV_MIN(in, burst - 1 - in) : 0;
            float    gain = LV_MIN(1.0f, edge / (AUDIO_PLAY_RATE / 200.0f));
            float    t    = (float)((at + i) % AUDIO_PLAY_RATE) / AUDIO_PLAY_RATE;
            block[i] = (int16_t)(6000 * gain * (sinf(2 * (float)M_PI * 400 * t) + sinf(2 * (float)M_PI * 450 * t)));
        }
        audio_play(block, BLOCK);
    }
    if (cut) audio_play_flush();
    else audio_play_wait();
    if (headphones) audio_play_bt_end();
    else radio_speaker_play(false);
    atomic_store(&done, true);
    return NULL;
}

static void buttons_state(void);

static void status(void) {
    lv_label_set_text(frame.head_right, work == SENDING ? "TX" : "RX");
    if (work == SENDING) {
        lv_label_set_text_fmt(frame.status, "%s to %s from %s, %d s", kind_name(tx_call.kind), tx_call.to, tx_call.from,
                              (int)ceilf(selcall_tx_seconds(&tx)));
    } else if (sel < rows_n && rows[sel].call.text[0]) {
        const row_t *r = &rows[sel];
        lv_label_set_text_fmt(frame.status, "%s %s: %s%s", kind_name(r->call.kind), r->sent ? r->call.to : r->call.from,
                              r->call.text, r->sent || r->call.check_ok ? "" : _("   (received with errors)"));
    } else if (!id_4[0] && !id_6[0]) {
        lv_label_set_text(frame.status, "Set My ID first: 4 or 6 digits.");
    } else if (id_4[0] && id_6[0]) {
        lv_label_set_text_fmt(frame.status, "My IDs: %s and %s. MFK: choose a station, press to call it.", id_4, id_6);
    } else {
        lv_label_set_text_fmt(frame.status, "My ID: %s. MFK: choose a station, press to call it.",
                              id_4[0] ? id_4 : id_6);
    }
    buttons_state();
}

/* The dial held and the digital apps' power limit, for the call only: the voice after it has neither */
static void tx_hold(bool on) {
    main_screen_lock_freq(on);
    main_screen_lock_mode(on);
    main_screen_lock_ab(on);
    main_screen_lock_band(on);
    radio_set_digi_cap(on);
}

static void work_end(void) {
    pthread_join(worker, NULL);
    if (work == SENDING) {
        tx_hold(false);
        app_frame_bar(&frame, -1, 0);
    }
    work = IDLE;
    listen_again();
}

static bool work_start(void *(*thread)(void *), void *arg, int what) {
    atomic_store(&stop, false);
    atomic_store(&done, false);
    listen_stop();
    if (pthread_create(&worker, NULL, thread, arg)) {
        listen_again();
        return false;
    }
    work = what;
    return true;
}

static void work_abort(void) {
    if (work == IDLE) return;
    atomic_store(&stop, true);
    work_end();
}

static void call_send(selcall_kind_t kind, const char *to, const char *text) {
    if (work == RINGING) work_abort();
    if (work == SENDING || tx_player_busy()) {
        msg_update_text_fmt("TX busy");
        return;
    }
    tx_call = (selcall_t){.kind = kind};
    strcpy(tx_call.to, to);
    strcpy(tx_call.from, my_id(to));
    strcpy(tx_call.text, text);
    if (!selcall_tx_start(&tx, &tx_call, preamble_s)) return;
    if (strcmp(last_to, to) || (kind == SELCALL_TELCALL && strcmp(last_phone, text))) {
        strcpy(last_to, to);
        if (kind == SELCALL_TELCALL) strcpy(last_phone, text);
        setup_save();
    }
    voice_mode();
    tx_hold(true);
    if (!work_start(send_thread, &tx, SENDING)) {
        tx_hold(false);
        msg_update_text_fmt("Cannot start TX");
        return;
    }
    tx_tick = lv_tick_get();
    status();
}

/* The symbols of what is more than a call, as they came: most kinds are published nowhere, a real one in here shows
 * what it is like */
static void raw_log(const selcall_t *call) {
    time_t    now = time(NULL);
    struct tm tm;
    char      at[24];
    FILE     *f = fopen(LOG_PATH, "a");

    if (!f) return;
    if (fseek(f, 0, SEEK_END) == 0 && ftell(f) > LOG_MAX) {
        fclose(f);
        rename(LOG_PATH, LOG_PATH ".old");
        f = fopen(LOG_PATH, "a");
        if (!f) return;
    }
    gmtime_r(&now, &tm);
    strftime(at, sizeof(at), "%Y-%m-%d %H:%M:%SZ", &tm);
    fprintf(f, "%s %ld %s, %s to %s, check %s:", at, (long)cparam_i_get(cfg_fg_freq), lsb() ? "LSB" : "USB", call->from,
            call->to, call->check_ok ? "right" : "not known or wrong");
    for (int i = 0; i < call->raw_n; i++) {
        if (call->raw[i] == 255) fputs(" ?", f);
        else fprintf(f, " %d", call->raw[i]);
    }
    fputc('\n', f);
    fclose(f);
}

static void call_came(const selcall_t *call) {
    selcall_match_t match = selcall_match(call->to, my_id(call->to));

    row_add(call, match, false);
    if (call->raw_n) raw_log(call);
    if (match == SELCALL_NOT_MINE) return;
    backlight_notice();
    if (call->kind == SELCALL_BEACON) {
        msg_schedule_long_text_fmt("Selcall: beacon call from %s", call->from);
        if (voice_auto_active()) voice_say_text_fmt("Beacon call from %s", call->from);
        return;     /* it asks the radio, not the operator */
    }
    if (call->kind == SELCALL_TELCALL || call->kind == SELCALL_HANGUP) {    /* and these a telephone line */
        msg_schedule_long_text_fmt(call->kind == SELCALL_TELCALL ? "Selcall: telcall from %s" : "Selcall: %s hangs up",
                                   call->from);
        if (voice_auto_active()) voice_say_text_fmt("%s from %s", kind_name(call->kind), call->from);
        return;
    }
    msg_schedule_long_text_fmt(call->kind == SELCALL_MESSAGE ? "Selcall: message from %s"
                               : match == SELCALL_GROUP      ? "Selcall: group call from %s"
                                                             : "Selcall: %s is calling you",
                               call->from);
    if (voice_auto_active() && call->kind == SELCALL_MESSAGE)
        voice_say_text_fmt("Message from %s. %s", call->from, call->text);
    else if (voice_auto_active()) voice_say_text_fmt("Selcall from %s", call->from);
    else if (work == IDLE && !radio_get_ptt()) work_start(ring_thread, NULL, RINGING);
}

/* ---- Typing an ID, and what goes with it ---- */

static selcall_kind_t typed_kind;
static char typed_to[SELCALL_ID_LEN];   /* not "": its number or message is asked next */

static void focus(void) {
    lv_group_add_obj(keyboard_group, dialog.obj);
    lv_group_focus_obj(dialog.obj);
    lv_group_set_editing(keyboard_group, true);
}

static bool text_cancel(void) {
    typed_to[0] = 0;
    return true;
}

static void ask(textarea_window_cb_t ok, const char *title, const char *text, bool digits, int max) {
    if (editing || textarea_window_is_open()) return;
    editing = true;
    lv_group_remove_obj(dialog.obj);
    textarea_window_open_w_label(ok, text_cancel, title);
    if (digits) textarea_window_digits();
    lv_textarea_set_max_length(textarea_window_text(), (uint32_t)max);
    if (text[0]) textarea_window_set(text);
}

static bool typed_id(char id[SELCALL_ID_LEN]) {
    const char *text = textarea_window_get();

    if (!text || !selcall_id_digits(text)) {
        msg_update_text_fmt("An ID has 4 or 6 digits");
        return false;
    }
    strcpy(id, text);
    return true;
}

static bool to_ok(void) {
    char to[SELCALL_ID_LEN];

    if (!typed_id(to)) return false;
    if (!my_id(to)[0]) {
        msg_update_text_fmt("Set a %d digit My ID to call this one", selcall_id_digits(to));
        return false;
    }
    if (typed_kind == SELCALL_MESSAGE && selcall_id_digits(to) != 4) {
        msg_update_text_fmt("Messages go to 4 digit IDs only");
        return false;
    }
    if (typed_kind == SELCALL_MESSAGE || typed_kind == SELCALL_TELCALL) strcpy(typed_to, to);
    else call_send(typed_kind, to, "");
    return true;
}

static bool text_ok(void) {
    const char *text = textarea_window_get();
    selcall_t   call = {.kind = typed_kind};
    uint8_t     symbols[SELCALL_MAX_SYMBOLS];

    snprintf(call.text, sizeof(call.text), "%s", text ? text : "");
    strcpy(call.to, typed_to);
    strcpy(call.from, my_id(typed_to));
    if (!text || strlen(text) > SELCALL_TEXT_MAX || !selcall_encode(&call, symbols)) {
        msg_update_text_fmt(typed_kind == SELCALL_TELCALL ? "A number has 1 to 16 digits" : "1 to 64 plain characters");
        return false;
    }
    typed_to[0] = 0;
    call_send(call.kind, call.to, call.text);
    return true;
}

static void ask_text(void) {
    bool phone = typed_kind == SELCALL_TELCALL;
    ask(text_ok, phone ? "Number: " : "Message: ", phone ? last_phone : "", phone, phone ? SELCALL_PHONE_MAX : SELCALL_TEXT_MAX);
}

static bool my_ok(void) {
    char id[SELCALL_ID_LEN];

    if (!typed_id(id)) return false;
    strcpy(selcall_id_digits(id) == 6 ? id_6 : id_4, id);
    setup_save();
    status();
    return true;
}

static void ask_to(selcall_kind_t kind, const char *to) {
    static const char *const titles[] = {[SELCALL_CALL] = "Call: ", [SELCALL_BEACON] = "Beacon to: ",
                                         [SELCALL_TELCALL] = "Telcall to: ", [SELCALL_HANGUP] = "Hangup to: ",
                                         [SELCALL_MESSAGE] = "Message to: "};
    if (work == SENDING) return;
    if (!id_4[0] && !id_6[0]) {
        msg_update_text_fmt("Set My ID first");
        return;
    }
    typed_kind = kind;
    typed_to[0] = 0;
    ask(to_ok, titles[kind], to, true, SELCALL_ID_LEN - 1);
}

/* ---- The buttons ---- */

/* A button on each page: what goes on is what there is to stop */
static const char *call_label(void) {
    return work == IDLE ? "Call" : "Stop";
}

static const char *hangup_label(void) {
    return work == IDLE ? "Hangup" : "Stop";
}

static void call_press(button_data_t *b) {
    (void)b;
    if (work == IDLE) ask_to(SELCALL_CALL, last_to);
    else atomic_store(&stop, true);
}

static void hangup_press(button_data_t *b) {
    (void)b;
    if (work == IDLE) ask_to(SELCALL_HANGUP, last_to);
    else atomic_store(&stop, true);
}

static void telcall_press(button_data_t *b) {
    (void)b;
    ask_to(SELCALL_TELCALL, last_to);
}

static void message_press(button_data_t *b) {
    (void)b;
    ask_to(SELCALL_MESSAGE, last_to);
}

static void beacon_press(button_data_t *b) {
    (void)b;
    ask_to(SELCALL_BEACON, last_to);
}

static const char *side_label(void) {
    return lsb() ? "Sideband:\nLSB" : "Sideband:\nUSB";
}

static void side_press(button_data_t *b) {
    if (work == SENDING) return;
    cparam_i_set(cfg_cur_mode, lsb() ? radio_mode_usb : radio_mode_lsb);
    if (work == IDLE) listen_again();
    buttons_refresh(b);
}

static void id_press(button_data_t *b) {
    (void)b;
    if (work != SENDING) ask(my_ok, "My ID: ", id_4[0] ? id_4 : id_6, true, SELCALL_ID_LEN - 1);
}

static const char *preamble_label(void) {
    static char text[24];
    snprintf(text, sizeof(text), "%s:\n%u s", _("Preamble"), preamble_s);
    return text;
}

static void preamble_press(button_data_t *b) {
    size_t i = 0, n = sizeof(preambles) / sizeof(*preambles);

    while (i < n && preambles[i] != preamble_s) i++;
    preamble_s = preambles[(i + 1) % n];
    setup_save();
    buttons_refresh(b);
}

static button_data_t call_btn = {.type = BTN_TEXT_FN, .label_fn = call_label, .press = call_press};
static button_data_t beacon_btn = {.type = BTN_TEXT, .label = "Beacon", .press = beacon_press};
static button_data_t side_btn = {.type = BTN_TEXT_FN, .label_fn = side_label, .press = side_press};
static button_data_t id_btn = {.type = BTN_TEXT, .label = "My ID", .press = id_press};
static button_data_t preamble_btn = {.type = BTN_TEXT_FN, .label_fn = preamble_label, .press = preamble_press};
static button_data_t telcall_btn = {.type = BTN_TEXT, .label = "Telcall", .press = telcall_press};
static button_data_t message_btn = {.type = BTN_TEXT, .label = "Message", .press = message_press};
static button_data_t hangup_btn = {.type = BTN_TEXT_FN, .label_fn = hangup_label, .press = hangup_press};
static buttons_page_t page_1, page_2;
static button_data_t page_1_btn = {.type = BTN_TEXT, .label = "(Selcall 1:2)", .press = button_next_page_cb,
                                   .hold = button_prev_page_cb, .next = &page_2, .prev = &page_2};
static button_data_t page_2_btn = {.type = BTN_TEXT, .label = "(Selcall 2:2)", .press = button_next_page_cb,
                                   .hold = button_prev_page_cb, .next = &page_1, .prev = &page_1};
static buttons_page_t page_1 = {{&page_1_btn, &call_btn, &beacon_btn, &telcall_btn, &message_btn}};
static buttons_page_t page_2 = {{&page_2_btn, &hangup_btn, &side_btn, &id_btn, &preamble_btn}};

static void buttons_state(void) {
    buttons_refresh(&call_btn);
    buttons_refresh(&hangup_btn);
    buttons_disabled(&telcall_btn, work == SENDING);
    buttons_disabled(&message_btn, work == SENDING);
    buttons_disabled(&beacon_btn, work == SENDING);
    buttons_disabled(&id_btn, work == SENDING);
    buttons_disabled(&side_btn, work == SENDING);
}

/* ---- The window ---- */

static bool side_shown;     /* LSB on the button: the SSB key and the band keys change it too */

static void refresh(lv_timer_t *t) {
    selcall_t calls[sizeof(waiting) / sizeof(*waiting)];
    int       n;

    (void)t;
    if (work != SENDING) voice_mode();
    if (side_shown != lsb()) {
        side_shown = !side_shown;
        buttons_refresh(&side_btn);
    }
    if (editing && !textarea_window_is_open()) {
        editing = false;
        focus();
        if (typed_to[0]) ask_text();
    }
    if (work == SENDING) {
        float all = selcall_tx_seconds(&tx) * 1000;
        app_frame_bar(&frame, LV_MIN(1000, (int)(lv_tick_elaps(tx_tick) * 1000 / all)), theme_hex(TC_accent));
    }
    if (work != IDLE && atomic_load(&done)) {
        bool was_sending = work == SENDING;
        work_end();
        if (was_sending && tx_ok) row_add(&tx_call, SELCALL_NOT_MINE, true);
        else if (was_sending) msg_update_text_fmt("TX stopped");
        status();
    }

    pthread_mutex_lock(&lock);
    n = waiting_n;
    memcpy(calls, waiting, sizeof(calls));
    waiting_n = 0;
    pthread_mutex_unlock(&lock);
    for (int i = 0; i < n; i++) call_came(&calls[i]);
    if (n) status();
}

static void call_back(void) {
    if (sel >= rows_n) return;
    ask_to(SELCALL_CALL, rows[sel].sent ? rows[sel].call.to : rows[sel].call.from);
}

static void key_cb(lv_event_t *e) {
    switch (*(uint32_t *)lv_event_get_param(e)) {
        case LV_KEY_ESC: dialog_destruct(); break;
        case LV_KEY_UP:
        case LV_KEY_LEFT: row_step(-1); break;
        case LV_KEY_DOWN:
        case LV_KEY_RIGHT: row_step(1); break;
        case LV_KEY_ENTER: call_back(); break;
        case KEY_VOL_LEFT_EDIT:
        case KEY_VOL_LEFT_SELECT: radio_change_vol(-1); break;
        case KEY_VOL_RIGHT_EDIT:
        case KEY_VOL_RIGHT_SELECT: radio_change_vol(1); break;
    }
}

/* The MFK's press: the encoder sends a click, not Enter */
static void click_cb(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_get_act();

    (void)e;
    if (indev && lv_indev_get_type(indev) == LV_INDEV_TYPE_ENCODER) call_back();
}

/* A touch chooses a row; the one chosen already is called back */
static void tap_cb(lv_event_t *e) {
    uint16_t row = LV_TABLE_CELL_NONE, col;

    (void)e;
    lv_table_get_selected_cell(table, &row, &col);
    if (row >= rows_n) return;
    if (row == sel) call_back();
    sel = row;
    lv_obj_invalidate(table);
}

static void table_create(void) {
    static const lv_coord_t widths[COLS] = {125, 125, 185, 175, NOTE_W};

    table = lv_table_create(dialog.obj);
    lv_obj_remove_style(table, NULL, LV_STATE_ANY | LV_PART_MAIN);
    app_frame_body(table);
    lv_obj_set_style_bg_color(table, TC(panel), LV_PART_ITEMS);
    lv_obj_set_style_text_font(table, &sony_24, LV_PART_ITEMS);
    lv_obj_set_style_text_color(table, TC(text), LV_PART_ITEMS);
    lv_obj_set_style_pad_ver(table, 5, LV_PART_ITEMS);
    lv_obj_set_style_pad_hor(table, PAD, LV_PART_ITEMS);
    lv_obj_set_style_border_width(table, 0, LV_PART_ITEMS);
    lv_table_set_col_cnt(table, COLS);
    for (uint16_t c = 0; c < COLS; c++) lv_table_set_col_width(table, c, widths[c]);
    lv_obj_add_event_cb(table, row_draw, LV_EVENT_DRAW_PART_BEGIN, NULL);
    lv_obj_add_event_cb(table, tap_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_flag(table, LV_OBJ_FLAG_HIDDEN);

    empty = lv_label_create(dialog.obj);
    app_frame_body(empty);
    lv_obj_set_style_text_font(empty, &sony_24, 0);
    lv_obj_set_style_text_color(empty, TC(text_dim), 0);
    lv_obj_set_style_pad_all(empty, 12, 0);
    lv_label_set_text(empty, "No calls yet");
}

static void construct_cb(lv_obj_t *parent) {
    voice_mode();
    side_shown = lsb();
    dsp_set_waterfall_enabled(false);
    dsp_set_spectrum_enabled(false);
    setup_read();

    dialog.obj = dialog_init(parent);
    app_frame_create(&frame, dialog.obj);
    lv_label_set_text(frame.head_left, "Selcall    CCIR 493-4");
    table_create();
    lv_obj_add_event_cb(dialog.obj, key_cb, LV_EVENT_KEY, NULL);
    lv_obj_add_event_cb(dialog.obj, click_cb, LV_EVENT_CLICKED, NULL);
    voice_focus_quiet(dialog.obj);

    sel  = 0;
    work = IDLE;
    typed_to[0] = 0;
    lv_label_set_recolor(frame.status, false);      /* a # in a message is a # */
    buttons_load_page(&page_1);
    status();
    rows_show();    /* those from before, this run of the radio */
    focus();

    waiting_n = 0;
    listen_again();
    timer = lv_timer_create(refresh, 50, NULL);
}

static void destruct_cb(void) {
    lv_timer_del(timer);
    if (editing) textarea_window_close();
    editing = false;
    work_abort();
    listen_stop();

    dsp_set_waterfall_enabled(true);
    dsp_set_spectrum_enabled(true);
}

static dialog_t dialog = {
    .construct_cb = construct_cb,
    .destruct_cb = destruct_cb,
    .audio_cb = audio_cb,
};
