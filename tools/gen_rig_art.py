#!/usr/bin/env python3
"""Generates PLACEHOLDER artwork for every rig device.

For each device it writes two files into assets/themes/default/art/rig/:
  <kind>.<name>.svg          a plain placeholder: coloured body, the device name, labelled control spots
  <kind>.<name>.layout.json  where the interactive controls sit on that image

Real artwork replaces only the SVG (and the layout, if controls move). Theme packs can do the
same per device. Each control in the SVG sits in a <g id="control-<param>"> group so a renderer
can find it. Params must match the C++ catalog; tests/test_rig.cpp checks this.

Usage: python3 tools/gen_rig_art.py [output_dir]
"""

import json
import os
import sys

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(os.path.abspath(__file__)), "..", "assets", "themes", "default", "art", "rig")

FONT = "Inter, 'DejaVu Sans', sans-serif"
MIN_ANGLE, MAX_ANGLE = -135.0, 135.0


def K(pid, label):
    return (pid, label, "knob")


def T(pid, label):
    return (pid, label, "toggle")


AMP = [K("gain", "Gain"), K("bass", "Bass"), K("middle", "Middle"), K("treble", "Treble"),
       K("presence", "Presence"), K("master", "Master")]
CAB = [K("mic", "Mic"), K("thump", "Thump"), K("level", "Level")]

# (id, display name, kind, placeholder colour, controls)
DEVICES = [
    ("pedal.hush-gate", "Hush Gate", "pedal", "#3a3f46", [K("threshold", "Threshold"), K("release", "Release")]),
    ("pedal.velvet-squeeze", "Velvet Squeeze", "pedal", "#7b2d5b",
     [K("sustain", "Sustain"), K("attack", "Attack"), K("level", "Level"), K("blend", "Blend")]),
    ("pedal.clean-lift", "Clean Lift", "pedal", "#8a8576", [K("boost", "Boost"), T("bright", "Bright")]),
    ("pedal.verdant-drive", "Verdant Drive", "pedal", "#3f8a4c", [K("drive", "Drive"), K("tone", "Tone"), K("level", "Level")]),
    ("pedal.crimson-grit", "Crimson Grit", "pedal", "#a3242b",
     [K("distortion", "Distortion"), K("filter", "Filter"), K("volume", "Volume")]),
    ("pedal.orbit-fuzz", "Orbit Fuzz", "pedal", "#c2721f",
     [K("fuzz", "Fuzz"), K("bias", "Bias"), K("tone", "Tone"), K("volume", "Volume")]),
    ("pedal.tidepool-chorus", "Tidepool Chorus", "pedal", "#2a8fa6", [K("rate", "Rate"), K("depth", "Depth"), K("mix", "Mix")]),
    ("pedal.spin-phase", "Spin Phase", "pedal", "#5a3fb0", [K("speed", "Speed"), K("depth", "Depth"), K("feedback", "Feedback")]),
    ("pedal.pulse-trem", "Pulse Trem", "pedal", "#1f2a44", [K("rate", "Rate"), K("depth", "Depth"), K("shape", "Shape")]),
    ("pedal.ember-echo", "Ember Echo", "pedal", "#6a4130",
     [K("time", "Time"), K("feedback", "Repeats"), K("tone", "Tone"), K("mix", "Mix")]),
    ("pedal.glasshouse-verb", "Glasshouse Verb", "pedal", "#3d7f8a",
     [K("decay", "Decay"), K("tone", "Tone"), K("predelay", "Pre-delay"), K("mix", "Mix")]),
    ("pedal.fifth-dub", "Fifth Dub", "pedal", "#6b6f5a",
     [K("wow", "Wow"), K("flutter", "Flutter"), K("saturate", "Saturate"), K("failure", "Failure"),
      K("hiss", "Hiss"), K("generation", "Generation"), K("mix", "Mix")]),
    ("amp.bluebird-clean", "Bluebird Clean", "amp", "#1d3557", AMP + [T("bright", "Bright")]),
    ("amp.crown-chime", "Crown Chime 30", "amp", "#5c1a24", AMP),
    ("amp.union-crunch", "Union Crunch", "amp", "#4a4a32", AMP),
    ("amp.obsidian-ht", "Obsidian HT", "amp", "#18181b", AMP + [K("character", "Character")]),
    ("amp.iron-forge", "Iron Forge", "amp", "#3a3634", AMP),
    ("cab.open-112", "Open Back 1x12", "cab", "#6b4a2e", CAB),
    ("cab.closed-412", "Closed Back 4x12", "cab", "#1c1c1e", CAB),
]

SIZES = {"pedal": (300, 480), "amp": (760, 330), "cab": (480, 480)}


def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def control_positions(kind, n, w, h):
    if kind == "pedal":
        cols = 2 if n in (2, 4) else (3 if n > 4 else n)
        rows = (n + cols - 1) // cols
        return [(w * (c + 1) / (cols + 1), 70 + r * 90) for i in range(n) for r, c in [divmod(i, cols)]], 24
    if kind == "amp":
        return [(100 + i * (560 / max(1, n - 1)), h - 70) for i in range(n)], 20
    return [(w * (i + 1) / (n + 1), h - 60) for i in range(n)], 18


def build(dev_id, name, kind, colour, controls):
    w, h = SIZES[kind]
    pos, r = control_positions(kind, len(controls), w, h)
    parts, layout_controls = [], []
    for (pid, label, ckind), (x, y) in zip(controls, pos):
        x, y = round(x), round(y)
        if ckind == "toggle":
            shape = f'<rect x="{x - 8}" y="{y - 15}" width="16" height="30" rx="4" fill="#fff" fill-opacity="0.25" stroke="#fff"/>'
            layout_controls.append(dict(param=pid, kind="toggle", x=x, y=y, w=16, h=30))
        else:
            shape = (f'<circle cx="{x}" cy="{y}" r="{r}" fill="#fff" fill-opacity="0.2" stroke="#fff" stroke-width="2"/>'
                     f'<line x1="{x}" y1="{y}" x2="{x}" y2="{y - r + 4}" stroke="#fff" stroke-width="3" stroke-linecap="round"/>')
            layout_controls.append(dict(param=pid, kind="knob", x=x, y=y, radius=r, minAngle=MIN_ANGLE, maxAngle=MAX_ANGLE))
        parts.append(f'<g id="control-{pid}">{shape}</g>'
                     f'<text x="{x}" y="{y + r + 18}" font-family="{FONT}" font-size="12" fill="#fff" text-anchor="middle">{esc(label)}</text>')

    name_y = (h * (0.70 if len(controls) > 6 else 0.62)) if kind == "pedal" else (h * 0.38 if kind == "amp" else h * 0.42)
    extra, layout_extra = "", {}
    if kind == "pedal":
        extra = (f'<g id="led"><circle cx="{w // 2}" cy="{h - 100}" r="6" fill="#ff4d4d"/></g>'
                 f'<g id="footswitch"><circle cx="{w // 2}" cy="{h - 55}" r="24" fill="#bbb" stroke="#666" stroke-width="3"/></g>')
        layout_extra = dict(led=dict(x=w // 2, y=h - 100, radius=6), footswitch=dict(x=w // 2, y=h - 55, radius=24))
    svg = f"""<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">
  <title>{esc(name)} (placeholder artwork)</title>
  <rect x="4" y="4" width="{w - 8}" height="{h - 8}" rx="18" fill="{colour}" stroke="#ffffff" stroke-opacity="0.35" stroke-width="3" stroke-dasharray="10 6"/>
  <text x="{w / 2}" y="{name_y}" font-family="{FONT}" font-size="{30 if kind == 'amp' else 26}" font-weight="800" fill="#fff" text-anchor="middle">{esc(name)}</text>
  <text x="{w / 2}" y="{name_y + 24}" font-family="{FONT}" font-size="12" fill="#fff" fill-opacity="0.7" text-anchor="middle">placeholder artwork</text>
  {''.join(parts)}
  {extra}
</svg>
"""
    layout = dict(format="freestudio-faceplate", formatVersion=1, device="rig." + dev_id, width=w, height=h,
                  controls=layout_controls, **layout_extra)
    return svg, layout


def main():
    os.makedirs(OUT, exist_ok=True)
    for dev in DEVICES:
        svg, layout = build(*dev)
        with open(os.path.join(OUT, dev[0] + ".svg"), "w") as f:
            f.write(svg)
        with open(os.path.join(OUT, dev[0] + ".layout.json"), "w") as f:
            json.dump(layout, f, indent=2)
            f.write("\n")
    print(f"wrote {len(DEVICES)} placeholder devices to {os.path.normpath(OUT)}")


if __name__ == "__main__":
    main()
