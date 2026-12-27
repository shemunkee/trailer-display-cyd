# Mac simulator (`env:sim`)

The trailer display's screens in a window on the Mac, with a simulated trailer. It runs the same screen, nav, snooze, settings and data code as the boards (`src/`). Only the hardware is stood in for, by the files in this folder.

## Run it

One time: `brew install platformio sdl2`

```
pio run -e sim
.pio/build/sim/program
```

Or double-click **Trailer Display** on the Desktop (`~/Applications/Trailer Display.app`), which opens the last build. Its log is `~/Library/Logs/trailer-display-sim.log`.

The mouse is your finger. Closing the window quits.

Options:

* `--zoom N`: window size, 1 to 4 times the screen (default 2)
* `--shots DIR`: save a picture of every page into DIR (`.ppm`, opens in Preview) and quit

## The simulated trailer

It sends the same `N/<portal>/...` messages the Cerbo sends, through the real parser (`victron_data_on_message`). It's modelled on Sabrina's system: Quattro, SmartShunt, Driver and Passenger MPPTs, and two 20 lb LPG bottles named "Driver Side Tank" and "Passenger Side Tank". Values change every second.

Keys (click the window first):

| Key | Does |
|---|---|
| 1 / 2 / 3 | Shore power / generator / no AC input |
| A | Quattro overload alarm on or off (wakes the screen and opens Alarms) |
| W | Battery low voltage warning on or off |
| E | Driver MPPT error on or off |
| L | Battery drains towards 24% (low SOC warning) or recovers |
| T | Passenger tank sensor problem on or off |
| X | Data stops arriving: STALE after 30 s |
| C | Connection lost: NO CONNECTION |

After X or C, any key resumes.

## What isn't simulated

* WiFi, MQTT, the setup portal and QR screen, OTA updates, touch calibration. Settings > Data source shows "Simulated trailer"; Run setup closes the simulator (the board would restart).
* USB side doesn't turn the window. Brightness shows as a darker window; snooze turns it black and a click wakes it.
* Memory: the window needs a bigger LVGL heap, so the boot log's "LVGL memory N% used" only means something on a board.

Settings are kept in `~/.config/trailer-display/sim-nvs.txt`, so they survive a restart like the board's NVS.

## Files

| File | Stands in for |
|---|---|
| `Arduino.h` | The bits of the Arduino core the shared code uses (`millis`, `String`, `Serial`, `ESP`, critical sections) |
| `Preferences.h`, `sim_hal.cpp` | NVS, display, touch and calibration |
| `sim_link.cpp` | The MQTT link (simulated trailer) and OTA |
| `sim_main.cpp` | `setup()` and `loop()`: the SDL window, mouse, and the `--shots` option |

The board-only files (`main.cpp`, `display.cpp`, `touch.cpp`, `calibration.cpp`, `mqtt_link.cpp`, `ota.cpp`, `setup_portal.cpp`, `setup_screen.cpp`) aren't built here; see `build_src_filter` in `platformio.ini`.
