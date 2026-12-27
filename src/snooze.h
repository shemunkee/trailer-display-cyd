// Snooze (SPEC.md 6.10): after the snooze time with no touch, flash the logo
// for 1 s (one display: a photo for 60 s, and 5 s on waking), then turn the backlight off and stop the data link (WiFi off, SPEC 6.10). A tap wakes it; that tap is swallowed
// so it never presses a button on the screen underneath.
#pragma once

void snooze_begin();  // after the first screen is created
void snooze_wake();   // e.g. for alarms (SPEC 6.11)
bool snooze_asleep(); // backlight off (after the logo); a quiet time for automatic updates
