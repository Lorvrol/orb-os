#include "alarm_clock.h"
#include "config.h"
#include "knob.h"
#include <lvgl.h>
#include <stdio.h>
#include <string.h>

// Implemented by the host: main.cpp on the device (NVS, speaker, panel brightness) and
// sim_main.cpp on the desktop (memory only, silent).
extern void host_alarm_load(alarm_clock::Settings *out);
extern void host_alarm_save(const alarm_clock::Settings &s);
extern void host_alarm_sound(int pct);   // play the wake-up tune once, at pct (0..100)
extern void host_alarm_silence();        // stop it mid-phrase
extern void host_alarm_wake();           // screen on at full brightness, idle clock reset

namespace {

using alarm_clock::Settings;

Settings s_cfg;

// What the alarm is doing.
bool     s_ringing      = false;
uint32_t s_ringStartMs  = 0;
uint32_t s_nextPhraseMs = 0;
uint32_t s_nextWakeMs   = 0;
uint32_t s_snoozeUntil  = 0;      // lv_tick_get() deadline, 0 = not snoozing
bool     s_snoozed      = false;
uint32_t s_noteUntil    = 0;      // the short "snoozing" / "alarm off" note, 0 = none
long     s_lastFiredKey = -1;     // the minute it last went off, so it fires once

// The knob, while ringing. A press only ARMS: the switch reports on the way down, and the
// same push might turn into a hold, so the snooze waits for the release.
bool     s_pressArmed   = false;
bool     s_ownHold      = false;

struct tm s_now = {};
bool      s_haveNow = false;

// The page.
lv_obj_t *s_root  = nullptr;
lv_obj_t *s_sun   = nullptr;
lv_obj_t *s_title = nullptr;
lv_obj_t *s_time  = nullptr;
lv_obj_t *s_hint  = nullptr;
lv_obj_t *s_arc   = nullptr;

constexpr uint32_t HOLD_TO_STOP_MS = 2000;
constexpr uint32_t PHRASE_EVERY_MS = 3000;    // the tune is ~1.5 s, then a breath
constexpr uint32_t RAMP_MS         = 60000;   // gentle to full over the first minute
constexpr uint32_t NOTE_MS         = 3000;
constexpr int      SUN_D           = 120;

uint32_t now_ms() { return lv_tick_get(); }
bool reached(uint32_t deadline) { return (int32_t)(now_ms() - deadline) >= 0; }

void clamp_cfg(Settings &c) {
    if (c.hour < 0 || c.hour > 23)     c.hour = 7;
    if (c.minute < 0 || c.minute > 59) c.minute = 0;
    if (c.days < 0 || c.days >= alarm_clock::DAYS_COUNT) c.days = alarm_clock::DAYS_EVERY;
    if (c.volume < 0)   c.volume = 0;
    if (c.volume > 100) c.volume = 100;
}

void save() { clamp_cfg(s_cfg); host_alarm_save(s_cfg); }

bool rings_today(int wday) {
    switch (s_cfg.days) {
        case alarm_clock::DAYS_WEEKDAYS: return wday >= 1 && wday <= 5;
        case alarm_clock::DAYS_WEEKENDS: return wday == 0 || wday == 6;
        default:                         return true;
    }
}

// ---- the page ---------------------------------------------------------------------------

void sun_anim_cb(void *obj, int32_t v) {
    lv_obj_set_size((lv_obj_t *)obj, (lv_coord_t)v, (lv_coord_t)v);
    lv_obj_align((lv_obj_t *)obj, LV_ALIGN_CENTER, 0, -112);
}

void build_page() {
    if (s_root) return;
    s_root = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_root);
    lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
    lv_obj_center(s_root);
    lv_obj_clear_flag(s_root, (lv_obj_flag_t)(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    // A sunrise: warm yellow at the top melting into orange.
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(0xFFD45C), 0);
    lv_obj_set_style_bg_grad_color(s_root, lv_color_hex(0xFF7A45), 0);
    lv_obj_set_style_bg_grad_dir(s_root, LV_GRAD_DIR_VER, 0);

    s_sun = lv_obj_create(s_root);
    lv_obj_remove_style_all(s_sun);
    lv_obj_set_style_radius(s_sun, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_sun, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(s_sun, lv_color_hex(0xFFF6C2), 0);
    lv_obj_set_style_shadow_color(s_sun, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_shadow_width(s_sun, 50, 0);
    lv_obj_set_style_shadow_spread(s_sun, 6, 0);
    lv_obj_set_style_shadow_opa(s_sun, LV_OPA_70, 0);
    sun_anim_cb(s_sun, SUN_D);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_sun);
    lv_anim_set_exec_cb(&a, sun_anim_cb);
    lv_anim_set_values(&a, SUN_D - 16, SUN_D + 16);
    lv_anim_set_time(&a, 900);
    lv_anim_set_playback_time(&a, 900);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);

    const lv_color_t ink = lv_color_hex(0x2B1B4A);   // deep purple, readable on both ends of the gradient
    s_title = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_title, &lv_font_montserrat_36, 0);
    lv_obj_set_style_text_color(s_title, ink, 0);
    lv_obj_set_style_text_align(s_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_title, "Good morning!");
    lv_obj_align(s_title, LV_ALIGN_CENTER, 0, -8);

    s_time = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_time, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_time, ink, 0);
    lv_obj_set_style_text_align(s_time, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_time, "");
    lv_obj_align(s_time, LV_ALIGN_CENTER, 0, 50);

    s_hint = lv_label_create(s_root);
    lv_obj_set_style_text_font(s_hint, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(s_hint, ink, 0);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(s_hint, 6, 0);
    char hint[64];
    snprintf(hint, sizeof(hint), "Press: %d more minutes\nHold: alarm off", ALARM_SNOOZE_MIN);
    lv_label_set_text(s_hint, hint);
    lv_obj_align(s_hint, LV_ALIGN_CENTER, 0, 122);

    // Fills round the edge of the glass while the knob is held, so "keep holding" is visible.
    s_arc = lv_arc_create(s_root);
    lv_obj_set_size(s_arc, SCREEN_W - 8, SCREEN_H - 8);
    lv_obj_center(s_arc);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 100);
    lv_arc_set_value(s_arc, 0);
    lv_obj_remove_style(s_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_opa(s_arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 18, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(0x2B1B4A), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arc, true, LV_PART_INDICATOR);
    lv_obj_add_flag(s_arc, LV_OBJ_FLAG_HIDDEN);

    lv_obj_move_foreground(s_root);
}

void destroy_page() {
    if (!s_root) return;
    lv_anim_del(s_sun, sun_anim_cb);
    lv_obj_del(s_root);
    s_root = s_sun = s_title = s_time = s_hint = s_arc = nullptr;
}

void show_clock_on_page() {
    if (!s_time || !s_haveNow) return;
    char t[16];
    alarm_clock::formatTime(s_now.tm_hour, s_now.tm_min, t, sizeof(t));
    if (strcmp(lv_label_get_text(s_time), t) != 0) lv_label_set_text(s_time, t);
}

// The page after a press or a hold: one line of what happened, then it goes away.
void show_note(const char *title, const char *line) {
    build_page();
    lv_label_set_text(s_title, title);
    lv_obj_set_style_text_font(s_time, &lv_font_montserrat_28, 0);
    lv_label_set_text(s_time, line);
    lv_obj_add_flag(s_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_arc, LV_OBJ_FLAG_HIDDEN);
    s_noteUntil = now_ms() + NOTE_MS;
    if (s_noteUntil == 0) s_noteUntil = 1;
}

void start_ringing() {
    s_ringing      = true;
    s_snoozed      = false;
    s_snoozeUntil  = 0;
    s_noteUntil    = 0;
    s_pressArmed   = false;
    s_ringStartMs  = now_ms();
    s_nextPhraseMs = s_ringStartMs;   // straight away
    s_nextWakeMs   = s_ringStartMs;
    destroy_page();                   // a fresh page, whatever a note left behind
    build_page();
    show_clock_on_page();
}

void end_ringing() {
    s_ringing    = false;
    s_pressArmed = false;
    host_alarm_silence();
}

}  // namespace

// ---- settings ---------------------------------------------------------------------------

void alarm_clock::begin() {
    host_alarm_load(&s_cfg);
    clamp_cfg(s_cfg);
}

const alarm_clock::Settings &alarm_clock::settings() { return s_cfg; }

void alarm_clock::setEnabled(bool on) {
    s_cfg.enabled = on;
    if (!on) { s_snoozed = false; s_snoozeUntil = 0; }   // turning it off cancels a snooze too
    save();
}

void alarm_clock::setTime(int hour, int minute) {
    s_cfg.hour = ((hour % 24) + 24) % 24;
    s_cfg.minute = ((minute % 60) + 60) % 60;
    s_lastFiredKey = -1;   // a new time is allowed to ring today, even in this same minute
    save();
}

void alarm_clock::setDays(int days)  { s_cfg.days = days; save(); }
void alarm_clock::setVolume(int pct) { s_cfg.volume = pct; save(); }

const char *alarm_clock::daysLabel(int days) {
    switch (days) {
        case DAYS_WEEKDAYS: return "Mon-Fri";
        case DAYS_WEEKENDS: return "Sat & Sun";
        default:            return "Every day";
    }
}

void alarm_clock::formatTime(int hour, int minute, char *out, int n) {
#if ALARM_12H
    const int h12 = (hour % 12 == 0) ? 12 : hour % 12;
    snprintf(out, (size_t)n, "%d:%02d %s", h12, minute, hour < 12 ? "AM" : "PM");
#else
    snprintf(out, (size_t)n, "%02d:%02d", hour, minute);
#endif
}

// ---- running ----------------------------------------------------------------------------

void alarm_clock::tick(const struct tm &local) {
    s_now = local;
    s_haveNow = true;
    if (!s_cfg.enabled || s_ringing) return;
    if (local.tm_hour != s_cfg.hour || local.tm_min != s_cfg.minute) return;
    if (!rings_today(local.tm_wday)) return;
    const long key = ((long)local.tm_year * 400L + local.tm_yday) * 1440L
                   + local.tm_hour * 60L + local.tm_min;
    if (key == s_lastFiredKey) return;
    s_lastFiredKey = key;
    start_ringing();
}

void alarm_clock::update() {
    // Let go of the knob and the hold belongs to nobody again.
    const uint32_t held = knob::heldMs();
    if (held == 0 && !s_pressArmed) s_ownHold = false;

    if (s_snoozed && s_snoozeUntil && reached(s_snoozeUntil)) {
        start_ringing();
    }

    if (s_noteUntil && reached(s_noteUntil)) {
        s_noteUntil = 0;
        if (!s_ringing) destroy_page();
    }

    if (!s_ringing) return;

    if (s_pressArmed) {
        if (held >= HOLD_TO_STOP_MS) {
            stop();
            return;
        }
        if (held == 0) {           // a press and a release: snooze
            snooze();
            return;
        }
        if (s_arc) {
            lv_obj_clear_flag(s_arc, LV_OBJ_FLAG_HIDDEN);
            lv_arc_set_value(s_arc, (int16_t)(held * 100 / HOLD_TO_STOP_MS));
        }
    }

    const uint32_t t = now_ms();
    const uint32_t elapsed = t - s_ringStartMs;
    if (elapsed >= (uint32_t)ALARM_AUTO_STOP_MIN * 60000UL) {
        end_ringing();
        destroy_page();
        return;
    }
    if (reached(s_nextPhraseMs)) {
        s_nextPhraseMs = t + PHRASE_EVERY_MS;
        // Gentle to start, the full chosen level after a minute.
        const uint32_t ramp = elapsed >= RAMP_MS ? RAMP_MS : elapsed;
        const int pct = (int)(s_cfg.volume * (60 + 40 * ramp / RAMP_MS) / 100);
        host_alarm_sound(pct);
    }
    if (reached(s_nextWakeMs)) {   // keep the screen bright for as long as it rings
        s_nextWakeMs = t + 1000;
        host_alarm_wake();
    }
    show_clock_on_page();
}

bool alarm_clock::active()   { return s_ringing || s_noteUntil != 0; }
bool alarm_clock::ringing()  { return s_ringing; }
bool alarm_clock::snoozing() { return s_snoozed; }
bool alarm_clock::ownsHold() { return s_ownHold; }

void alarm_clock::handleInput(int delta, bool pressed) {
    (void)delta;   // turning does nothing here, on purpose: see the header
    if (s_ringing && pressed) {
        s_pressArmed = true;
        s_ownHold = true;
    }
}

void alarm_clock::test() { start_ringing(); }

void alarm_clock::snooze() {
    if (!s_ringing) return;
    end_ringing();
    s_snoozed = true;
    s_snoozeUntil = now_ms() + (uint32_t)ALARM_SNOOZE_MIN * 60000UL;
    if (s_snoozeUntil == 0) s_snoozeUntil = 1;
    char line[32];
    snprintf(line, sizeof(line), "%d more minutes", ALARM_SNOOZE_MIN);
    show_note("Snoozing...", line);
}

void alarm_clock::stop() {
    if (!s_ringing) return;
    end_ringing();
    s_snoozed = false;
    s_snoozeUntil = 0;
    show_note("Alarm off", "Have a great day!");
}
