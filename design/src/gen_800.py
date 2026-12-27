"""800 x 480 mockups for the larger board (Waveshare ESP32-S3 4.3"/5").

Writes boards/800_*.dc.html. The CYD (320 x 240) mockups come from gen2.py and
are not touched. Run this, then build_screens.py.

Same colors and icons as the CYD set. Font sizes stay on LVGL's built-in
Montserrat sizes (even numbers, 48 at most) so the firmware can match them.
"""
import os

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "boards")
W, H = 800, 480

BG = "#000000"; CARD = "#111318"; LINE = "#23262f"; TXT = "#F2F2F5"; MUTED = "#9AA0B4"
PINK = "#F0457E"; BLUE = "#7C88F7"; GREEN = "#3FCF8E"; AMBER = "#F5A524"; RED = "#FF5A5F"; TEAL = "#5FC9D6"

ORDER = ["Overview", "Battery", "Solar", "AC", "Tanks", "Alarms", "Settings"]
NAMES = {"Overview": "Overview", "Battery": "Battery", "Solar": "Solar", "AC": "AC",
         "Tanks": "Tanks", "Alarms": "Alarms", "Settings": "Settings"}
ICONS = {
 "Overview": '<path d="M3 11l9-7 9 7v9a1 1 0 0 1-1 1h-5v-6h-6v6H4a1 1 0 0 1-1-1z"></path>',
 "Battery": '<rect x="2" y="7" width="17" height="10" rx="2"></rect><path d="M22 11v2M6 10v4M10 10v4"></path>',
 "Solar": '<circle cx="12" cy="12" r="4"></circle><path d="M12 2v2M12 20v2M4.9 4.9l1.4 1.4M17.7 17.7l1.4 1.4M2 12h2M20 12h2M4.9 19.1l1.4-1.4M17.7 6.3l1.4-1.4"></path>',
 "AC": '<path d="M9 2v6M15 2v6M6 8h12v3a6 6 0 0 1-12 0zM12 17v5"></path>',
 "Tanks": '<path d="M8 8h8a3 3 0 0 1 3 3v7a3 3 0 0 1-3 3H8a3 3 0 0 1-3-3v-7a3 3 0 0 1 3-3z"></path><path d="M8.5 8V4.5h7V8"></path><path d="M10.5 4.5V6.5h3V4.5"></path><path d="M5 14.5h14"></path>',
 "Alarms": '<path d="M6 8a6 6 0 0 1 12 0c0 7 3 9 3 9H3s3-2 3-9M10.3 21a1.94 1.94 0 0 0 3.4 0"></path>',
 "Settings": '<path d="M4 21v-7M4 10V3M12 21v-9M12 8V3M20 21v-5M20 12V3M1 14h6M9 8h6M17 16h6"></path>',
}


def icon(k, size, color):
    return (f'<svg aria-hidden="true" width="{size}" height="{size}" viewBox="0 0 24 24" fill="none" '
            f'stroke="{color}" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">{ICONS[k]}</svg>')


# Two layouts of the same design, so they can be compared side by side.
#   A: the CYD screen scaled up about 2.5x, nothing added.
#   B: same look, using the room: nav labels, a status line, more detail.
S = {
    "A": dict(pad=22, gap=14, cp=16, r=16, nav=80, navlabels=False, status=0,
              f_label=18, f_val=40, f_sub=20, icon=36, ring=210, ring_w=14, f_soc=48, f_ring_sub=20,
              strip=60, f_strip=22, seg=(24, 18)),
    "B": dict(pad=16, gap=12, cp=14, r=14, nav=76, navlabels=True, status=36,
              f_label=14, f_val=32, f_sub=16, icon=28, ring=230, ring_w=14, f_soc=48, f_ring_sub=18,
              strip=52, f_strip=20, seg=(20, 16)),
}


def tabbar(idx, s):
    btns = []
    for i, k in enumerate(ORDER):
        on = i == idx
        col = TXT if on else MUTED
        bg = CARD if on else "transparent"
        bar = (f'<span style="position: absolute; left: 24px; right: 24px; top: 0; height: 4px; '
               f'border-radius: 2px; background: {BLUE}"></span>') if on else ""
        dot = (f'<span style="position: absolute; top: 10px; right: 26px; width: 14px; height: 14px; '
               f'border-radius: 7px; background: {RED}"></span>') if k == "Alarms" else ""
        lab = (f'<span style="font-size: 14px; font-weight: 600; color: {col}">{NAMES[k]}</span>'
               if s["navlabels"] else "")
        btns.append(f'<button aria-label="{NAMES[k]}" style="position: relative; flex: 1; height: 100%; border: 0; '
                    f'border-radius: 12px; padding: 0; background: {bg}; display: flex; flex-direction: column; '
                    f'gap: 4px; align-items: center; justify-content: center; font-family: inherit">'
                    f'{bar}{icon(k, s["icon"], col)}{lab}{dot}</button>')
    return (f'<div style="height: {s["nav"]}px; flex-shrink: 0; box-sizing: border-box; padding: 8px {s["pad"]}px; '
            f'display: flex; gap: 6px; border-top: 1px solid {LINE}">{"".join(btns)}</div>')


def status_line(s):
    if not s["status"]:
        return ""
    return (f'<div style="height: {s["status"]}px; flex-shrink: 0; padding: 0 {s["pad"]}px; display: flex; '
            f'align-items: center; justify-content: space-between; font-size: 16px; color: {MUTED}; '
            f'border-bottom: 1px solid {LINE}">'
            f'<span style="font-weight: 600; color: {TXT}">Trailer</span>'
            f'<span style="display: flex; gap: 18px; align-items: center">'
            f'<span><span style="display: inline-block; width: 10px; height: 10px; border-radius: 5px; '
            f'background: {GREEN}; margin-right: 8px"></span>Local · live</span><span>2:41 PM</span></span></div>')


def val(number, unit, color, size):
    """Number in its color, unit smaller and grey (borrowed from gui-v2)."""
    u = f'<span style="font-size: {round(size * 0.6)}px; color: {MUTED}; font-weight: 600; margin-left: 4px">{unit}</span>' if unit else ""
    return f'<span style="color: {color}">{number}</span>{u}'


def tile(s, lbl, number, unit, sub, color=TXT, vsize=None, extra=""):
    vs = vsize or s["f_val"]
    return (f'<div style="background: {CARD}; border-radius: {s["r"]}px; padding: {s["cp"]}px; box-sizing: border-box; '
            f'display: flex; flex-direction: column; gap: 4px; flex: 1; justify-content: center">'
            f'<div style="font-size: {s["f_label"]}px; font-weight: 600; letter-spacing: 0.06em; color: {MUTED}">{lbl}</div>'
            f'<div style="font-size: {vs}px; font-weight: 700; line-height: 1.15; white-space: nowrap">{val(number, unit, color, vs)}</div>'
            f'<div style="font-size: {s["f_sub"]}px; color: {MUTED}; white-space: nowrap">{sub}</div>{extra}</div>')


def ring(s, soc, watts, volts, color, ttg=None):
    d = s["ring"]
    t = (f'<div style="font-size: {s["f_ring_sub"] - 2}px; color: {MUTED}; margin-top: 6px">{ttg}</div>' if ttg else "")
    return (f'<div style="flex: 1; display: flex; justify-content: center"><div style="width: {d}px; height: {d}px; '
            f'border-radius: {d // 2}px; border: {s["ring_w"]}px solid {color}; box-sizing: border-box; display: flex; '
            f'flex-direction: column; align-items: center; justify-content: center">'
            f'<div style="font-size: {s["f_soc"] + 16}px; font-weight: 700; line-height: 1">{soc}<span style="font-size: {s["f_soc"] - 16}px">%</span></div>'
            f'<div style="font-size: {s["f_ring_sub"]}px; font-weight: 600; color: {color}; margin-top: 6px">{watts}</div>'
            f'<div style="font-size: {s["f_ring_sub"]}px; color: {MUTED}">{volts}</div>{t}</div></div>')


def bars(s, level, low=20):
    lit = -(-level // 20)
    c = AMBER if level <= low else GREEN
    w, h = s["seg"]
    return ('<span style="display: flex; gap: 4px">' +
            "".join(f'<span style="width: {w}px; height: {h}px; border-radius: 4px; background: {c if i < lit else LINE}"></span>'
                    for i in range(5)) + '</span>')


def tank_strip(s, tanks, pct=False):
    items = []
    for name, level in tanks:
        p = (f'<span style="font-size: {s["f_strip"]}px; font-weight: 700; color: {AMBER if level <= 20 else TXT}">{level}%</span>'
             if pct else "")
        items.append(f'<div style="display: flex; align-items: center; gap: 12px">'
                     f'<span style="font-size: {s["f_strip"]}px; font-weight: 600">{name}</span>{bars(s, level)}{p}</div>')
    tank_icon = icon("Tanks", 28, MUTED)
    return (f'<div style="height: {s["strip"]}px; flex-shrink: 0; background: {CARD}; border-radius: {s["r"]}px; '
            f'padding: 0 {s["cp"] + 4}px; display: flex; align-items: center; gap: 36px">{tank_icon}{"".join(items)}</div>')


def screen(s, body, idx):
    return f'''<div style="width: {W}px; height: {H}px; background: {BG}; color: {TXT}; font-family: Inter, system-ui, sans-serif; font-variant-numeric: tabular-nums; display: flex; flex-direction: column; overflow: hidden">
{status_line(s)}
<div style="flex: 1; min-height: 0; padding: {s["pad"]}px; box-sizing: border-box; display: flex; flex-direction: column; gap: {s["gap"]}px">
{body}
</div>
{tabbar(idx, s)}
</div>'''


def write(name, title, inner):
    html = f'''<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<title>{title} screen</title>
<script src="./support.js"></script>
</head>
<body>
<x-dc>
<helmet>
<link href="https://fonts.googleapis.com/css2?family=Inter:wght@400;600;700&amp;display=swap" rel="stylesheet">
<style>
body{{margin:0}}
</style>
</helmet>
{inner}
</x-dc>
<script type="text/x-dc" data-dc-script data-props='{{"$preview":{{"width":{W},"height":{H}}}}}'>
class Component extends DCLogic {{
renderVals() {{
return {{}};
}}
}}
</script>
</body>
</html>
'''
    open(os.path.join(ROOT, f"800_{name}.dc.html"), "w", encoding="utf-8").write(html)


def col(s, *tiles, width):
    return (f'<div style="width: {width}px; flex-shrink: 0; display: flex; flex-direction: column; '
            f'gap: {s["gap"]}px; align-self: stretch">{"".join(tiles)}</div>')


TANKS = [("Driver", 96), ("Passenger", 18)]

# Overview A: the CYD layout, scaled
s = S["A"]
write("Overview_A", "Overview (scaled)", screen(s, f'''<div style="flex: 1; min-height: 0; display: flex; align-items: center; gap: {s["gap"]}px">
{col(s, tile(s, "SHORE", "0", "W", "Off · last used", MUTED), tile(s, "SOLAR", "640", "W", "2.4 kWh today", PINK), width=240)}
{ring(s, 86, "+412 W", "53.2 V", GREEN)}
{col(s, tile(s, "AC LOADS", "228", "W", "1.9 A", BLUE), tile(s, "DC LOADS", "69", "W", "DC system", TEAL), width=240)}
</div>
{tank_strip(s, TANKS)}''', 0))

# Overview B: same look, using the room
s = S["B"]
mppt = (f'<div style="display: flex; gap: 14px; font-size: 14px; color: {MUTED}">'
        f'<span>Driver <b style="color: {TXT}">352</b></span><span>Passenger <b style="color: {TXT}">288</b></span></div>')
write("Overview_B", "Overview (uses the room)", screen(s, f'''<div style="flex: 1; min-height: 0; display: flex; align-items: center; gap: {s["gap"]}px">
{col(s, tile(s, "SHORE", "0", "W", "Off · last used", MUTED), tile(s, "SOLAR", "640", "W", "2.4 kWh today", PINK, extra=mppt), width=250)}
{ring(s, 86, "+412 W", "53.2 V", GREEN, ttg="Charging · Bulk")}
{col(s, tile(s, "AC LOADS", "228", "W", "1.9 A · 120 V", BLUE), tile(s, "DC LOADS", "69", "W", "DC system", TEAL), width=250)}
</div>
{tank_strip(s, TANKS, pct=True)}''', 0))

print("wrote 800_Overview_A, 800_Overview_B")
