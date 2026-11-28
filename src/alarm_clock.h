#pragma once
// A wake-up alarm, built to be used by a child.
//
// One alarm: a time, which days it rings on, on or off, and how loud. When it goes off a
// full-screen "Good morning!" page comes up over whatever app is showing, with a cheerful
// tune that starts gentle and gets louder over the first minute. The knob does two things,
// and the page says which:
//
//   press (and let go)  -> snooze for ALARM_SNOOZE_MIN minutes
//   hold for 2 seconds  -> alarm off for today (a ring round the edge fills as you hold)
//
// Turning the knob does nothing while it rings, so rolling over and knocking the Orb cannot
// silence it. If nobody touches it, it stops by itself after ALARM_AUTO_STOP_MIN minutes.
//
// Portable (device + simulator). Everything hardware-shaped goes through the host_alarm_*
// hooks, implemented in main.cpp on the device and in sim_main.cpp on the desktop, the same
// pattern settings_view uses.
#include <time.h>

namespace alarm_clock {

enum Days { DAYS_EVERY = 0, DAYS_WEEKDAYS, DAYS_WEEKENDS, DAYS_COUNT };

struct Settings {
    bool enabled = false;
    int  hour    = 7;       // 0..23, local time
    int  minute  = 0;       // 0..59
    int  days    = DAYS_EVERY;
    int  volume  = 70;      // 0..100, independent of the device volume and of mute
};

// Load the saved alarm. Call once at boot, after NVS is usable.
void begin();

const Settings &settings();
void setEnabled(bool on);
void setTime(int hour, int minute);
void setDays(int days);
void setVolume(int pct);
const char *daysLabel(int days);
// "7:00 AM" (or "07:00" when ALARM_12H is 0). `out` should hold at least 12 bytes.
void formatTime(int hour, int minute, char *out, int n);

// Call on every loop pass that knows the local time. Starts the alarm at its minute, once.
void tick(const struct tm &local);
// Call on every loop pass, time or no time: animation, repeating the tune, snooze expiry,
// the hold-to-stop ring.
void update();

// Ringing, or showing the short "snoozing" / "alarm off" note after it.
bool active();
bool ringing();
bool snoozing();
// The knob while the alarm page is up. input_router hands everything here first.
void handleInput(int delta, bool pressed);
// True while the current knob hold began on the alarm page, so the 8 second recovery
// reboot and its countdown leave it alone: a child who keeps holding after the alarm has
// gone off should not restart the Orb.
bool ownsHold();

void test();      // ring now (Settings > Alarm > Test alarm)
void snooze();
void stop();

}  // namespace alarm_clock
