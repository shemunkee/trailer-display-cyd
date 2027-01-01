# CYD Victron Display: Build Spec

**Status:** v1 in progress (checklist items 1-13 built, 5 confirmed on the live system; 14 is the on-device check). Tanks (LPG) built in 1.0.4, to check on the device.
**Owner:** Sabrina
**Last updated:** 2026-11-25

> **For Claude Code:** This file is the source of truth for what the device does. Read it before every task. When a decision changes or a feature ships, update this file in the same change: edit the relevant section, tick the checklist, and add a line to the Change log. Don't build anything listed under Later unless asked. If the code and this spec disagree, ask which one is right.

Screen mockups: `design/screens.html` (open in a browser; real 320 x 240 size). Sources in `design/src`: edit the generators, then run `python design/src/build_screens.py`. Older canvas copy: https://claude.ai/artifact/1YQthzTCZrTkbtBv76tEti

---

## 1. Goal

A small wall display in the RV that shows the Victron system status I normally check on the VRM portal. It's read only for the Victron system; Shelly plugs and switches can be switched from it (1.0.9, 6.14). It joins the trailer WiFi (the same network the Cerbo GX is on), reads the Cerbo directly first, and falls back to the VRM cloud over that WiFi when the Cerbo can't be reached.

## 2. Hardware

| Item | Detail |
|---|---|
| Board | ESP32-2432S028R "Cheap Yellow Display" (CYD) |
| Screen | 2.8" 320x240, landscape. Our board (single USB-C, CH340 USB serial) has an **ILI9341**, confirmed on the device. Other CYD revisions may use ST7789. Chosen by build env: `cyd_ili9341` (default) or `cyd_st7789`. The boot log prints the built driver and the panel's ILI9341 ID read to help pick. |
| Touch | XPT2046 resistive. Needs calibration, saved on the device. |
| Power | USB only for v1 |
| Memory | No PSRAM. Keep fonts, buffers and images lean. |

**Power notes for my trailer wall install (2026-12-25):**

* Screen mounts over the existing wall hole (about 5 1/8" wide x 3" tall).
* Board: Waveshare ESP32-S3-Touch-LCD-4.3B (standard version, no case), picked over the regular 4.3.
* Power: two wires down the wall straight to my 12V fuse box (board takes DC 7-36V on its terminal block). Own 3A fuse. No USB converter needed.
* Fit: 4.3B glass is 112.4 x 75.1 mm. Hole is about 76 mm tall, so it may need no cut. Confirm with the board in hand. If cutting, check behind the panel first, battery cables are back there.
* Faceplate (draw later), two pieces: a mounting plate that holds the screen and uses the four existing screw holes, and a vanity plate (about 6" x 3 3/4") that covers the clips and screws.
* Before drawing: measure screw centers (top, bottom, left, right, one diagonal) and get the 4.3B size drawing.

### 2.1 Supported boards (decided 2026-11-26)

* One build per board (one PlatformIO env, one file in each release). No single image that detects its board.
* A board is supported only when it has an env, a layout checked on the real hardware, its own file in the OTA release, and a row in this table.
* Rectangular and square panels only for now. Round displays (the 1.46 inch ESP32-S3) are out until later.

| Board | Chip | Panel | Env / FW_BUILD | Status |
|---|---|---|---|---|
| CYD ESP32-2432S028R, ILI9341 | ESP32 | 320 x 240 | `cyd_ili9341` | Supported, running on Sabrina's board |
| CYD ESP32-2432S028R, ST7789 | ESP32 | 320 x 240 | `cyd_st7789` | Supported, built; not yet tested on a board |
| ELECROW 4.3" ESP32 HMI with acrylic case | Unconfirmed: the listing says both ESP32-S3 and "LX6" (original ESP32) | 480 x 272 | TBD | Planned. Needs the chip and touch controller confirmed, then the board layer (8.1, phase 5) |

## 3. Toolchain

* PlatformIO, Arduino framework
* UI: LVGL (v8 or v9, your call, document which in the Change log) on top of TFT_eSPI or LovyanGFX
* MQTT client with TLS support (cloud mode needs TLS on port 8883)
* Settings stored in NVS (Preferences)
* No secrets in source, in `platformio.ini`, or in git
* MQTT: PubSubClient 2.8 (1 KB buffer), over WiFiClient locally and WiFiClientSecure for cloud. Networking runs in its own FreeRTOS task on core 0; LVGL stays on core 1 and reads status through a mutex.
* Envs: `cyd_ili9341` (default), `cyd_st7789`, `wokwi` (simulator, no touch). Partition table `partitions_ota.csv`: two 1.94 MB firmware slots for OTA (5.7); `nvs` and `otadata` sit where `huge_app.csv` had them, so settings survive the switch.
* NVS namespaces: `settings` (keys `lowsoc`, `snooze`, `bright`, `src`, `lastac`, `flip`), `touch` (calibration `m` + version `v`), `net` (setup values: `name` (display name), `mq_host`, `mq_port`, `mq_user`, `gx_pass`, `wf_ssid`, `wf_pass` (the one WiFi), `portal`, `vrm_user`, `vrm_token`, `ap_pass` (the setup network password), plus the one-shot `setup` flag set by Run setup). Older `hs_ssid` / `hs_pass` (Cerbo hotspot) are read once as the WiFi if none is saved, and removed on the next save; a saved broker `172.24.24.1` becomes `venus.local`. The VRM token is stored bare; `Token ` is added when connecting.

## 4. Victron system

| Device | Notes |
|---|---|
| Cerbo GX | Venus OS, runs the MQTT broker |
| Quattro 48/3000/35 120V | Inverter/charger. Two AC inputs: one Shore, one Generator (set on the Cerbo under Settings → System setup) |
| SmartShunt 500A | Battery monitor, 48V bank |
| MPPT 100/20 48V "Driver" | Solar charger |
| MPPT 100/20 48V "Passenger" | Solar charger |
| 2 x Mopeka Pro LPG sensors | Propane bottles, reach the Cerbo over Bluetooth and appear as `tank` services. Sabrina's are named "Driver Side Tank" and "Passenger Side Tank" (20 lb bottles); Dad's unit also has two (40 lb bottles). |

Match MPPTs by their `CustomName` (Driver, Passenger), never by device instance number, since instances can change. Tanks too: shown by name, sorted, never by instance.

## 5. Data sources

### 5.1 Local mode (preferred)

* **Decision (2026-11-22):** one WiFi only. The Cerbo and the display both join the trailer WiFi, so there's no separate Cerbo hotspot setting. (Was: join the Cerbo's own hotspot at `172.24.24.1`, with the trailer WiFi only for cloud.)
* MQTT broker on the Cerbo, address settable in setup with default `venus.local` (the name the Cerbo announces over mDNS). An IP address or a normal host name also works. MQTT has to be switched on in the Cerbo's settings.
* Port 1883. Support optional username/password, because the Cerbo's "Weak" security profile requires the GX password. The username is its own optional setup field (blank by default) because the dbus-flashmq README doesn't say which username goes with the GX password; check with MQTT Explorer.
* Local mode needs no internet, only the WiFi. That's the point of it.

### 5.2 Cloud mode (fallback)

* Over the same trailer WiFi, when it has internet
* Broker: `mqttN.victronenergy.com`, port 8883, TLS
* Work out `N` from the portal ID: sum the ASCII codes of the lowercase portal ID characters, then take `% 128`
* TLS: verify with the Victron CA certificate (`venus-ca.crt` from the victronenergy/dbus-flashmq or dbus-mqtt repo), stored in the firmware. Never turn off certificate checks.
  * In `include/venus_ca.h`: "CCGX Certificate Authority", valid to 2114, SHA-256 `94:8B:99:B3:…:11:DF:50:B0`. Both repos had identical copies on 2026-11-22, and `mqtt0` and `mqtt97.victronenergy.com` verified against it (`*.victronenergy.com`, signed directly by this CA).
  * The ESP32 TLS library checks the chain, signature and hostname but not the dates (`MBEDTLS_HAVE_TIME_DATE` is off), so no clock sync is needed.
* Username: VRM email. Password: `Token <access token>`
* The token should come from a separate read only VRM user that only has access to this installation. Note this on the setup page.
* Client ID: `cyd-victron-<last 4 MAC hex>-<4 random hex>`, new at every start. On 2026-12-25 VRM's broker kept refusing (code 5) one display's fixed ID after a rejected token was replaced with a good one, while the same login worked with any other ID; 8 minutes of silence didn't clear it. Probably a lockout from the failed logins (not confirmed by Victron). A new ID connected at once.
* If the broker rejects the login, show "VRM token rejected" in the status. Don't just show blank screens.

### 5.3 Connection logic

1. On boot, join the WiFi (scan for it, try to join for up to about 15s), then try local mode: look up the Cerbo address (mDNS for `.local` names, 2s) and connect to its broker
2. If local fails, try cloud mode over the same WiFi, without rejoining. Losing the connection starts a new attempt; the WiFi is only rejoined if it dropped.
   * **Later attempts start with whichever worked last (Sabrina, 2026-12-27),** then the other. With the Cerbo's MQTT off, this saves the time spent looking for it at every wake. After a restart the Cerbo is first again. A display that's on cloud and always sleeps within 2 minutes doesn't notice that a direct Cerbo connection has become possible until it's on for 2 minutes or restarted.
3. While in cloud mode, every 2 minutes check whether the Cerbo's broker answers (look up the address, open and close a connection to the port, up to 3s), without dropping the cloud connection. If it answers, switch to local. If it answers but local then fails (it falls back to cloud), the wait doubles each time, up to 30 minutes, so a Cerbo that refuses our login doesn't keep knocking cloud offline. A working local connection resets it to 2 minutes.
   * After VRM refuses the login (4 or 5), cloud is tried again only every 5 minutes. The Cerbo is still tried at the usual pace.
4. If neither works, show the last known values greyed out with a "No connection" status, and keep retrying (built with item 11, see 5.6)
5. Show the current source (Local or Cloud) on the Settings screen Data source row

### 5.4 MQTT details (both modes)

* Topics use the form `N/<portalId>/<service>/<instance>/<path>`, payload is JSON `{"value": ...}`
* Local mode: try to find the portal ID by subscribing to `N/+/system/0/Serial` for 10s. The dbus-flashmq README doesn't document this (it says nothing is published before a keepalive, and to read the ID off the Cerbo or VRM), so if nothing arrives, use the portal ID from setup. If both exist and differ, it's another trailer's Cerbo on the same WiFi (venus.local can find either): local mode refuses it (status "Different Cerbo found (portal ID)") and falls back to cloud; the log suggests entering our Cerbo by IP. (Changed 2026-11-22; was: the discovered one wins.) In cloud mode use the portal ID from setup.
* Keep the data flowing by publishing a keepalive to `R/<portalId>/keepalive` every 30s (the broker's keepalive timeout is 60s). Checked against the dbus-flashmq README on 2026-11-21: the first keepalive after connecting has an empty payload (the Cerbo republishes every subscribed value), later ones send `{"keepalive-options":["suppress-republish"]}`.
* The end of a full republish is marked by `N/<portalId>/full_publish_completed`. Nothing is retained. Payloads are `{"value": ...}`, `{"value": null}` for an invalid value, and an empty payload when a device has gone.
* Subscribe only to the 5.5 paths, never `N/<portalId>/#`, so the full republish stays small.
* **Read only:** never publish to any `W/` topic. Only `R/` keepalive requests are allowed. (The 4.3B will be allowed to, see 8.)

### 5.5 Data points

These paths are my best understanding of Venus OS. **Verify every one against the live system with MQTT Explorer before relying on it**, and correct this table if needed.

**Checked 2026-11-22 over cloud:** all 25 subscribed paths delivered data and the full publish completed. Seen on the live system: Quattro is `vebus/276`, SmartShunt `battery/279`, the Driver MPPT `solarcharger/277` (instances can change, so screens still match by name). Notes from the values: `Dc/Pv/Power` reads slightly negative at night (-5.7 W), so solar power is clamped to 0; `TimeToGo` is about 864000 s (240 h) when full and idle, shown as 99h+; `CurrentLimit` also carries `min` and `max` next to `value`; `Ac/Genset/L1/Power` is null with no generator, shown as `--`. Battery alarm names seen: `Alarms/Alarm`; Quattro: `Alarms/TemperatureSensor` (others arrive under the same wildcard). The Passenger MPPT reports too (both cards showed 0 W at night).

| Screen value | Topic path (after `N/<portalId>/`) |
|---|---|
| Battery SOC | `system/0/Dc/Battery/Soc` |
| Battery voltage, current, power | `system/0/Dc/Battery/Voltage`, `/Current`, `/Power` |
| Consumed Ah | `battery/<inst>/ConsumedAmphours` |
| Total solar | `system/0/Dc/Pv/Power` |
| MPPT name | `solarcharger/<inst>/CustomName` |
| MPPT power, PV voltage | `solarcharger/<inst>/Yield/Power`, `/Pv/V` |
| MPPT state | `solarcharger/<inst>/State` (map codes to Off, Bulk, Absorption, Float, etc.) |
| MPPT yield today | `solarcharger/<inst>/History/Daily/0/Yield` (kWh) |
| Active AC input | `system/0/Ac/ActiveIn/Source` (1 Grid, 2 Generator, 3 Shore, 240 not connected) |
| Shore power | `system/0/Ac/Grid/L1/Power` |
| Generator power | `system/0/Ac/Genset/L1/Power` |
| AC loads | `system/0/Ac/Consumption/L1/Power` |
| DC loads | `system/0/Dc/System/Power` (W). **To be verified on the Cerbo.** Needs a battery monitor and "Has DC system" on in the Cerbo's settings, or it has no value and the display shows `--` |
| AC input voltage | `vebus/<inst>/Ac/ActiveIn/L1/V` |
| AC out voltage, current, frequency | `vebus/<inst>/Ac/Out/L1/V`, `/I`, `/F` |
| Shore input limit | `vebus/<inst>/Ac/ActiveIn/CurrentLimit` |
| Quattro state | `vebus/<inst>/State` (map to Off, Inverting, Charging, Passthru, etc.) |
| Tank level | `tank/<inst>/Level` (0 to 100 %) |
| Tank propane left | `tank/<inst>/Remaining` (m³); shown in lb = m³ × 264.172 × 4.24, one decimal |
| Tank capacity | `tank/<inst>/Capacity` (m³, set per tank on the Cerbo) |
| Tank name | `tank/<inst>/CustomName` |
| Tank fluid | `tank/<inst>/FluidType` (8 = LPG; only LPG tanks are shown) |
| Tank sensor status | `tank/<inst>/Status` (0 Ok, 1 Disconnected, 2 Short circuited, 3 Unknown, 4 Configuration error) |
| Alarms | `vebus/<inst>/Alarms/*`, `battery/<inst>/Alarms/*` (0 off, 1 warning, 2 alarm; the Quattro also has `Alarms/L1/*` copies, merged into one entry). `solarcharger/<inst>/ErrorCode` is a Victron error number instead (0 none), so any non-zero code counts as an alarm. |

**Tank paths checked against the Venus dbus wiki (github.com/victronenergy/venus/wiki/dbus, "Tank levels", 2026-11-25):** Level "0 to 100%", Remaining "m3", Capacity "m3"; FluidType 0 Fuel, 1 Fresh water, 2 Waste water, 3 Live well, 4 Oil, 5 Black water, 6 Gasoline, 7 Diesel, **8 LPG**, 9 LNG, 10 Hydraulic oil, 11 Raw water (kept in sync with NMEA2000); Status 0 Ok, 1 Disconnected, 2 Short circuited, 3 Unknown, 4 Configuration error. `CustomName` isn't listed in the wiki's tank section (it's a general path on Venus services), and the dbus-flashmq README doesn't mention tanks; it only gives the topic form `N/<portal ID>/<service type>/<device instance>/<D-Bus path>`, so `N/<portalId>/tank/<inst>/...`. All six are subscribed with a one-level `+` for the instance (never `#`), 31 paths in all; the boot log's "seen" lines will confirm them on the live system. Not used: tank alarms (`Alarms/Low|High/*`, not supported for every tank type), Mopeka battery voltage and temperature.

### 5.6 Stale data

* Never show frozen numbers as if they're live
* **Decision (2026-11-22):** freshness is judged for the whole system, not per group. Data is live once the Cerbo has answered in full after connecting (`full_publish_completed`) and while any message arrived in the last 30s. Otherwise every data screen (Overview, Battery, Solar, AC, Tanks, Alarms) keeps the last known values but shows them in grey.
* **Data status line (Sabrina, 2026-12-27):** always at the top right of the data screens, so it's clear where the data comes from and how old it is, because being connected to VRM doesn't mean the trailer is. The age is since the last live value from the Cerbo and keeps counting through sleep. Muted when live, amber otherwise:
  * `VRM • Updated just now` (under 10s, then `15s ago`), or `CERBO • ...` when connected directly
  * `TRAILER OFFLINE • 12m ago`: VRM answers, but the Cerbo has sent nothing for 30s. `NO DATA FROM CERBO` when connected directly.
  * `NO WIFI • ...`: the display can't find or join its WiFi. `NO CONNECTION • ...`: on WiFi, but neither the Cerbo nor VRM answers.
  * `CONNECTING • ...`: first try after starting or waking, or waiting for the full answer
  * `no data yet` instead of an age when nothing has arrived since the display started
* While the trailer is offline the display asks for everything again every 30s, so all values refresh when it comes back, not only the changed ones.
* Why not per group, as first planned (grey a group after 30s without an update): the Cerbo only publishes a value when it changes, and the keepalive suppresses republishing (5.4). Steady groups such as shore at 0 W, the Quattro state, or solar at night would go grey while still correct. Battery voltage and current change every second or two, so silence across the whole system means data really stopped. (To confirm in item 5.)
* Rejected alternative: keep the per-group rule and send a full keepalive (no `suppress-republish`) every 30s so everything is resent. It works, but each one republishes every value the Cerbo has, which in cloud mode goes over the trailer's internet every 30s.
* Per-group update times are still kept in the data layer (`updatedMs`: battery, solar, AC, Quattro, tanks), in case we revisit this. Tanks have their own group, and the Tanks screen and Overview strip grey out with the rest.
* A device that goes away (empty payload) or a null value shows `--`, not a greyed number.
* Settings isn't greyed; it shows the connection status itself. Alarms is greyed too, since the list could be out of date.

### 5.7 Firmware updates (OTA)

* **Decision (2026-11-22):** built now, ahead of Dad's unit (was in Later). Sabrina: "lets do ota updates now".
* Releases live on GitHub Releases of a **public** repo: `shemunkee/trailer-display-cyd` (`OTA_REPO` in `include/version.h`; GitHub ignores case, and 1.0.0 to 1.0.3 used `SheMunkee`). Empty `OTA_REPO` = update checks off. The device never logs in to GitHub.
* Each release has `firmware-cyd_ili9341.bin`, `firmware-cyd_st7789.bin`, `manifest.json` and `manifest.sig`. The manifest holds the version plus each file's size and SHA-256; each board fetches the file for its own build (`FW_BUILD`).
* **Signing:** `manifest.json` is signed (ECDSA P-256, SHA-256) with a private key that lives only on Sabrina's laptop at `%USERPROFILE%\.victron_cyd\ota_signing_key.pem`, never in the project or git. The public key is built into the firmware (`include/ota_pubkey.h`). The device installs nothing unless the manifest signature checks out and the downloaded file's size and SHA-256 match the manifest. Back up the private key: without it, no display can be updated over WiFi again (only by USB with a new key).
* **No downgrades:** only a version newer than the running one (`1.2.3` numbering) is offered.
* **HTTPS** with certificate checks against the roots in `include/ota_ca.h` (GitHub: USERTrust ECC / Sectigo E46; release file host: ISRG Root X1; plus sibling roots). `tools/make_ota_ca.py` rebuilds it. The roots are in three short lists tried one at a time, the likely one first: all seven at once ran out of memory next to a TLS session, and every check failed with "No connection (-1)" (found 2026-12-27).
* **When (Sabrina, 2026-12-27: live data first, updates before sleeping):** by itself only when the screen has just gone off, before the WiFi goes off, at most every 24 h (6 h after a failed check), and at the first sleep after a start. A tap stops the check between steps (a step can take several seconds) and it runs again at the next sleep. On demand from Settings > Data source > Check for updates at any time. A display nobody touches doesn't check.
* MQTT is closed during a check or install (two TLS sessions don't fit in RAM next to LVGL), then reconnects. A check takes a few seconds; the screens may briefly show NO CONNECTION.
* **Installs by itself (decision 2026-11-22, Sabrina: "I want new releases to auto-update so he doesn't have to do anything"; was: never without a tap):** when the check at sleep finds a newer signed version, it installs right away with the screen off (one found from Settings installs at the next sleep), so nobody has to do anything and nobody is interrupted. It stays dark while installing; a tap during it wakes the screen and shows the progress bar. After a failure it waits for the next check or a tap. It doesn't start while a just-installed version is still in its first 60 s. Manual install stays: a blue `UPDATE` label top left on the data screens (tap, then "Update to X?" Later / Install) and Install X in the Data source menu install straight away, with a full-screen progress bar ("Keep it plugged in"). The board restarts when done. While installing, MQTT is closed, so an alarm in that minute shows after the restart.
* Testing a release before it goes out: flash it by USB to a separate test board first (no test channel, decided 2026-11-22). GitHub's "latest" link skips pre-releases, so a release must be published as a normal (latest) release for displays to see it.
* **Dropped downloads (1.0.8):** the WiFi dropping used to end an install (three times on Sabrina's display, 2026-12-27). Now it reconnects and asks for the rest of the file (HTTP Range), and gives up after five tries in a row that bring nothing. The SHA-256 still covers the whole file. The real reason is shown instead of "Aborted".
* **Rollback:** the bootloader's app rollback is on. A new version must run 60 s before it's marked good; if it crashes or resets before that, the bootloader goes back to the previous version, and the menu shows "last update was undone".
* **Making a release** (on the laptop): bump `FW_VERSION`, commit, run `python tools/make_release.py` (builds both boards, signs, checks the signature against `ota_pubkey.h`, writes `dist/v<version>/`), then publish a GitHub release tagged `v<version>` with the four files. `tools/ota_keygen.py` made the key pair once.
* Not built yet: a browser flasher (ESP Web Tools on GitHub Pages) for the first flash of a new unit.

### 5.8 SwitchBot thermometers (optional, 1.0.8)

* **Decision (2026-12-30, Sabrina):** the display asks SwitchBot's cloud directly; the token and key come from the config file like everything else (6.9). They don't pass through Victron or VRM.
* SwitchBot API v1.1 (`api.switch-bot.com`): `GET /v1.1/devices` at the first reading after a start and then hourly, for the account's thermometers (up to 20), then `GET /v1.1/devices/<id>/status` per sensor for temperature (Celsius), humidity and battery. Each request carries the token, a time, a random value and an HMAC-SHA256 signature made with the key. The answers don't say when a sensor last reported, so "Updated" is when the display asked.
* **The key can control the whole SwitchBot account, locks included, and SwitchBot has no read-only keys.** Sabrina knows this and chose it. The code only sends GET requests, only to that host, follows no redirects and never logs the token or key. A lost or stolen display means: get a new token in the SwitchBot app. A separate SwitchBot account for the trailer would remove the risk with no change here but the config.
* The time comes from NTP (`pool.ntp.org`, `time.google.com`), refreshed every 12 h. TLS is checked against Amazon Root CA 1 and the Starfield root (`include/switchbot_ca.h`).
* **Only while the Temperatures page is open:** at once when it opens, then every minute (at most 5 requests a minute; the limit is 10,000 a day). Two secure connections don't fit in memory, so MQTT closes first and reconnects after; a new Victron alarm in those seconds shows after the reconnect. Waking on that page reads the temperatures before Victron. Leaving the page stops it.
* After a failure it tries again in 30 s; after a refused key, in 5 minutes.

### 5.9 Shelly plugs and switches (1.0.9)

* **Decision (2026-12-30, Sabrina):** switched from the CYD too, over the trailer WiFi, not Shelly's cloud. No account, key or setup; works without internet. Only devices on the same WiFi as the display are found.
* Found by mDNS (`_shelly._tcp`, then `_http._tcp` for the first generation; host names starting with `shelly`). `GET /shelly` says which generation. Gen2 and later: `/rpc/Switch.GetConfig`, `Switch.GetStatus` and `Switch.Set` with `on=true` or `false`. Gen1: `/settings`, `/status`, `/relay/N?turn=on` or `off`. From Shelly's documentation and tested against pretend devices only, not yet a real one.
* Up to 10 switches, up to 4 per device. Sensors, dimmers, bulbs and roller (awning, blind) devices are left out. A device with a password shows but can't be used.
* Only while the Switches page is open: each switch is read every 3 s, one that doesn't answer every 15 s. Searches when the page first opens, then every 5 minutes, or every 30 s when none are found or one is missing. Plain HTTP on the network task, so MQTT stays connected.
* A tap says on or off, never "toggle". The display then reads the device back and shows what it says. A tap that can't be sent within 10 s is dropped, so nothing switches later by surprise. Nothing switches by itself.
* Anyone on the trailer WiFi can already switch a Shelly that has no password; the display adds no new way in. On a WiFi shared with other people (a campground), their Shellys would show up too.
* The lists are made when the page first opens: the board's fixed memory (`dram0_0_seg`) is full to within about 1 KB.

## 6. Screens

320x240 landscape. Mockups are the reference: https://claude.ai/artifact/1YQthzTCZrTkbtBv76tEti

### 6.1 Layout rules (all screens)

* Black background
* 12px padding around the edge, 8px between blocks, 8px inside cards
* Type scale: 10px labels, 12px row text, 14px row values, 18px tile values, larger only for hero numbers (SOC, 24px as in the Overview mockup)
* Built-in LVGL fonts have no `·`, so the middle dot is LVGL's bullet symbol
* Until data arrives a value shows `--`, never a made-up number
* Cards: `#111318`, 8px radius
* Colors: text `#F2F2F5`, muted `#9AA0B4`, divider `#23262F`, solar pink `#F0457E`, AC blue `#7C88F7`, DC teal `#5FC9D6`, charging green `#3FCF8E`, generator orange `#FF8A3D`, warning amber `#F5A524`, alarm red `#FF5A5F`
* Nothing gets cut off at the edges. Check on the real screen, since the CYD's fonts render differently from the mockups.

### 6.2 Navigation

* Bottom bar, 40px tall, on every main screen: seven icon buttons, in order Overview, Battery, Solar, AC, Tanks, Alarms, Settings (Tanks added 2026-11-25). With SwitchBot set up there are eight, about 34px wide: Temperatures sits between Tanks and Alarms (1.0.8). Switches sits after AC on every display (1.0.9): eight buttons, or nine of 30px with Temperatures. 3px between buttons as in the mockup, so each is about 40px wide; the active bar is 20px, and the alarm dot sits 5px from the top and 9px from the right.
* Active screen: card background behind the icon plus a blue bar on top
* Red dot on the Alarms icon when any alarm or warning is active
* No swipes. Taps only (resistive touch).
* Icons are the mockup's line icons, drawn into 20px alpha bitmaps by `tools/make_icons.py` (`include/nav_icons.h`) and colored at runtime (white active, muted otherwise). Tanks is a propane bottle with collar (24 viewBox, stroke 2, round caps and joins); at 20px its narrow collar notch fills in, the body and level line stay clear. A 14px copy is drawn for the Overview tank strip.
* Screens are built once and shown or hidden, so switching and waking are instant. Values refresh every 500 ms.
* LVGL has a 64 KB heap (56 KB until 1.0.4; it fits since the draw buffer moved to the heap in 1.0.0, and it gives room for the Tanks screen and strip). The boot log prints how much of it the screens use (`UI: built, LVGL memory N% used`).
* No `lv_bar`: use `ui_bar` (`src/ui.h`). A rounded `lv_bar` draws through an off-screen layer; the Tanks bars needed about 9 KB, more than was free, and LVGL then waits forever, so the whole display froze on the previous screen. The same goes for anything else that needs a layer (`opa_layered`, transforms, blend modes).

### 6.3 Overview

* Left column: AC input tile on top, Solar tile below
* Center: SOC ring, 88px, filling to the SOC like a gauge, with SOC %, battery watts (`+` and green while charging) and voltage inside. Color by state: green charging, normal text discharging, amber at or below the low SOC setting (amber wins). Charging means battery power above 0.
* Right column: AC loads tile on top (watts, share of the total below; the amps are on the AC screen), DC Loads tile below
* **DC Loads tile** (1.0.5): label "DC LOADS", watts in teal `#5FC9D6`, share of the total below. Replaces the Quattro tile; the Quattro state stays on the AC screen (6.6). Tapping it opens Battery, and so does tapping the SOC ring (Sabrina, 2026-12-27; the separate DC loads screen of 1.0.5 is gone). Shows `--` when there is no value.
* **Share of the total (Sabrina, 2026-12-27):** each tile shows its share of the total draw: `23% of total` and `67% of total` for 70 W AC and 200 W DC out of 300 W. The total includes what the inverter and system use themselves, so the two don't add up to 100; the rest is that. Total draw = solar + shore or generator - battery power (positive when charging), so battery charging isn't counted as use. If the values, which arrive at slightly different moments, give less than AC plus DC, that sum is the total. Blank if the load, solar or battery power is missing.
* **Solar tile:** total solar watts, and kWh today added up over all MPPTs
* **Tank strip** (2026-11-25, as in the Overview mockup): a 26px card along the bottom with the tank icon and one entry per LPG tank (up to two, sorted by name): the first word of its CustomName (Driver, Passenger) and its level as 5 bars. Lit bars = ceil(Level / 20), 0 when empty, unknown or on a sensor problem; lit bars are green, amber at or below 20%, unlit ones divider grey. No percent here. Tapping the strip opens Tanks; a tap that wakes the screen from snooze only wakes it (6.10). With the strip, tiles are 67px tall and the ring moves up to stay centered; with no LPG tank seen (yet), the strip is hidden and the tiles go back to 84px. Names are 10px (mockup 11px), so "Passenger" and its bars fit.
* **AC input tile:** shows SHORE or GENERATOR, whichever is live, with watts. Generator in orange. When neither is live, show the last one used with "Off · last used" in grey. Save the last used source in NVS so it survives a reboot. Active input Source 1 (Grid) or 3 (Shore) counts as SHORE, with power from `Ac/Grid`; 2 is GENERATOR, with power from `Ac/Genset`. Live shore shows blue with "Connected", generator orange with "Running". Before the first value it shows the saved source with `--`.

### 6.4 Battery

SOC card on the left (big %, bar, Charging/Discharging), rows on the right: Voltage, Current, Power, DC load (teal, `system/0/Dc/System/Power`), Consumed Ah. (DC load replaces Time to go, removed 2026-12-27 at Sabrina's request: the Cerbo sends none while charging.)

* SOC is 36px; the bar and SOC follow the Overview ring colors (green charging, amber at or below low SOC). "Idle" at exactly 0 W.
* Current and power show a sign and turn green while charging.

### 6.5 Solar

Total solar at the top. Two cards side by side, Driver and Passenger: watts, PV voltage, state, yield today.

* Cards are matched by CustomName containing "driver" or "passenger" (any case). If a name doesn't match, that card shows the next charger not already shown, titled with its own CustomName, so a renamed MPPT still appears.
* Total solar is 18px and MPPT watts 24px (the mockup's 20px and 22px aren't built-in sizes). A Fault state shows red.

### 6.6 AC / Quattro

Two cards: AC input (labelled with the live or last used source: voltage, power, input limit) and AC out (watts, voltage, current, frequency). Quattro state bar below.

* AC input reads "Connected" (blue) or "Running" (orange, generator) when live, "Off" in grey otherwise, with voltage and power greyed while off. Power comes from `Ac/Grid` or `Ac/Genset` as on Overview.
* AC out watts are the AC loads value, as on Overview
* The state bar shows the full Quattro state (Bulk, Absorption, Float, Inverting, ...), Fault in red

### 6.7 Alarms

List of active alarms and warnings: level (ALARM red, WARNING amber), message, device, since time. Footer: "Read only. Clear alarms on the Cerbo." Empty state: "No active alarms".

* **Since time:** the display has no clock (no internet in local mode, and no time sync), so it shows how long the alarm has been active as seen by the display: "Quattro • for 12m", "just now", "for 3h 05m", "for 2d 4h". The count starts when the display first sees it, so after a reboot it restarts.
* Messages: readable names for the common alarms (Overload, High temperature, AC input lost, Low state of charge, ...); any other name has its words split out (`HighStarterVoltage` becomes "High starter voltage"). MPPT error codes have names for the common ones ("PV input over voltage", "Charger temperature too high", ...), otherwise "Error N".
* Device: Quattro, SmartShunt, or the MPPT's CustomName.
* Our own low SOC warning is listed too ("SOC at or below 30%", device "Low SOC setting"), so the dot always has an entry to explain it.
* Order: alarms before warnings, newest first. Two cards fit; with more, a "1-2 of 5 • tap for more" line pages through them (no swipes).
* Up to 12 device alarms are tracked at once.

### 6.8 Settings

Five rows:

| Row | Options | Default |
|---|---|---|
| Low SOC warning | Steps of 5% | 30% |
| Snooze | 5s, 10s, 30s, 60s, 90s | 30s |
| Brightness | Steps of 10% | 70% |
| USB side | Left, Right: which side the USB cable comes out. Left turns the screen 180 degrees, at once. | Right |
| Data source | Shows Local or Cloud and status. Tap opens: Run setup, Recalibrate touch, Check for updates / Install | Auto |

* Layout as in the Settings mockup: one card per row, − / + buttons for Low SOC and Brightness, five buttons for Snooze with the chosen one in blue, Left / Right for USB side the same way. Rows are 6px apart with 26px buttons so five fit (the mockup has four)
* USB side: touch calibration is always saved for the normal (USB right) orientation and mirrored when flipped, so flipping needs no recalibration; calibrating while flipped saves it the normal way too. The flip applies from power-up, including calibration and setup screens
* Data source shows Local or Cloud (green when live, amber while connecting or failing, "No connection" in grey) with a short status below, such as "Live, 22/24 paths" or "VRM token rejected"
* The Data source menu is a card over a dimmed screen with Run setup (restarts into setup), Recalibrate touch, Temperature sensors (only with SwitchBot set up, 6.13), Check for updates ("Install X" when one is ready), a title with the display name ("Data source · Sabrina"), a line with the firmware version and update state, and Close (5.7)

All settings saved in NVS.

### 6.9 Setup (first boot, or Run setup)

* The CYD starts its own WiFi network, named per display so two nearby displays can't be mixed up: `Victron_CYD_<name>` (spaces become `_`), or `Victron_CYD_<4 hex digits from the MAC>` before it's named. The setup screen title shows "Setup: <name>". Its random password is made once per device on the first setup, kept in NVS, and reused every time setup opens, so a phone that joined before can rejoin on its own. The QR code and password text are still shown each time.
* Screen shows two QR codes: (1) join the setup WiFi (standard `WIFI:T:WPA;S:...;P:...;;` format), (2) open `http://192.168.4.1`. Print the network name, password and address as text too.
* Captive portal so most phones open the page on their own
* The page collects, in five sections: display name (optional, up to 20 letters, digits, spaces or dashes, such as "Sabrina" or "Dad"); trailer WiFi SSID and password; Cerbo address and port (prefilled `venus.local`:1883), optional GX username and password; VRM portal ID, VRM email, VRM token; optional SwitchBot token and secret key (5.8; added 2026-12-30)
* Saved secrets are never sent back to the page. Show "Saved" with a Replace option.
* On save: store in NVS, shut down the setup network, restart
* Opens on boot when no WiFi is saved, or after Run setup (sets an NVS flag and restarts). Run setup is in Settings → Data source.
* When rerunning setup, non-secret values (SSIDs, broker host/port, portal ID, VRM email) are prefilled. Passwords, GX password and token only show "Saved" / Replace; a blank field keeps the saved value.
* A Cancel button (shown only when settings already exist) restarts without saving
* The page checks: a WiFi is entered, port 1-65535, WiFi password empty (open network) or 8+ characters; warns if the VRM portal ID, email or token is missing (no cloud fallback). A pasted `Token ` prefix is stripped. SwitchBot needs both token and key, or neither. Once saved they can be replaced here but not removed, like the other secrets; removing them takes a config load over USB.
* **Setup over USB (decision 2026-12-18, Sabrina: option 1; built for the CYD 2026-12-25).** `python tools/usb_setup.py <name>` loads the setup values over the USB cable after the firmware is flashed, from a per-display config file on the laptop outside the project (`~/.config/trailer-display/<name>.conf`; refused if other users can read it): display name, WiFi SSID and password, Cerbo address and port, GX username and password, VRM portal ID, email and token. The board then boots straight past the setup screen. The file is the whole setup: blank values are cleared on the board (blank Cerbo address and port mean the defaults). Same checks as the setup page. It also refuses the Cerbo's own WiFi name (`venus-...`) as its address. The VRM token key is `vrm_token` or `CYD_VRM_TOKEN`. Optional: `SwitchBot_Token` and `SwitchBot_Key` (5.8). Other keys are ignored and named. It reads the whole `nvs` partition, replaces only these keys in `net` (and removes `hs_ssid`, `hs_pass` and `setup`), and copies every other entry back byte for byte, so touch calibration, settings and `ap_pass` stay. It asks before writing and reads back to check; until that passes, the old storage is kept in an owner-only backup file beside the config. `--dry-run` changes nothing. Values go from the laptop to the board only, never printed, and never into source, git or a release. The setup screen stays for anyone without the tool. The new larger board can use it as is if it keeps the same `net` keys (still to check on that board).
* **Display Setup for Windows (decision 2026-12-30, Sabrina: a download from GitHub rather than a public web page, so people learn where releases are, and so end users can do the same later).** The same app as on the Mac, as one program: `Display-Setup-Windows.exe`, on every release. Instructions: `docs/WINDOWS.md`.
  * Its page is served only to that computer. Details go from the config file to the display over the cable. Online it only asks GitHub for the latest version and downloads the release, plus the two test buttons.
  * **Checks for a newer version of itself (Sabrina, 2027-01-01; from 1.0.9).** When it opens, it compares its own version (`FW_VERSION`) with GitHub's latest release. If there's a newer one, a box at the top links to the download; it never replaces itself. If the release is out but the program isn't on it yet, it says to try later. Its version is at the bottom of the page. The 1.0.8 program doesn't have this check. Not in the Mac app, which comes with the project.
  * It installs the latest release, never builds: checks the manifest's signature and each file's size and SHA-256 before anything on the display changes. On the Mac, `--release` does the same; without it the Mac app still builds the project.
  * A new board also needs the bootloader, partition table and start record, so each release has `boot-<type>.bin` and the manifest a `boot` entry with where its parts go (from 1.0.8; older releases can't be installed this way). Never the saved settings' area. Displays ignore the entry.
  * Built by `.github/workflows/display-setup.yml` on a Windows machine at GitHub, which runs the tests and starts the program before keeping it. Publishing a release adds it there. No signing key is on GitHub.
  * Espressif's esptool is included as its own unchanged program with its license (GPLv2+), so it doesn't affect ours. The program isn't signed for Windows, so Windows warns at first.
  * The 4.3B needs a row in `MODELS` and its own release files.
* **Test SwitchBot (2026-12-30), in Display Setup next to Test VRM login:** asks SwitchBot for the device list and says how many thermometers there are. Not on the phone page, which has no internet during setup.
* **Display Setup, the Mac app (built 2026-12-25, new flow 2026-12-27).** `tools/Display Setup.command` (double-click) runs `tools/setup_app.py`, which opens a page in the browser with three screens, Back and Next between them:
  1. **Display:** notices a display being plugged in or unplugged by itself, with a Refresh button. The chip gives the board type, and the CYD's software reports its screen type at start. An ESP32-S3 shows as "Looks like a Waveshare 4.3B": it can't be set up until its software exists, but its config can be made.
  2. **Config:** pick a saved `.conf` file from the config folder above, or make or edit one on the page. None is picked for you. Refresh list rereads the folder. Browse opens the Mac's file picker for a config anywhere else, and copies it into the config folder (owner only, never over a different file); the original stays.
  3. **Set up:** shows the display and config, then one button loads the config with the USB setup code above. It installs the software first only if the display has none, or a version older than the latest GitHub release (and than this project's, since that's what gets installed). An unpublished project version doesn't count. Offline, it compares with the project's version. "Reinstall the software too" is there for a display that needs it, such as a 1.0.4 with the old signing key: its version number looks the same. It asks first if the display has another name now. A CYD whose screen type isn't known gets the ILI9341 build, then "looks right" or "blank or garbled", which installs the ST7789 build. "Set up another display" goes back to screen 1, so the app never has to be reopened.
  * Files are owner only, and comments and other keys are kept. The page is served only to this computer and needs a random key made at each start. Opening the app closes a copy left open earlier (or shows it, if it's setting up a display), since two would both use the display; that needs a private file with its address and key in the Mac's temporary folder. A USB glitch is retried twice. Quit also closes the app's own Terminal window; after a crash it stays open so the error can be read. **It shows saved passwords and tokens in full (decision 2026-12-27, Sabrina: a wrong WiFi password couldn't be spotted).** Those fields aren't password fields, so browsers don't offer to save (and sync) them. The board's chip must match the software, and its MAC is checked again before writing.
  * **What goes online:** Test VRM login sends the VRM token to Victron when pressed. Finding a display asks GitHub for the latest release's version number, and sends no details. PlatformIO may download build tools; it is never given the config, and its usage reports are off.
  * A new board type needs a row in `MODELS` in `tools/setup_app.py`; its partition layout check (`our_layout`) is the CYD's today.
  * **Config already on the display (Sabrina, 2026-12-27):** the app compares the display's saved setup values with every saved config, all fields. On an exact match, Next skips the Config screen and the last screen asks whether to keep it: Keep it (changes nothing, or only updates the software if the app has a newer one), Change the config, or Reinstall the software. No match goes to the Config screen as before.
  * **Version:** shown as the version plus "up to date" or "needs update", compared with GitHub's latest release. If the app can't install that release itself, it says how to update from the display, and to reinstall the software first if that fails.

### 6.10 Snooze and logo

* After the snooze time with no touch: flash the logo for 1s, then backlight off
  * One display, picked by its name, shows a photo instead (a joke, Sabrina, 2026-12-27): for 60s before the screen goes off, and for 5s after power-on and after the waking tap while the data link reconnects. A tap skips it, and a device alarm replaces it. With several photos they take turns, a different one each time. The minute applies always: the board can't sense USB power, but it has no battery of its own, so it's always plugged in. Every other display shows the logo. The name is in the code only as a hash. The photo (`include/sleep_photo.h`, a 41 KB JPEG, made by `tools/make_sleep_photo.py`) is kept out of git (`.gitignore`), so it's only in the released software files; without the file the build has just the logo. `src/photo.cpp` unpacks it 16 lines at a time with LVGL's TJpgDec, using about 14 KB of memory only while it's shown. **If flash runs short for features, photos are the first thing to go (Sabrina, 2026-12-27).** Sabrina is fine with it being public that way for now. To take it back: publish a version without it, then delete the release files that have it. Build with `-DSLEEP_PHOTO_PREVIEW` to see it on any display. **Never publish a preview build.**
* **Screen off means everything off (Sabrina, 2026-12-27, to save energy; was: WiFi and MQTT stay connected):** MQTT closes, a due update check runs (5.7), then the WiFi goes off. Nothing is drawn or received until a tap. So a new alarm doesn't wake the screen; it shows at the next wake.
* Any tap wakes it on the page that was open and reconnects, straight to the last access point first (a full scan only if that fails). Until live data arrives the old values are grey with `CONNECTING` (at most 30s, then the reason, 5.6), and the snooze time only starts once it has.
* Once live data is in: if a device alarm or warning is active it opens Alarms, once per wake. If Alarms was only open because it opened by itself and nothing is active any more, it goes back to the page before it. Low SOC doesn't open Alarms.
* After each reconnect, values, devices and alarms missing from the Cerbo's full publish are dropped, so old ones can't pass for live.
* A tap during the logo cancels the snooze.
* The waking tap only wakes the screen; it never presses a button underneath
* No snooze on the setup screen (the QR codes need to stay visible) or in the Wokwi build (no touch to wake it)
* Logo: the original artwork in its own colors, cropped to the logo: 165x210 RGB565 (`include/logo_rgb565.h`, 69 KB, was 150 KB full screen), drawn on black at the same spot as in the 320x240 original. Made by `tools/make_logo.py` from `tools/logo_source_rgb565.h`. (The one-color pink version from earlier on 2026-11-22 is dropped at Sabrina's request; it also didn't show on the device, only a black screen. The boot log now says whether LVGL can read the logo and where it sits, and logs "Snooze: showing the logo" / "screen off".)

### 6.11 Alerts

* SOC at or below the low SOC setting: SOC turns amber and the Alarms dot shows
* Any device alarm while the screen is on: go to Alarms. With the screen off, see 6.10.
  * Applies to device alarms and warnings. It happens once per alarm, when it appears or gets worse (warning to alarm), so tapping away doesn't get pulled back. Alarms already active at boot also show Alarms once the data arrives.
  * Low SOC doesn't wake or jump; it only turns amber and shows the dot.
* No sounds in v1

### 6.12 Tanks

Follows the Tanks mockup: one card per LPG tank, side by side.

* Shows tanks whose FluidType is 8 (LPG), up to two, sorted by CustomName (Driver before Passenger). A third LPG tank isn't shown; the log says how many there are. With one tank, only the left card shows. With none: "No LPG tanks found".
* Card: title is the CustomName in capitals with a trailing "Tank" dropped (DRIVER SIDE, PASSENGER SIDE). A level bar on the left (22px wide, filling from the bottom), then the big percent and three rows: Left (pounds, `19.2 lb`), Type (LPG), Status.
* Percent is 24px (the mockup's 30px isn't a built-in size, and 36px doesn't fit "100%" beside the bar). Green, amber at or below 20%; the bar follows. Status says OK (green) or Low (amber, at or below 20%).
* Pounds = Remaining (m³) × 264.172 × 4.24, one decimal. It relies on Capacity being set right on the Cerbo, so 20 lb and 40 lb bottles both work without code changes. No Remaining: `--`.
* Sensor problem (Status not Ok, or no Level): percent and pounds show `--` with a small amber "sensor" note under it, the bar is empty, and Status names the problem in amber with short words that fit the row: No signal (Disconnected), Shorted (Short circuited), Unknown, Config error. The log gives the full Venus name.
* No tank alarms (not asked for; Cerbo tank alarms don't work for every tank type).

### 6.13 Temperatures (1.0.8)

* Only on a display whose config has a SwitchBot token and key. One line per sensor, up to five: name, temperature in °F, humidity. Until some are chosen, the first five thermometers on the account.
* **Choosing them on the display (Sabrina, 2026-12-30; replaces a config line for it):** Settings > Data source > Temperature sensors. It lists every thermometer on the account, five at a time (More), those shown now first. Tap them in the order wanted: each gets its number; tapping again takes it out and the later ones move up. The up arrow at the right of a chosen one moves it up a place, by swapping lines with the one before it. Clear, Cancel and Done sit over the bottom bar. A device alarm closes it without saving. The choice is kept by SwitchBot ID in NVS `settings/sb_ids`, so renaming a sensor doesn't lose it and loading a config over USB keeps it.
* No temperature warnings or colors (Sabrina, 2026-12-30: ignore the fridge warnings).
* An empty battery symbol after the name at 20% battery or less. `--` when a sensor has no reading. One that's no longer on the account is left out.
* Top right: `SWITCHBOT • Updated just now`, or in amber NO WIFI, SWITCHBOT KEY REFUSED, SWITCHBOT NOT ANSWERING or NO SENSORS FOUND. Temperatures turn grey after 5 minutes without a reading.
* One label per column, not per value, to spare LVGL's memory.

### 6.14 Switches (1.0.9)

* Its own button in the bottom bar (Sabrina, 2026-12-30: not behind AC loads; the AC screen stays as it was).
* One line per switch, by name: name, watts, an On/Off button (green when on). One tap switches, no confirmation. `...` until the device confirms. The finger has to press and lift on the same row.
* Five fit. With more, four show and the last row says `1-4 of 8` with More.
* In place of the watts: Overload (the device reports a problem), No answer, or Password. Nothing for a device that doesn't measure. Letters the fonts lack are left out of names.
* Top right: `SHELLY • Updated just now`, or in amber NO WIFI or NO SHELLY FOUND ON WIFI. Doesn't depend on the Cerbo or VRM.
* Two labels, with the buttons drawn by hand, to spare LVGL's memory.

## 7. Security and privacy rules

* Read only for Victron. Never publish to `W/` topics.
* No credentials, tokens, SSIDs or portal IDs in the source code or git. Everything comes from setup and lives in NVS.
* Never print secrets to serial logs. Mask them (for example `Token ****abcd`). Passwords log only as set/empty; the setup WiFi password is shown on screen, never logged.
* NVS is not encrypted in v1, so someone with the board in hand could read the saved values. Turning on ESP32 flash encryption is hard to undo, so it's left out; the read-only VRM user limits the damage.
* Cloud mode always verifies TLS certificates
* No telemetry. The only other servers are GitHub, for update checks (5.7), which receives a plain download request and nothing about the system, and, only with SwitchBot set up, SwitchBot and a time server (5.8).
* Updates install only when signed with Sabrina's key, never to an older version, and roll back if they don't run (5.7). They install on their own while the screen sleeps.
* No notifications, emails or messages sent from the device

## 8. Later (don't build yet)

* **Control the trailer from the 4.3B (decision 2026-12-30, Sabrina; not built).** The 4.3B replaces "read only" (5, 7) with switching from the screen; the goal is the whole trailer. The CYD stays read only for Victron. Shelly switches are on the CYD since 1.0.9 (5.9, 6.14). Mock-up: design/controls_demo.html (made up devices; its CYD part is older than what was built).
  * Shelly plugs and switches: over the trailer WiFi, not Shelly's cloud, so no key is stored and it works offline (Gen2+ `/rpc/...`, Gen1 `/relay/0`; from their documentation, not tested). If a Shelly password is set, the display would need it, and it allows everything.
  * Victron (Quattro mode, shore current limit, generator, Cerbo relays): writes to `W/` topics on the Cerbo, only over the trailer WiFi. The VRM login stays read only.
  * **Confirmation (Sabrina, 2026-12-30):** Shelly plugs and switches act on one tap, no confirmation, whatever is plugged in. Every Victron control asks first.
  * The touch that wakes the screen never switches anything.
  * Proposed rules, to confirm: show a switch as on only after the device says so; nothing switches by itself, after a restart or after a lost connection; a setting that turns control off, and an optional PIN.
  * Still to find out: what's in the trailer to control, and how each thing is switched today.
* Temperatures from Victron sensors (SwitchBot ones: 6.13)
* Battery power and charging
  * Show the display's own battery (added 2026-12-25). If a battery is plugged into the display, show how much power it has left. With no battery, show nothing. Label or place it so it can't be mistaken for the trailer battery. Only on boards that can measure their battery; check each board's hardware first. Where it goes on screen is still to decide.
    * Checked 2026-12-27, from the makers' schematics: neither board can measure a battery as it comes.
    * CYD 2.8: no battery connector or charger. The 4-pin connector by the USB port takes 5 V, not a bare 3.7 V cell. The schematic is for the micro-USB version, so look at our USB-C board to be sure. Maker's figure: about 115 mA at 5 V; others report 100 to 250 mA.
    * Waveshare 4.3B: has a 3.7 V battery connector (under 2000 mAh advised), charger (CS8501) and switch. The battery isn't wired to the ESP32, and the charge lights aren't either. No spare pin. Showing a level needs a small battery gauge chip on its I2C terminals. Draw: 450 mA (wiki) to 550 mA (schematic) at 5 V.
    * Run time, calculated with the screen on and 85% efficiency, not measured: 2000 mAh cell, CYD 5 to 11 h (with an added charger and 5 V booster), 4.3B 2 to 3 h. 10,000 mAh power bank, CYD 1 to 2 days, 4.3B 11 to 14 h.
* Wake on pickup (motion sensor)
* History graphs (VRM API or local)
* Port to other displays, sharing the same data layer: plan in 8.1 (nothing built yet)
* OTA updates: built, see 5.7. Still later: the setup web page below, for the first flash of a new unit. Each unit uses its own read only VRM user and token for its own installation.
* Display Setup for other people: built for Windows (6.9). Still later: a Mac download that needs no PlatformIO or project folder, and registering the Windows program so Windows doesn't warn.
* Setup web page for other people (added 2026-12-25; also asked for on 2026-12-30 so a display can be flashed from a Windows PC, for which the download in 6.9 was chosen instead; the same three steps as Display Setup, 6.9, with nothing to install).
  * The user opens a web address on a computer and plugs the display into it by USB. The page talks to the board through the browser (Web Serial). It can't be served by a new board over WiFi, since a new board has no software yet.
  * Needs desktop Chrome or Edge, not Safari or phones. Say so on the page, and offer the phone setup (6.9) for boards that already have the software.
  * Hosting: static files over HTTPS (Web Serial requires it), such as GitHub Pages. No server, accounts or database.
  * Details go from the browser to the board only, never to the host. No analytics or outside scripts. Optional: save or open a `.conf` file on the user's computer.
  * Installs the released firmware with ESP Web Tools or esptool-js, then writes the `net` values with the same rules as `tools/usb_setup.py` (keep calibration, back up, read back), ported to JavaScript with the same test cases.
  * To check first: whether the page can download files from GitHub releases (if not, host the firmware beside the page), whether VRM's API allows a login test from a web page, and how to help the user pick ILI9341 or ST7789.
* Internet switching from the screen (4.3B board, added 2026-12-25). Starlink goes to the Netgear LM1200 WAN port, LM1200 LAN goes to the router, and the LM1200 SIM is the LTE backup. Try its built in failover first. If a button is still wanted, a 4.3B digital output could drive a relay that cuts Starlink power to force LTE (check output rating first). This breaks the read only rule, so decide that on purpose.
* Standard or Seasonal view (4.3B, added 2026-12-25). A setting picks the view. Standard is the normal Overview. Seasonal puts a scene along the bottom and five cards on top (the Loads card shows AC watts with DC loads under them, such as "DC 69 W"), picked by date (the 4.3B clock chip with a CR927 cell keeps time, set from WiFi). A month with no art shows Standard. No art down the sides. No team or league logos. Art ships with OTA updates. Check that the images fit in flash beside the two OTA slots. Demo: design/seasonal_demo.html (made up data, rough art).
  * Dec to Jan: Christmas lights and snow. Feb: Super Bowl and hearts. Mar: rodeo. Apr to May: desert and Milky Way. Jun to Aug: mountain summer. Sep: Grand Canyon river. Oct: Halloween. Nov: fall.
  * Art drafted so far: Dec to May.
* Upgrade to Arduino core 4.x, after the 4.3B works (added 2026-12-25). Pinned at 3.3.8 for now. On 4.0.0, TFT_eSPI 2.5.43 fails (HSPI_HOST) and ota.cpp fails (mbedtls/sha256.h). Retest OTA on real hardware.

### 8.1 Plan: more than one display (not built; written 2026-11-26)

**Goal.** One firmware code base for the CYD (320 x 240, now), a 5 to 7 inch ESP32-S3 panel (about 800 x 480) and the round 1.46 inch ESP32-S3 (412 x 412). Data, MQTT, setup, NVS and OTA stay shared. The CYD must look and behave exactly as it does today.

**Rules for the work**
* The CYD builds (`cyd_ili9341`, `cyd_st7789`) keep their env names, partition table, NVS layout and `FW_BUILD` strings. Deployed displays ask for `firmware-<FW_BUILD>.bin`, so renaming one would strand them.
* Board layer is chosen at build time (`build_src_filter` per env, plain functions, no virtual calls or runtime detection). The CYD has 82.6 % flash and little static RAM to spare.
* Every phase ends with the CYD built and checked against the baseline (below) before the next starts. One commit per phase.
* Start only from a confirmed working baseline. Open at the time of writing: the bottom-bar taps not responding on the board Sabrina re-flashed (2026-11-26, recalibration pending). Settle that first, or the refactor can't be told apart from it.

**Board layer** (`src/boards/<board>/`, interface in `src/board.h`)
* Display: init, rotation and flip, backlight, the LVGL display with its draw buffers and flush callback, panel log line.
* Input: touch init and the LVGL pointer; calibration only for boards that need it (the CYD's resistive touch).
* A `BoardInfo` with name, width, height, size class, round or not, and capability flags (`flip`, `calibrate`). Settings shows "USB side" and "Recalibrate touch" only when the board has them.
* CYD keeps TFT_eSPI and XPT2046 and moves into `boards/cyd/` as is. TFT_eSPI can't drive RGB or QSPI panels, so the new boards bring their own driver (LovyanGFX, Arduino_GFX or esp_lcd, chosen per board when hardware is picked). That choice stays inside the board folder.
* Per-board `lv_conf` overrides (heap size, which Montserrat sizes) via a board header included from `include/lv_conf.h`. The CYD set stays exactly 10, 12, 14, 18, 24, 36 and 64 KB.

**Size classes and layout**
* `Metrics` per class (`layout.h`): screen size, pad, gap, card pad, radius, nav size and edge, icon size, strip height, and font roles (label, row, value, tile, hero) instead of hard-coded `lv_font_montserrat_12` and so on.
* Classes: **S** 320 x 240 (CYD; today's numbers verbatim), **L** about 800 x 480, **R** round 412 x 412. R needs its own arrangement (content inside the inscribed square, nav not a bottom bar); the screens and nav for L and R are designed in `design/` first.
* Screens build the same widgets for every class and place them with flex or grid using the class's metrics. For S the grid tracks reproduce today's pixels. A screen that can't be made pixel-identical in flex/grid keeps fixed placement for S (and is listed in the Change log), so the CYD never changes to suit the new layout code.
* Assets per class: nav icons from `tools/make_icons.py` at the class's size, logo scaled per class. Only the class's own assets are compiled in, so the CYD doesn't pay flash for the others.
* The round and capacitive boards can swipe, but 6.2 says taps only. Keep taps unless Sabrina decides otherwise.

**Phases**
0. Baseline: confirmed-working 1.0.4 on the CYD, recorded sizes (RAM 37.2 %, flash 82.6 %), and a debug-only pixel hash: with fixed injected data each screen is forced to redraw and the flushed pixels are hashed and printed. Hashes are taken before any change.
1. Board layer for the CYD, no behavior change: move `display`, `touch`, `calibration` into `boards/cyd/`, add `board.h`, split `platformio.ini` into `[common]` and `[cyd]`, shared code stops including TFT_eSPI.
2. Metrics and font roles, S values equal to `theme.h` and the literals now in the screens. `SCREEN_W/H`, `NAV_H` and the literal fonts go through `Metrics`.
3. Screens to flex/grid one at a time (nav, Overview, Battery, Solar, AC, Tanks, Alarms, Settings, Setup, Snooze, update dialogs), hash after each.
4. Release tooling for several boards (see OTA below).
5. Per new board, when its hardware is chosen: env, driver, class layout, assets, first USB flash, then add to the release.

**Files that change** (shared code stays in `src/`)
* Moved to `src/boards/cyd/`: `display.cpp/.h`, `touch.cpp/.h`, `calibration.cpp/.h`; `board.h` becomes the interface and its CYD pins go with the board.
* Edited: `main.cpp` (board init instead of display, touch and calibration calls, `#ifdef WOKWI` moves into the CYD board), `ui.cpp/.h`, `theme.h` (colors stay, sizes move to `Metrics`), `nav.cpp`, `overview_screen.cpp`, `battery_screen.cpp`, `solar_screen.cpp`, `ac_screen.cpp`, `tanks_screen.cpp`, `alarms_screen.cpp`, `settings_screen.cpp`, `setup_screen.cpp`, `snooze.cpp`, `update_ui.cpp`, `include/lv_conf.h`, `platformio.ini`, `tools/make_icons.py`, `tools/make_release.py`, `src/ota.cpp` (one message), README.md, SPEC.md.
* Not touched: `victron_data.*`, `mqtt_link.*`, `net_config.*`, `setup_portal.cpp`, `settings.cpp`, the rest of `ota.cpp`, `include/ota_*.h`, `partitions_ota.csv`.
* New: `src/boards/<board>/` per board, `src/layout.h` (+ `.cpp`), per-board `lv_conf` overrides, per-class icon and logo headers, pixel-hash debug env, and a partition table per board with a different flash size.

**OTA with several boards**
* One version and one tag for all boards. A release holds `manifest.json`, `manifest.sig` and one `firmware-<build>.bin` per board. The manifest's `builds` map gets one key per board; each display reads only its own `FW_BUILD`, so older CYD firmware ignores new keys and keeps working. `MANIFEST_MAX` is 2048 bytes, about 170 per build, so up to about 11 builds fit.
* Signature, SHA-256, no downgrade, rollback and the 60 s rule are unchanged and shared. One signing key for all boards.
* Wrong-board protection: the `FW_BUILD` lookup, plus the ESP image header chip ID (a CYD image on an S3 should be refused by the OTA library; verify on a test board, don't assume).
* A release that lacks a board's build must not show that board an error. Today it says "No <build> in <version>"; change it to quietly count as up to date.
* `make_release.py` reads its build list from `platformio.ini` (a per-env release flag) instead of the hard-coded two, checks each `.bin` fits its board's slot, and builds all or none by default (`--only` for a test build). Each build takes about 5 minutes, so five boards is about 25.
* The first flash of a new board is by USB (its partition table can't be changed over the air). A board with a different flash size gets its own partition CSV; the CYD's never changes, since changing it would need a USB reflash of every unit.
* The refactor itself ships to deployed CYDs as an ordinary release (suggest 1.1.0, new envs exist). Same partition table, so it installs over OTA.

**Risks**
* CYD flash and static RAM headroom: mitigated by link-time selection and by checking size after every phase (stop if flash rises more than about 1 %).
* Pixel drift from flex/grid rounding: pixel hash per screen; fixed placement kept where it can't match.
* Touch, flip and calibration regressions: the code is moved, not rewritten, and checked on the real board after phase 1.
* Hidden CYD assumptions in shared code (64 KB LVGL heap, DMA draw buffer, task pinning to cores 0 and 1, the backlight on GPIO 21): found by building a second board early, in phase 5.
* RGB panels glitch while flash is written or WiFi is busy; fine for auto-install (screen asleep), but a manual install with the screen on may flicker.
* Build flags leaking between boards (TFT_eSPI's `USER_SETUP` flags are global today): they move into the CYD envs only.
* Layout for L and R can't be checked without hardware. Option: a PC simulator env per class (LVGL on SDL). Fiddly on Windows; Sabrina to decide if worth it.
* Specs of the new boards (panel controller, bus, PSRAM, flash size, touch chip, backlight control) are unconfirmed until a board is chosen.

**Decisions for Sabrina**
* Which exact 5 to 7 inch and 1.46 inch boards.
* Nav on the round display, and whether capacitive boards may swipe.
* Version for the refactor release (1.1.0 or 1.0.5).
* PC simulator for L and R layouts, yes or no.
* Release builds all boards (about 25 min) or only the changed ones.

## 9. Build checklist

- [x] Project scaffold, display and touch working, touch calibration saved (confirmed on the device with `cyd_ili9341`, including calibration kept after a power cycle)
- [x] Settings in NVS (confirmed on the device: setting changed on the demo screen kept after a power cycle)
- [x] Setup portal with QR codes (confirmed on the device: QR scan, captive page, save and restart, rerun shows Saved, Cancel)
- [x] Local MQTT: connect, portal ID discovery, keepalive (still to check at the trailer: join, connect, portal ID, paths seen, keepalive every 30s)
- [x] Topic paths verified against the live system (update 5.5) (confirmed over cloud; both MPPTs report)
- [x] Cloud MQTT: broker index, TLS, token login, error status (still to check on the device; can be tested at home by entering home WiFi as trailer WiFi)
- [x] Local first with cloud fallback, and switching back to local (changed to one WiFi, see 5.1 and 5.3; still to check at the trailer: local connects via `venus.local`, and if the Cerbo is briefly unreachable it goes to cloud and back to local within about 2 minutes)
- [x] Overview screen, including Shore/Generator last used (still to check on the device with live data)
- [x] Battery, Solar, AC, Alarms, Settings screens (still to check on the device)
- [x] Bottom nav and alarm dot (still to check on the device)
- [x] Stale data handling (whole-system freshness, see 5.6; still to check on the device)
- [x] Snooze with logo (still to check on the device)
- [x] Low SOC and alarm alerts (still to check on the device; alarm paths to verify in item 5)
- [ ] On device check: nothing cut off, all text readable
- [x] OTA updates from GitHub releases, signed, with tap to install and rollback (5.7) (confirmed on the device: 1.0.1 by tap, 1.0.3 automatically)
- [x] Tanks: Mopeka LPG data, Tanks screen, 7-icon nav, Overview tank strip (5.5, 6.2, 6.3, 6.12) (still to check on the device: the six tank paths in the "seen" log, names and pounds against the bottles, sensor-problem display, strip tap, nothing cut off, LVGL memory)

## 10. Change log

| Date | Change |
|---|---|
| 2026-11-21 | v1 spec written from design sessions |
| 2026-11-21 | Items 1-2 built. UI: LVGL 9.2.2 on TFT_eSPI 2.5.43 (own flush callback, 20-line partial buffer, 48 KB LVGL heap, Montserrat 10/12/14/18/40 only). Display driver is a build flag (`cyd_st7789` default, `cyd_ili9341`); pins and touch bus reused from the old victron-cyd project. Partition `huge_app.csv`. Touch calibration: 3-point affine fit plus a 4th check point (max 8 px error), saved in NVS `touch`; runs on first boot or when the screen is held 3 s at power-up; `calibration_run()` is ready for Settings → Recalibrate touch. Settings in NVS `settings`, range-checked on load, written only on change. A temporary demo screen tests both items until the real screens land. |
| 2026-11-21 | Our board is ILI9341 (confirmed: display works and touch calibration ran with `cyd_ili9341`). Made `cyd_ili9341` the default env; `cyd_st7789` kept for other revisions. |
| 2026-11-21 | Item 3 built: setup portal. `CYD-Setup` WPA2 network with a fresh 10-character password (hardware RNG, no lookalike characters), captive DNS that sends every lookup and unknown path to the form, LVGL QR codes (`LV_USE_QRCODE`, no extra libraries; Arduino WebServer and DNSServer). Values saved to NVS `net`. Added the setup trigger, prefill and Cancel behavior to 6.9, and the unencrypted NVS note to 7. Shared LVGL helpers moved to `src/ui.cpp`. Flash use is now 43% of the 3 MB app slot, RAM 34%. |
| 2026-11-21 | Setup portal confirmed on the device (`cyd_ili9341`): QR join, captive page, save and restart with masked log, rerun prefill and Saved/Replace, Cancel. |
| 2026-11-21 | Items 1-2 fully confirmed on the device: touch calibration and demo screen settings survive a power cycle. |
| 2026-11-22 | Item 4 built: local MQTT (`src/mqtt_local.cpp`). Scans for and joins the hotspot (15s), connects with optional GX username/password, finds the portal ID (discovery first, setup ID fallback), subscribes to the 5.5 paths plus `full_publish_completed`, keepalive as above. A single publish function refuses anything not starting with `R/`. Serial log prints the first value seen per 5.5 path and lists missing paths after each full publish, to help with item 5; portal IDs are masked in logs. Status shows on the demo screen. Added the optional GX username (`mq_user`) to setup. Updated 5.1 and 5.4 from the dbus-flashmq README. |
| 2026-11-22 | Item 12 built: snooze (`src/snooze.cpp`). Logo now flashes for 1s instead of 3s before the backlight turns off. The logo is drawn by LVGL from flash on the top layer, and also catches the waking tap so nothing underneath is pressed. Uses LVGL's inactivity timer and the Snooze setting, so changes take effect immediately. `snooze_wake()` is ready for alarms (item 13). Flash use 48%. |
| 2026-11-22 | Item 6 built: cloud MQTT. `src/mqtt_local.*` became `src/mqtt_link.*`, one task handling both modes with the same subscriptions, keepalive and logging. Cloud: broker `mqttN.victronenergy.com:8883` from the portal ID, TLS verified with the Victron CA (`include/venus_ca.h`), login VRM email + `Token <token>`, "Cloud: VRM token rejected" on MQTT refusal (4/5), TLS errors logged. Email and token masked in logs. Interim local/cloud choice per attempt (see 5.3); switching back while on cloud is item 7. Flash use 51%. |
| 2026-11-22 | Added OTA updates from GitHub Releases, with on-screen approval and signed firmware, to Later. Planned for when Dad's unit is built. |
| 2026-11-22 | Setup network renamed `Victron_CYD` (was `CYD-Setup`). Its password is no longer new each time: it's generated once per device with the hardware RNG, saved as `net/ap_pass` and reused, so it stays out of source. Erasing flash makes a new one. |
| 2026-11-22 | Item 7 built: while on cloud, a background scan every 2 minutes looks for the hotspot and switches to local when it's in range. Failed local attempts with the hotspot visible back the rescan off (2, 4, 8, 16, then 30 min max). |
| 2026-11-22 | Item 8 built, and Settings plus the bottom nav from items 9-10. New data layer (`src/victron_data.*`): the MQTT task parses each 5.5 value into one shared set, with a last-update time per group (battery, solar, AC, Quattro) for item 11; MPPTs are kept by instance and carry their CustomName. Overview, Settings and the nav follow the mockups (details in 6.1-6.3, 6.8). The demo screen is gone; the device boots into Overview. Fonts: Montserrat 24 added for the SOC ring, 40 dropped. Flash use 50%. |
| 2026-11-22 | Battery, Solar and AC / Quattro screens built from the mockups (details in 6.4-6.6). MPPT cards are matched by CustomName, with a fallback for unmatched names. Added AC input voltage (`vebus/<inst>/Ac/ActiveIn/L1/V`) to 5.5 and the subscriptions, unverified like the rest. Montserrat 36 added. LVGL heap 48 KB to 56 KB, with its use logged at boot. Shared row and label helpers moved to `src/ui.cpp`. Flash use 52%, static RAM 37%. |
| 2026-11-22 | Item 11 built, with a change of plan logged in 5.6: freshness is judged for the whole system (link up and any message in the last 30s) instead of per value group, because the Cerbo only publishes on change and steady groups would grey out falsely. The rejected alternative (a full republish every 30s) would cost cloud data. Stale or disconnected data stays on screen in grey with an amber NO CONNECTION / STALE / NO DATA marker. Chosen by Sabrina "for now"; revisit after item 5 if needed. |
| 2026-11-22 | Item 13 built, finishing items 9 and 10: Quattro and battery alarms (0/1/2, Quattro L1 copies merged) and MPPT error codes (non-zero = alarm) are kept in the data layer with readable names; Alarms screen from the mockup; the dot shows any alarm, warning or low SOC; a new or worse device alarm wakes the screen and shows Alarms once. "Since" is shown as a duration, since the display has no clock. Alarms now greys out when data is stale. Corrected 5.5: ErrorCode is an error number, not 0/1/2. |
| 2026-11-22 | Pre-flash review fixes: taps on the active-page bar or the alarm dot in the nav, and on the Data source text or chevron in Settings, were caught by non-interactive containers and did nothing; those containers no longer take taps. Labels that end in "..." no longer redraw every 500 ms. The Alarms "tap for more" line now changes page at once. The net task logs its spare stack after subscribing, to confirm on the device that 12 KB is enough for TLS. |
| 2026-11-22 | Item 5 mostly done from the first cloud boot log: every 5.5 path confirmed (notes in 5.5). Solar power below zero now shows 0. LVGL memory 72% used, net task 8.9 KB stack spare. `logs/` added to .gitignore. Passenger MPPT still to confirm. |
| 2026-11-22 | Item 5 done: Passenger MPPT confirmed. New USB side setting (6.8): Left turns the screen 180 degrees, saved as `flip`; touch is mirrored so no recalibration is needed. Settings rows tightened to fit five. |
| 2026-11-22 | One WiFi instead of two (Sabrina: the Cerbo is on the trailer WiFi, no need for both). Setup has one WiFi, a Cerbo address (default `venus.local`, looked up over mDNS) and VRM. Each attempt joins the WiFi, tries the Cerbo directly, then VRM over the same WiFi. While on cloud, a connection check to the Cerbo every 2 minutes (backing off as before) replaces the hotspot scan, and switching keeps the WiFi up. Old hotspot settings carry over. New status texts: "Cerbo not found on WiFi", "Cerbo broker" / "VRM broker not reachable". Sections 1, 3, 5.1-5.3, 6.9 updated. |
| 2026-11-22 | Fixes from the first device run: the board crashed in a loop when the Cerbo address didn't resolve (MQTT client cleanup before any connect); Settings controls were drawn off to the right and low, clipped to their last button (seen in a photo), now laid out as a flex row. |
| 2026-11-22 | OTA updates built (5.7), moved up from Later at Sabrina's request: two 1.94 MB slots (`partitions_ota.csv`, one USB flash to switch), daily signed-manifest check on GitHub releases, UPDATE label and Install dialog, progress screen, bootloader rollback after 60 s. Signing key made with `tools/ota_keygen.py` (private key outside the repo), releases with `tools/make_release.py`. Logo now one color (solar pink) as a cropped alpha mask, 150 KB to 34 KB. LVGL draw buffer moved from static RAM to the heap to make room. Firmware 1.0.0. |
| 2026-11-22 | Display names, so Sabrina's and Dad's displays parked near each other can't be confused: optional name in setup (`net/name`), setup network `Victron_CYD_<name>` (or a MAC-based suffix before naming), name in the setup title, the Data source menu, the log and the mDNS host name (`cyd-<name>`). Local mode now refuses a Cerbo whose portal ID differs from setup and falls back to cloud (5.4). OTA repo set: `SheMunkee/trailer-display-cyd`. |
| 2026-11-22 | Firmware 1.0.1: first OTA test release (no other changes). |
| 2026-11-22 | Updates install automatically (5.7), Sabrina's call so Dad never has to do anything: checked a minute after boot and daily, installed the next time the screen sleeps, quietly in the dark. Manual Check / Install stays. Signing, no-downgrade and rollback unchanged. Test releases go to a separate test board by USB, no test channel. |
| 2026-11-22 | 1.0.1 installed over WiFi on Sabrina's board (first OTA confirmed on the device). Firmware 1.0.2: automatic updates. |
| 2026-11-22 | Firmware 1.0.3: snooze logo back to the original colors, cropped (69 KB; about 350 KB free in each firmware slot). The one-color logo showed only a black screen on the device; snooze now logs what it does to help find out why if it recurs. |
| 2026-11-22 | Added README.md (build, flash, release, Wokwi) and docs/SETUP.md (end user setup guide for a new display). |
| 2026-11-25 | docs/SETUP.md aligned with the firmware: exact screen and status texts, GX password optional (the display falls back to VRM when it can't read the Cerbo directly, no profile is required), troubleshooting by status line, STALE / NO DATA / NO CONNECTION markers, update check timing. README release steps now say to push before creating the release and to test on a separate test board. No firmware change. |
| 2026-11-25 | Tanks built (moved from Later; temperature stays in Later), firmware 1.0.4. Data: `tank/+/Level, Remaining, Capacity, CustomName, FluidType, Status` (checked against the Venus dbus wiki: Level %, Remaining and Capacity m³, LPG = 8, Status 0 = Ok), new tanks group with its own update time. Tanks screen from the mockup (6.12), nav now 7 icons with Tanks between AC and Alarms (6.2), Overview tank strip with 5-bar levels that opens Tanks (6.3). Decisions (Sabrina): titles drop a trailing "Tank"; sensor problems show `--`, a "sensor" note and short status words; up to two tanks sorted by name; strip hidden when there are no LPG tanks. LVGL heap 56 to 64 KB. OTA repo spelled `shemunkee/trailer-display-cyd` (GitHub's own spelling). docs/SETUP.md updated (31 paths, Tanks screen, Overview strip). |
| 2026-11-26 | Screen mockups moved into the repo as `design/screens.html` with sources in `design/src`, so other projects can reference them. Setup mockup now shows `Victron_CYD_<name>` and "Setup: <name>". No firmware change. |
| 2026-11-26 | Plan added under Later (8.1) for supporting more than one display: board layer, per-size-class layout with flex/grid, one env per board, multi-board OTA releases. Plan only, nothing built, firmware unchanged. |
| 2026-11-26 | Supported boards list added (2.1): one build per board, rectangular and square panels only for now. ELECROW 4.3" 480x272 added as planned; its chip is unconfirmed (listing says both ESP32-S3 and LX6). Docs only, firmware unchanged. |
| 2026-12-18 | Decided (not built): setup values can be loaded over USB from a per-display config file outside the project at the first flash (6.9), to build with the port to a larger board (8). Board not chosen yet: a Waveshare ESP32-S3 touch board (4.3" or 5", 800x480, capacitive), hard-wired to the trailer 12 V through a fused feed. Open question: read-only token as now, or a write-capable one if controls are added (8). No firmware change. |
| 2026-12-25 | Setup over USB built for the CYD (6.9): `tools/usb_setup.py`, tests in `tools/test_usb_setup.py`. No firmware change. Serial speed 115200, since 460800 dropped data on the spare board's cable. |
| 2026-12-25 | Cloud login: new client ID at every start, and 5 minutes between cloud tries after a refused login (5.2, 5.3). Confirmed on the spare board: the refused display connected on its first try and all paths had data. `upload_speed` lowered to 115200 (faster speeds failed through a USB hub). Not released; bump the version with the release. |
| 2026-12-25 | Local mode confirmed on the spare board: `venus.local` found, connected on 1883, portal ID discovered, all paths had data in about 12 s after power-up. It had failed (state -2) because MQTT access was off on the Cerbo. Still to check: a long run on local, and falling back to cloud and returning. |
| 2026-12-25 | Display Setup built for the Mac (6.9): `tools/setup_app.py`, `tools/setup_app.html`, `tools/Display Setup.command`, tests in `tools/test_setup_app.py`. Setup web page for other people specified under Later (8), not built. |
| 2026-12-27 | Display Setup: three screens with Back, Next and Refresh, plug-in detection, pick or make a config, installs the software only when it's older than the latest release, shows passwords and tokens (6.9). Tested with a pretend display only; not yet on a real one. No firmware change. |
| 2026-12-27 | Design only: the Overview's Quattro tile becomes DC Loads, with a DC loads screen opened by tapping it (6.3, 6.3.1), in the 320x240 mockups, both 800x480 Overviews and `design/seasonal_demo.html`. Quattro state stays on the AC screen. Path `system/0/Dc/System/Power` to be verified on the Cerbo (5.5). No firmware change. |
| 2026-12-27 | DC Loads built (6.3, 6.3.1), firmware 1.0.5: tile in place of the Quattro tile, its own screen when tapped, one more path (5.5). Checked in the Mac simulator; not yet on a board, and the path isn't verified on the Cerbo. 1.0.5 also carries the cloud login fix of 2026-12-25. |
| 2026-12-27 | Fixed two memory bugs, both seen on Sabrina's display with a logging build: opening Tanks froze the display (6.2), and every update check failed (5.7). Goes out as 1.0.6. Displays on 1.0.4 or 1.0.5 can't fetch it over WiFi and need it once over USB. Confirmed on Sabrina's display: Tanks opens with both tanks, and the update check reaches GitHub ("up to date"). Installing over WiFi still to be tested. |
| 2026-12-27 | Display Setup: recognizes a config that's already on the display and skips choosing one; says "up to date" or "needs update" (6.9). Tested with pretend displays only. No firmware change. |
| 2026-12-27 | 1.0.7: WiFi and data link off while the screen is off; Alarms or the last page on waking (6.10, 6.11); update check before sleeping only (5.7); share of the total on the AC and DC tiles (6.3); DC load on Battery in place of Time to go, opened by tapping the SOC ring or the DC tile, DC loads screen removed (6.3, 6.4); data status line with age (5.6); sleep photo on one display (6.10); reconnects start with whichever of Cerbo and VRM worked last (5.3). Tested in the simulator and with a pretend WiFi and Cerbo, not yet on a board. |
| 2026-12-30 | 1.0.8, not published: Temperatures page from SwitchBot (5.8, 6.13), with a chooser for the sensors, two optional config lines (6.9), and updates that carry on after a dropped connection (5.7). SwitchBot temperatures and the chooser confirmed on Sabrina's display; the up arrows and the download fix only tested on the Mac so far. Flash 96%, photos included. |
| 2026-12-30 | 1.0.9 (published 2027-01-01 at Sabrina's request, no Shelly at hand to try): Switches page for Shelly plugs and switches on the trailer WiFi, with its own button in the bottom bar (5.9, 6.2, 6.14). Tested in the simulator with pretend Shelly devices, and with a pretend WiFi and Cerbo; not yet on a board or with a real Shelly. Flash 96.7%, all photos kept. |
| 2027-01-01 | Display Setup for Windows tells when a newer version of itself is out and links to it (6.9). Goes out with 1.0.9. Tested on the Mac with pretend answers and against GitHub, not yet as the Windows program. |
