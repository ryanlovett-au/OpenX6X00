// SPDX-License-Identifier: LGPL-2.1-or-later
//
// The real Selcall window and codec on LVGL, with a stand-in radio: what is
// sent is kept, what is heard is made here. Writes screenshots to argv[1].
#include "board.h"
#undef BOARD_DATA
#define BOARD_DATA "build"
#include "dialog_selcall.c"

#include <assert.h>
#include <stdarg.h>
#include <unistd.h>

uint32_t    lv_tick_mono_now = 1000;
lv_group_t *keyboard_group;
ComputedParamInt *cfg_cur_mode = (ComputedParamInt *)1, *cfg_fg_freq = (ComputedParamInt *)2;
int         buttons_h = BUTTONS_H_MAX;

/* ---- The radio's side ---- */

static bool        locked, closed, ptt, keyed, speaks;
static atomic_int  rings, ring_blocks, sent_samples;
static atomic_bool hold_tx;
static selcall_rx_t other;      /* another station, listening to us */
static selcall_t    other_heard;
static atomic_int   other_calls;
static char         message[128], spoken[128];

static void other_cb(const selcall_t *c, void *ctx) {
    (void)ctx;
    other_heard = *c;
    other_calls++;
}
bool tx_player_stream(tx_fill_fn_t fill, void *ctx, int32_t hz, float gain, tx_abort_fn_t abort_fn, void *arg) {
    int16_t buf[1024];
    size_t  n;
    (void)gain;
    assert(hz == TX_PLAYER_AUDIO_HZ && locked);
    keyed = true;
    memset(&other, 0, sizeof(other));
    while ((n = fill(buf, 1024, ctx))) {
        float  a[256];
        for (size_t i = 0; i < n / 4; i++) a[i] = buf[4 * i] / 32768.0f;
        selcall_rx_audio(&other, a, n / 4, other_cb, NULL);
        sent_samples += (int)n;
        while (atomic_load(&hold_tx) && !abort_fn(arg)) usleep(1000);
        if (abort_fn(arg)) return keyed = false;
    }
    float quiet[256] = {0};
    for (int i = 0; i < 20; i++) selcall_rx_audio(&other, quiet, 256, other_cb, NULL);
    keyed = false;
    return true;
}
float tx_player_base_gain_offset(void) { return 0; }
bool tx_player_busy(void) { return false; }
bool radio_get_ptt(void) { return ptt; }
uint16_t radio_change_vol(int16_t v) { return (uint16_t)v; }
void radio_speaker_play(bool on) { rings += on; assert(!keyed); }
bool audio_play_bt_begin(void) { return false; }
void audio_play_bt_end(void) {}
void audio_play_wait(void) {}
void audio_play_flush(void) {}
int audio_play(int16_t *b, size_t n) { (void)b; (void)n; ring_blocks++; usleep(4000); return 0; }
void main_screen_lock_freq(bool on) { locked = on; }
static bool mode_held, ab_held, band_held;
void main_screen_lock_mode(bool on) { mode_held = on; }
void main_screen_lock_ab(bool on) { ab_held = on; }
void main_screen_lock_band(bool on) { band_held = on; }
void dsp_set_waterfall_enabled(bool on) { (void)on; }
void dsp_set_spectrum_enabled(bool on) { (void)on; }
static int32_t mode = radio_mode_usb;
void cparam_i_set(ComputedParamInt *p, int32_t v) { assert(p == cfg_cur_mode); mode = v; }   /* never the dial */
static bool digi_cap;
void radio_set_digi_cap(bool on) { digi_cap = on; }
static int32_t freq = 7045000;
int32_t cparam_i_get(const ComputedParamInt *p) { return p == cfg_cur_mode ? mode : freq; }
int32_t cfg_default_mode(int32_t hz) { return hz < 10000000 ? radio_mode_lsb : radio_mode_usb; }
void backlight_notice(void) {}
void dialog_destruct(void) { closed = true; }
void buttons_load_page(buttons_page_t *p) { (void)p; }
void buttons_refresh(button_data_t *b) { (void)b; }
void button_next_page_cb(button_data_t *b) { (void)b; }
void button_prev_page_cb(button_data_t *b) { (void)b; }
void buttons_disabled(button_data_t *b, bool v) { b->disabled = v; }
const char *i18n_tr(const char *s) { return s; }
void voice_focus_quiet(lv_obj_t *o) { (void)o; }
bool voice_auto_active(void) { return speaks; }
#define SAY(name, to)                            \
    void name(const char *fmt, ...) {            \
        va_list ap;                              \
        va_start(ap, fmt);                       \
        vsnprintf(to, sizeof(to), fmt, ap);      \
        va_end(ap);                              \
    }
SAY(msg_update_text_fmt, message)
SAY(msg_schedule_long_text_fmt, message)
SAY(voice_say_text_fmt, spoken)
SAY(voice_delay_say_text_fmt, spoken)
uint32_t theme_hex(theme_color_t c) {
    switch (c) {
        case TC_sel_bg: return 0x554828;
        case TC_near_bg: return 0x1d3a55;
        case TC_text:
        case TC_sel_text: return 0xe0e5eb;
        case TC_text_head: return 0xffcc33;
        case TC_text_dim: return 0x929aa3;
        case TC_accent: return 0xddbb66;
        default: return 0x101820;
    }
}
lv_obj_t *dialog_init(lv_obj_t *parent) {
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, DIALOG_W, DIALOG_H);
    lv_obj_set_pos(o, 0, DIALOG_Y);
    return o;
}

/* ---- The box an ID is typed in ---- */

static bool                 box_open;
static char                 box_text[32], box_title[32];
static textarea_window_cb_t box_ok;
static lv_obj_t            *box_field;
lv_obj_t *textarea_window_open_w_label(textarea_window_cb_t ok, textarea_window_cb_t cancel, const char *title) {
    (void)cancel;
    box_open = true;
    box_ok   = ok;
    box_text[0] = 0;
    snprintf(box_title, sizeof(box_title), "%s", title);
    return NULL;
}
void textarea_window_digits(void) {}
void textarea_window_close(void) { box_open = false; }
bool textarea_window_is_open(void) { return box_open; }
const char *textarea_window_get(void) { return box_text; }
void textarea_window_set(const char *s) { snprintf(box_text, sizeof(box_text), "%s", s); }
lv_obj_t *textarea_window_text(void) { return box_field; }

/* ---- The test ---- */

static lv_color_t pixels[800 * 480], buffer[800 * 480];
static const char *dir;

static void flush(lv_disp_drv_t *d, const lv_area_t *a, lv_color_t *src) {
    int w = a->x2 - a->x1 + 1;
    for (int y = a->y1; y <= a->y2; y++) memcpy(pixels + y * 800 + a->x1, src + (y - a->y1) * w, (size_t)w * sizeof(*src));
    lv_disp_flush_ready(d);
}
static void snapshot(const char *name) {
    char path[1024];
    lv_refr_now(NULL);
    snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    assert(f);
    fprintf(f, "P6\n800 480\n255\n");
    for (int i = 0; i < 800 * 480; i++) {
        uint32_t c = lv_color_to32(pixels[i]);
        fputc(c >> 16, f);
        fputc(c >> 8, f);
        fputc((int)c, f);
    }
    fclose(f);
}
static void run(int ms) {
    for (; ms > 0; ms -= 10) {
        lv_tick_mono_now += 10;
        lv_timer_handler();
        usleep(500);
    }
}
/* As on the main screen: the operator's own dial, mode and power */
static bool voice(void) {
    return !locked && !mode_held && !ab_held && !band_held && !digi_cap &&
           (mode == radio_mode_usb || mode == radio_mode_lsb);
}
static void settle(void) {
    for (int i = 0; i < 2000 && work != IDLE; i++) run(50);
    assert(work == IDLE && voice());
    run(100);
}
static bool type(const char *id) {
    assert(box_open);
    textarea_window_set(id);
    if (!box_ok()) return false;
    box_open = false;
    run(100);
    return true;
}
static void press(button_data_t *b) {
    assert(!b->disabled);
    b->press(b);
}
static void key(uint32_t k) { lv_event_send(dialog.obj, LV_EVENT_KEY, &k); }

/* A call on the air, as the audio thread has it */
static void hear_text(selcall_kind_t kind, const char *to, const char *from, const char *text) {
    selcall_t    c = {.kind = kind};
    selcall_tx_t t;
    int16_t      buf[1024];
    float        a[256];
    size_t       n;

    strcpy(c.to, to);
    strcpy(c.from, from);
    strcpy(c.text, text);
    assert(selcall_tx_start(&t, &c, 2));
    while ((n = selcall_tx_fill(buf, 1024, &t))) {
        for (size_t i = 0; i < n / 4; i++) a[i] = buf[4 * i] / 65536.0f;
        dialog.audio_cb((unsigned)(n / 4), a);
    }
    memset(a, 0, sizeof(a));
    for (int i = 0; i < 20; i++) dialog.audio_cb(256, a);
    run(60);
}
static void hear(selcall_kind_t kind, const char *to, const char *from) { hear_text(kind, to, from, ""); }

int main(int argc, char **argv) {
    static lv_disp_draw_buf_t buf;
    static lv_disp_drv_t      driver;

    assert(argc == 2);
    dir = argv[1];
    remove(SETUP_PATH);
    remove(LOG_PATH);
    setenv("TZ", "UTC", 1);
    lv_init();
    keyboard_group = lv_group_create();
    lv_disp_draw_buf_init(&buf, buffer, NULL, 800 * 480);
    lv_disp_drv_init(&driver);
    driver.hor_res  = 800;
    driver.ver_res  = 480;
    driver.draw_buf = &buf;
    driver.flush_cb = flush;
    lv_disp_drv_register(&driver);
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_hex(0x101820), 0);
    box_field = lv_textarea_create(lv_scr_act());
    lv_obj_add_flag(box_field, LV_OBJ_FLAG_HIDDEN);

    construct_cb(lv_scr_act());
    run(100);
    snapshot("1-first");
    assert(mode == radio_mode_usb && voice() && !strcmp(call_label(), "Call"));
    press(&call_btn);
    assert(!box_open && strstr(message, "My ID"));
    press(&id_btn);
    assert(!type("12") && !type("12345") && type("5022"));
    press(&call_btn);
    assert(!type("123456"));    /* no 6 digit ID of mine yet */
    assert(strstr(message, "6 digit") && !sent_samples);
    assert(type("1234"));
    settle();
    assert(other_calls == 1 && other_heard.kind == SELCALL_CALL);
    assert(!strcmp(other_heard.to, "1234") && !strcmp(other_heard.from, "5022"));
    assert(rows_n == 1 && rows[0].sent && sent_samples == 44100 * 9);
    puts("4 digit ID set, 1234 called, and heard by another station OK");

    press(&id_btn);
    assert(type("502212"));
    assert(!strcmp(id_4, "5022") && !strcmp(id_6, "502212"));
    press(&beacon_btn);
    assert(!strcmp(box_text, "1234") && type("654321"));
    settle();
    assert(other_calls == 2 && other_heard.kind == SELCALL_BEACON);
    assert(!strcmp(other_heard.to, "654321") && !strcmp(other_heard.from, "502212"));
    puts("6 digit beacon from the 6 digit ID OK");

    atomic_store(&hold_tx, true);
    press(&call_btn);
    assert(type("1234"));
    run(3000);
    assert(work == SENDING && !strcmp(call_label(), "Stop") && beacon_btn.disabled && side_btn.disabled);
    assert(locked && mode_held && ab_held && band_held && digi_cap);    /* data while the tones go out */
    hear(SELCALL_CALL, "5022", "7777");     /* our own transmission is not listened to */
    snapshot("2-sending");
    press(&call_btn);
    settle();
    atomic_store(&hold_tx, false);
    assert(rows_n == 2 && other_calls == 2 && strstr(message, "stopped"));
    puts("Stop ends a transmission, nothing heard meanwhile OK");

    hear(SELCALL_CALL, "3602", "3701");
    assert(rows_n == 3 && rows[0].match == SELCALL_NOT_MINE && work == IDLE && !rings);
    hear(SELCALL_BEACON, "5022", "0699");
    assert(rows_n == 4 && strstr(message, "beacon call from 0699") && work == IDLE && !rings);
    hear(SELCALL_CALL, "402000", "123456");
    assert(rows_n == 5 && rows[0].match == SELCALL_NOT_MINE);
    hear(SELCALL_CALL, "5022", "0601");
    assert(rows_n == 6 && rows[0].match == SELCALL_MINE && strstr(message, "0601 is calling you"));
    assert(work == RINGING);
    run(50);
    snapshot("3-called");
    ptt = true;
    settle();
    assert(rings == 1 && ring_blocks < 100);
    ptt = false;
    assert(!strcmp(call_label(), "Call"));
    puts("Calls for others, a beacon, a call for me: one ring, ended by the PTT OK");

    hear(SELCALL_CALL, "502200", "123456");
    assert(rows[0].match == SELCALL_GROUP && work == RINGING);
    settle();
    assert(rings == 2 && ring_blocks > 180);
    hear(SELCALL_CALL, "5022", "0601");
    assert(rows_n == 8 && work == RINGING);
    key(LV_KEY_ENTER);      /* the caller's own ID is in the box */
    assert(!strcmp(box_text, "0601") && type("0601"));
    settle();
    assert(other_calls == 3 && !strcmp(other_heard.to, "0601") && rows_n == 9);
    puts("Group call, and calling back while it rings OK");

    press(&side_btn);
    assert(mode == radio_mode_lsb && !strcmp(side_label(), "Sideband:\nLSB"));
    hear(SELCALL_CALL, "5022", "7045");
    assert(rows_n == 10 && work == RINGING);
    press(&call_btn);       /* Stop: the ring */
    settle();
    press(&side_btn);
    assert(mode == radio_mode_usb);
    mode = radio_mode_cw;
    press(&side_btn);
    assert(mode == radio_mode_lsb);
    puts("LSB and USB, Stop for the ring OK");

    speaks = true;
    hear(SELCALL_CALL, "5022", "0601");
    assert(work == IDLE && !strcmp(spoken, "Selcall from 0601"));
    speaks = false;

    /* Telcall, message and hangup, sent and heard */
    press(&side_btn);
    press(&telcall_btn);
    assert(!strcmp(box_title, "Telcall to: ") && type("0601"));
    assert(box_open && !strcmp(box_title, "Number: ") && !box_text[0]);
    assert(!type("") && type("0412345678"));
    settle();
    assert(other_heard.kind == SELCALL_TELCALL && !strcmp(other_heard.to, "0601") && !strcmp(other_heard.text, "0412345678"));
    press(&telcall_btn);
    assert(type("654321") && !strcmp(box_text, "0412345678"));      /* the last number */
    box_open = false;
    text_cancel();          /* ESC */
    run(100);
    assert(!box_open && work == IDLE && other_heard.to[0] == '0');

    press(&message_btn);
    assert(!type("654321") && strstr(message, "4 digit") && type("0601"));
    assert(!strcmp(box_title, "Message: ") && !type("caf\xc3\xa9") && type("At camp #2, 100% OK"));
    settle();
    assert(other_heard.kind == SELCALL_MESSAGE && !strcmp(other_heard.text, "At camp #2, 100% OK") && other_heard.check_ok);
    press(&hangup_btn);
    assert(!strcmp(hangup_label(), "Hangup") && type("0601"));
    settle();
    assert(other_heard.kind == SELCALL_HANGUP);
    puts("Telcall, message and hangup sent, and read by another station OK");

    sel = 0;
    int rang = rings;
    hear_text(SELCALL_TELCALL, "5022", "0601", "0898765432");
    assert(rows[0].call.kind == SELCALL_TELCALL && strstr(message, "telcall from 0601") && work == IDLE && rings == rang);
    hear(SELCALL_HANGUP, "5022", "0601");
    assert(rows[0].call.kind == SELCALL_HANGUP && strstr(message, "0601 hangs up") && work == IDLE);
    hear_text(SELCALL_MESSAGE, "5022", "0601", "Water at the bore, track is open to the north from today. 73");
    assert(rows[0].call.kind == SELCALL_MESSAGE && strstr(message, "message from 0601") && work == RINGING);
    assert(strstr(lv_label_get_text(frame.status), "0601: Water at the bore, track is open to the north from today. 73"));
    snapshot("5-message");
    settle();
    assert(rings == rang + 1);
    hear_text(SELCALL_MESSAGE, "3602", "3701", "Not for us");
    assert(rows[0].match == SELCALL_NOT_MINE && work == IDLE);

    FILE *log = fopen(LOG_PATH, "r");
    char  line[1024];
    int   lines = 0;
    assert(log);
    while (fgets(line, sizeof(line), log))
        if (!lines++) assert(strstr(line, " 7045000 ") && strstr(line, "0601 to 5022, check right: 120 120 50 120 22 120 100 "));
    fclose(log);
    assert(lines == 4);
    puts("The same heard: shown, a ring for the message only, and the symbols logged OK");

    unsigned was = preamble_s;
    press(&preamble_btn);
    assert(was == 6 && preamble_s == 20 && !strcmp(preamble_label(), "Preamble:\n20 s"));
    for (int i = 0; i < 60; i++) {
        row_add(&rows[0].call, SELCALL_NOT_MINE, false);
        key(LV_KEY_RIGHT);
    }
    assert(rows_n == ROWS && sel == ROWS - 1);
    lv_obj_update_layout(table);
    int top = sel * ((lv_table_t *)table)->row_h[0] - lv_obj_get_scroll_y(table);
    assert(top >= 0 && top < lv_obj_get_height(table));     /* the one chosen is in view */
    snapshot("4-full");

    atomic_store(&hold_tx, true);
    press(&call_btn);
    assert(type("1234"));
    run(100);
    assert(work == SENDING);
    destruct_cb();          /* closed while sending */
    assert(work == IDLE && !keyed && voice());
    lv_obj_del(dialog.obj);
    atomic_store(&hold_tx, false);
    mode = radio_mode_lsb;
    construct_cb(lv_scr_act());
    assert(mode == radio_mode_lsb);     /* opened on an LSB channel */
    assert(!strcmp(id_4, "5022") && !strcmp(id_6, "502212") && !strcmp(last_to, "1234") && preamble_s == 20);
    assert(!strcmp(last_phone, "0412345678"));
    /* The band, SSB and mode keys change the radio under the window */
    freq = 14200000;
    mode = radio_mode_usb;
    run(100);
    assert(!side_shown && mode == radio_mode_usb && !strcmp(side_label(), "Sideband:\nUSB"));
    mode = radio_mode_lsb_dig;
    run(100);
    assert(side_shown && mode == radio_mode_lsb);
    mode = radio_mode_cw;       /* a band's CW: its own sideband */
    run(100);
    assert(!side_shown && mode == radio_mode_usb);
    freq = 7045000;
    mode = radio_mode_am;
    run(100);
    assert(side_shown && mode == radio_mode_lsb && voice());
    puts("The main VFO's keys, voice between the calls, data only in them OK");
    key(LV_KEY_ESC);
    assert(closed);
    destruct_cb();
    assert(freq == 7045000 && mode == radio_mode_lsb && voice());   /* the radio is left where it is */
    puts("Spoken call, full list, close while sending, settings kept OK");
}
