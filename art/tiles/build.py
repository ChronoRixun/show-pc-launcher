"""Rebuild the game tile art: one card and one sidebar thumb per game.

    python art/tiles/build.py              # every game the launcher lists (LISTED below)
    python art/tiles/build.py 20 26        # only the years named

The art is original: shapes, gradients and SVG noise filters, one shared layout (floodlight
bank, the year number, a small plain-text title, the infield). Each year borrows only the
colour scheme of its game. The one font is Oswald (SIL Open Font License 1.1, see OFL.txt),
the font the launcher ships; it is embedded in each SVG so the sources render alike anywhere.

Writes art/tiles/<year>-card.svg and <year>-thumb.svg, and for a listed game the launcher
assets src/launcher-ui/assets/img/<key>-card.png, -card-2x.png, -thumb.png, -thumb-2x.png.
Other years go to build/tile-art/. Renders with Chrome or Edge headless (set
LAUNCHER_ART_BROWSER to use another one) and needs Pillow for the palette PNGs.
"""
import base64
import math
import os
import random
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
LAUNCHER_UI = os.path.join(REPO, "src", "launcher-ui")
IMG = os.path.join(LAUNCHER_UI, "assets", "img")
OTHER = os.path.join(REPO, "build", "tile-art")
FONT = os.path.join(LAUNCHER_UI, "assets", "fonts", "oswald-latin-wght-normal.woff2")
BROWSERS = [os.environ.get("LAUNCHER_ART_BROWSER", ""),
            os.path.join(os.environ.get("ProgramFiles", ""), "Google", "Chrome", "Application", "chrome.exe"),
            os.path.join(os.environ.get("ProgramFiles(x86)", ""), "Microsoft", "Edge", "Application", "msedge.exe")]
# The games the launcher lists, by the year their art is drawn for.
LISTED = {"15": "show15", "16": "show16", "20": "show20", "21": "show21", "22": "show22", "23": "show23", "24": "show24", "26": "show26"}

FONT_B64 = base64.b64encode(open(FONT, "rb").read()).decode()
FONT_CSS = ("@font-face{font-family:'OswaldTile';font-weight:200 700;"
            "src:url(data:font/woff2;base64,%s) format('woff2');}" % FONT_B64)
LICENCE_NOTE = ("<!-- Original artwork for the show-pc launcher. Font: Oswald, (c) The Oswald Project "
                "Authors, SIL Open Font License 1.1 (see OFL.txt). No official art is used. -->")

# ---------------------------------------------------------------- palettes
# Each year borrows the colour scheme of that year's game, never its logo or images.
YEARS = {
    # 15 and 16 are ports by another author (docs/outside-games.md). Their colours and shapes are our own and
    # come from neither game, and the author's art can replace them.
    "15": dict(  # a day game: clear sky blue, broad sunbeams and a mown outfield
        name="MLB The Show 15", bg=("#1C86CF", "#3FA9E8", "#0A4478"), light=False,
        num_fill="#FFF8E4", num_shadow="#0B3A66", num_echo="#BFE6FF", text="#EAF6FF",
        accent="#FFD23F", accent2="#BFE6FF", line="#F4FBFF", cone="#FFFFFF"),
    "16": dict(  # dusk: burnt orange into dark brown, with the seams of a ball
        name="MLB The Show 16", bg=("#B4480F", "#E8761E", "#3A1406"), light=False,
        num_fill="#FFF4E6", num_shadow="#4A1A07", num_echo="#FFD0A0", text="#FFE9D2",
        accent="#FFC766", accent2="#FFD0A0", line="#FFF1E0", cone="#FFD9A8"),
    "20": dict(  # Show 20: near-black navy with red and royal-blue smoke, white outlined numerals
        name="MLB The Show 20", bg=("#05070F", "#0B1430", "#04050B"), light=False,
        num_fill="#F4F6FA", num_shadow="#B3122B", num_echo="#2F6BFF", text="#C9D3E6",
        accent="#E0283F", accent2="#2F6BFF", line="#E9EEF7", cone="#9DB8FF"),
    "23": dict(  # Show 23: deep purple with magenta / violet / teal swirls and gold numerals
        name="MLB The Show 23", bg=("#1A0833", "#2C0E52", "#0E0420"), light=False,
        num_fill="url(#gold)", num_shadow="#5A1785", num_echo="#FF3FB4", text="#E7D6FF",
        accent="#F5C04A", accent2="#3FD3DB", line="#F3E6FF", cone="#E9C8FF"),
    "24": dict(  # Show 24: white/grey paper, black brush strokes, hot pink / magenta
        name="MLB The Show 24", bg=("#F4F3F1", "#E6E5E3", "#D5D4D3"), light=True,
        num_fill="#121214", num_shadow="#FF1F8F", num_echo="#FF1F8F", text="#2A2A2E",
        accent="#FF1F8F", accent2="#121214", line="#1A1A1E", cone="#FF7CC0"),
    "26": dict(  # Show 26: navy pinstripes with red and white (pinstripes + national-team colours)
        name="MLB The Show 26", bg=("#081634", "#0E2250", "#050C20"), light=False,
        num_fill="#FFFFFF", num_shadow="#C8102E", num_echo="#C8102E", text="#D5DDEE",
        accent="#D71E3A", accent2="#FFFFFF", line="#F2F5FB", cone="#C9D6F5"),
    "21": dict(  # Show 21: charcoal with teal-cyan smoke and paint, a bright gold accent, white numerals
        name="MLB The Show 21", bg=("#16181B", "#23282C", "#0B0C0E"), light=False,
        num_fill="#F4F7F8", num_shadow="#1E8F96", num_echo="#7FE3F0", text="#CFE7EA",
        accent="#F2D21B", accent2="#4CC3C8", line="#E8F2F3", cone="#A6EEF5"),
    "22": dict(  # Show 22: red on red with light motion streaks and white numerals
        name="MLB The Show 22", bg=("#B3161B", "#D42027", "#6A0B0F"), light=False,
        num_fill="#FFFFFF", num_shadow="#5A090D", num_echo="#FFC9C9", text="#FFE6E6",
        accent="#FFFFFF", accent2="#FFC9C9", line="#FFF1F1", cone="#FFC2C2"),
}

W, H = 512, 768


def esc(s):
    return s.replace("&", "&amp;").replace("<", "&lt;")


# ---------------------------------------------------------------- shared pieces
def defs_common(p, uid):
    c0, c1, c2 = p["bg"]
    return f"""
  <linearGradient id="{uid}bg" x1="0" y1="0" x2="0.25" y2="1">
    <stop offset="0" stop-color="{c1}"/><stop offset="0.55" stop-color="{c0}"/><stop offset="1" stop-color="{c2}"/>
  </linearGradient>
  <radialGradient id="{uid}glow" cx="0.5" cy="0.1" r="0.55">
    <stop offset="0" stop-color="{p['cone']}" stop-opacity="{0.30 if p['light'] else 0.42}"/>
    <stop offset="1" stop-color="{p['cone']}" stop-opacity="0"/>
  </radialGradient>
  <linearGradient id="{uid}cone" x1="0" y1="0" x2="0" y2="1">
    <stop offset="0" stop-color="{p['cone']}" stop-opacity="{0.22 if p['light'] else 0.26}"/>
    <stop offset="1" stop-color="{p['cone']}" stop-opacity="0"/>
  </linearGradient>
  <radialGradient id="{uid}vig" cx="0.5" cy="0.45" r="0.75">
    <stop offset="0.55" stop-color="#000" stop-opacity="0"/>
    <stop offset="1" stop-color="#000" stop-opacity="{0.10 if p['light'] else 0.55}"/>
  </radialGradient>
  <linearGradient id="gold" x1="0" y1="0" x2="0.3" y2="1">
    <stop offset="0" stop-color="#FFE7A3"/><stop offset="0.45" stop-color="#F5C04A"/><stop offset="1" stop-color="#C47F14"/>
  </linearGradient>
  <filter id="{uid}soft" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="6"/></filter>
  <filter id="{uid}grain" x="0" y="0" width="100%" height="100%">
    <feTurbulence type="fractalNoise" baseFrequency="0.85" numOctaves="2" seed="7" result="n"/>
    <feColorMatrix type="matrix" values="0 0 0 0 {0 if p['light'] else 1}  0 0 0 0 {0 if p['light'] else 1}  0 0 0 0 {0 if p['light'] else 1}  0 0 0 {0.10 if p['light'] else 0.06} 0"/>
  </filter>
  <filter id="{uid}rough" filterUnits="userSpaceOnUse" x="-100" y="-100" width="2000" height="2000">
    <feTurbulence type="fractalNoise" baseFrequency="0.012 0.06" numOctaves="3" seed="11" result="t"/>
    <feDisplacementMap in="SourceGraphic" in2="t" scale="{7 * (1 if p['light'] else 1):.0f}" xChannelSelector="R" yChannelSelector="G"/>
  </filter>"""


def light_tower(p, cx, top, scale=1.0, uid=""):
    """Floodlight bank with a beam, as on the current Show 23 card."""
    pw, ph = 172 * scale, 62 * scale
    x0, y0 = cx - pw / 2, top
    cols, rows = 6, 3
    cw, chh = 22 * scale, 13 * scale
    gx = (pw - cols * cw) / (cols + 1)
    gy = (ph - rows * chh) / (rows + 1)
    panel = "#141418" if p["light"] else "#0C1220"
    edge = p["accent"] if p["light"] else "rgba(255,255,255,0.18)"
    cells = []
    for r in range(rows):
        for c in range(cols):
            cells.append(f'<rect x="{x0 + gx + c * (cw + gx):.1f}" y="{y0 + gy + r * (chh + gy):.1f}" '
                         f'width="{cw:.1f}" height="{chh:.1f}" rx="{3 * scale:.1f}" fill="#FDFDFF"/>')
    beam = (f'<polygon points="{x0 + 14 * scale:.1f},{y0 + ph:.1f} {x0 + pw - 14 * scale:.1f},{y0 + ph:.1f} '
            f'{cx + 230 * scale:.1f},{H} {cx - 230 * scale:.1f},{H}" fill="url(#{uid}cone)"/>')
    halo = f'<ellipse cx="{cx}" cy="{y0 + ph / 2:.1f}" rx="{150 * scale:.1f}" ry="{110 * scale:.1f}" fill="url(#{uid}glow)"/>'
    return (beam + halo +
            f'<rect x="{x0:.1f}" y="{y0:.1f}" width="{pw:.1f}" height="{ph:.1f}" rx="{8 * scale:.1f}" fill="{panel}" '
            f'stroke="{edge}" stroke-width="{2 * scale:.1f}"/>' + "".join(cells))


def diamond(p, cx=256, home_y=740, half_w=164, depth=118, lw=3.0):
    """Infield in perspective: foul lines, base paths, bases, mound and the outfield arc."""
    home = (cx, home_y)
    first = (cx + half_w, home_y - depth * 0.61)
    second = (cx, home_y - depth)
    third = (cx - half_w, home_y - depth * 0.61)
    ln = p["line"]
    out = []
    # outfield arc (dashed)
    out.append(f'<path d="M -10 {home_y - depth - 70} Q {cx} {home_y - depth - 150} {W + 10} {home_y - depth - 70}" '
               f'fill="none" stroke="{ln}" stroke-opacity="0.35" stroke-width="2" stroke-dasharray="3 7"/>')
    # foul lines run past first and third to the edge
    for b in (first, third):
        dx, dy = b[0] - home[0], b[1] - home[1]
        k = 2.2
        out.append(f'<line x1="{home[0]}" y1="{home[1]}" x2="{home[0] + dx * k:.1f}" y2="{home[1] + dy * k:.1f}" '
                   f'stroke="{ln}" stroke-opacity="0.45" stroke-width="{lw * 0.8:.1f}"/>')
    pts = " ".join(f"{x:.1f},{y:.1f}" for x, y in (home, first, second, third))
    out.append(f'<polygon points="{pts}" fill="none" stroke="{ln}" stroke-opacity="0.9" stroke-width="{lw}" stroke-linejoin="round"/>')
    mx, my = cx, home_y - depth * 0.52
    out.append(f'<ellipse cx="{mx}" cy="{my:.1f}" rx="{half_w * 0.17:.1f}" ry="{depth * 0.075:.1f}" fill="none" '
               f'stroke="{ln}" stroke-opacity="0.55" stroke-width="2"/>')
    for (x, y) in (first, second, third):
        out.append(f'<polygon points="{x},{y - 6} {x + 10},{y} {x},{y + 6} {x - 10},{y}" fill="{ln}"/>')
    hx, hy = home
    out.append(f'<polygon points="{hx - 11},{hy - 7} {hx + 11},{hy - 7} {hx + 11},{hy + 1} {hx},{hy + 8} {hx - 11},{hy + 1}" '
               f'fill="{p["accent"]}"/>')
    return "".join(out)


def number(p, text, cx, baseline, size, shadow_dx, shadow_dy, echo=True, uid=""):
    """The year number: echo outline, offset shadow, main fill."""
    common = (f'font-family="OswaldTile" font-weight="700" font-size="{size}" text-anchor="middle" '
              f'letter-spacing="{-0.01 * size:.1f}"')
    parts = []
    if echo:
        e = size * 0.022
        parts.append(f'<text x="{cx - e:.1f}" y="{baseline - e:.1f}" {common} fill="none" stroke="{p["num_echo"]}" '
                     f'stroke-width="{max(1.2, size * 0.008):.1f}" stroke-opacity="0.85">{text}</text>')
    parts.append(f'<text x="{cx + shadow_dx:.1f}" y="{baseline + shadow_dy:.1f}" {common} fill="{p["num_shadow"]}">{text}</text>')
    parts.append(f'<text x="{cx}" y="{baseline}" {common} fill="{p["num_fill"]}">{text}</text>')
    return "".join(parts)


# ---------------------------------------------------------------- per-year textures
def texture_20(p, uid, w=W, h=H, seed=3):
    # Red smoke rising from the lower left, royal-blue smoke from the upper right.
    return f"""
  <defs>
    <filter id="{uid}smokeR" x="0" y="0" width="100%" height="100%">
      <feTurbulence type="fractalNoise" baseFrequency="0.006 0.011" numOctaves="5" seed="{seed}"/>
      <feColorMatrix type="matrix" values="0 0 0 0 0.80  0 0 0 0 0.05  0 0 0 0 0.12  2.6 0 0 0 -1.05"/>
    </filter>
    <filter id="{uid}smokeB" x="0" y="0" width="100%" height="100%">
      <feTurbulence type="fractalNoise" baseFrequency="0.007 0.012" numOctaves="5" seed="{seed + 6}"/>
      <feColorMatrix type="matrix" values="0 0 0 0 0.12  0 0 0 0 0.30  0 0 0 0 0.95  2.6 0 0 0 -1.05"/>
    </filter>
    <radialGradient id="{uid}mR" cx="0.05" cy="0.85" r="0.85"><stop offset="0" stop-color="#fff"/><stop offset="1" stop-color="#000"/></radialGradient>
    <radialGradient id="{uid}mB" cx="1.0" cy="0.25" r="0.8"><stop offset="0" stop-color="#fff"/><stop offset="1" stop-color="#000"/></radialGradient>
    <mask id="{uid}maskR"><rect width="{w}" height="{h}" fill="url(#{uid}mR)"/></mask>
    <mask id="{uid}maskB"><rect width="{w}" height="{h}" fill="url(#{uid}mB)"/></mask>
  </defs>
  <rect width="{w}" height="{h}" filter="url(#{uid}smokeB)" mask="url(#{uid}maskB)" opacity="0.85"/>
  <rect width="{w}" height="{h}" filter="url(#{uid}smokeR)" mask="url(#{uid}maskR)" opacity="0.95"/>"""


def smooth_path(pts):
    """Catmull-Rom through pts, as cubic Beziers."""
    d = f"M {pts[0][0]:.1f} {pts[0][1]:.1f}"
    for i in range(len(pts) - 1):
        p0 = pts[max(0, i - 1)]; p1 = pts[i]; p2 = pts[i + 1]; p3 = pts[min(len(pts) - 1, i + 2)]
        c1 = (p1[0] + (p2[0] - p0[0]) / 6, p1[1] + (p2[1] - p0[1]) / 6)
        c2 = (p2[0] - (p3[0] - p1[0]) / 6, p2[1] - (p3[1] - p1[1]) / 6)
        d += f" C {c1[0]:.1f} {c1[1]:.1f} {c2[0]:.1f} {c2[1]:.1f} {p2[0]:.1f} {p2[1]:.1f}"
    return d


def ribbon_path(rng, w, h, y0, swing):
    xs = [-0.15, 0.2, 0.5, 0.8, 1.15]
    pts, y = [], y0
    for x in xs:
        pts.append((x * w, y * h))
        y += rng.uniform(-swing, swing)
    if rng.random() < 0.5:
        pts = [(w - x, y) for x, y in pts]
    return smooth_path(pts)


def texture_23(p, uid, w=W, h=H, seed=23):
    # Flowing violet / magenta / teal paint ribbons with thin gold rope lines.
    rng = random.Random(seed)
    s = w / W
    out = [f"""
  <defs>
    <filter id="{uid}paint" filterUnits="userSpaceOnUse" x="-100" y="-100" width="{w + 200}" height="{h + 200}">
      <feTurbulence type="fractalNoise" baseFrequency="0.012 0.03" numOctaves="2" seed="5" result="t"/>
      <feDisplacementMap in="SourceGraphic" in2="t" scale="{9 * s:.1f}" xChannelSelector="R" yChannelSelector="G" result="d"/>
      <feGaussianBlur in="d" stdDeviation="{1.2 * s:.1f}"/>
    </filter>
    <filter id="{uid}haze" filterUnits="userSpaceOnUse" x="-100" y="-100" width="{w + 200}" height="{h + 200}"><feGaussianBlur stdDeviation="{20 * s:.1f}"/></filter>
    <radialGradient id="{uid}calm" cx="0.5" cy="0.47" r="0.6">
      <stop offset="0" stop-color="#fff" stop-opacity="0.35"/><stop offset="0.7" stop-color="#fff" stop-opacity="1"/>
    </radialGradient>
    <mask id="{uid}calmmask"><rect width="{w}" height="{h}" fill="url(#{uid}calm)"/></mask>
  </defs><g mask="url(#{uid}calmmask)">"""]
    ribbons = [(0.18, "#8E3BFF", "#C79BFF", 90), (0.40, "#FF3FB4", "#FFB0E2", 60), (0.62, "#3FD3DB", "#B8F6F8", 42),
               (0.82, "#B03CFF", "#E0B8FF", 80), (0.08, "#FF3FB4", "#FFC2E8", 34), (0.95, "#FF3FB4", "#FFB0E2", 52),
               (0.50, "#7B2FF7", "#B98CFF", 110)]
    for y0, col, hi, wd in ribbons:
        d = ribbon_path(rng, w, h, y0, 0.22)
        out.append(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="{wd * 1.9 * s:.1f}" stroke-opacity="0.30" '
                   f'stroke-linecap="round" filter="url(#{uid}haze)"/>')
        out.append(f'<path d="{d}" fill="none" stroke="{col}" stroke-width="{wd * s:.1f}" stroke-opacity="0.55" '
                   f'stroke-linecap="round" filter="url(#{uid}paint)"/>')
        out.append(f'<path d="{d}" fill="none" stroke="{hi}" stroke-width="{wd * 0.18 * s:.1f}" stroke-opacity="0.40" '
                   f'stroke-linecap="round" filter="url(#{uid}paint)" transform="translate(0 {-wd * 0.18 * s:.1f})"/>')
    for k in range(3):  # gold "rope": a dashed curve with a twin
        d = ribbon_path(rng, w, h, (0.15, 0.55, 0.88)[k], 0.25)
        for off, op in ((0, 0.9), (4 * s, 0.5)):
            out.append(f'<path d="{d}" fill="none" stroke="#F5C04A" stroke-width="{3 * s:.1f}" stroke-opacity="{op}" '
                       f'stroke-dasharray="{7 * s:.1f} {3 * s:.1f}" transform="translate(0 {off:.1f})"/>')
    out.append("</g>")
    return "".join(out)


def brush_stroke(rng, x0, y0, x1, y1, width, color, opacity, uid, bend=0.25):
    """A filled tapered stroke along a curve, roughened, with dry-brush streaks."""
    n = 28
    mx, my = (x0 + x1) / 2, (y0 + y1) / 2
    nx, ny = -(y1 - y0), (x1 - x0)
    ln = math.hypot(nx, ny) or 1
    nx, ny = nx / ln, ny / ln
    b = rng.uniform(-bend, bend) * math.hypot(x1 - x0, y1 - y0)
    cx, cy = mx + nx * b, my + ny * b
    top, bot, mids = [], [], []
    for i in range(n + 1):
        t = i / n
        x = (1 - t) ** 2 * x0 + 2 * (1 - t) * t * cx + t * t * x1
        y = (1 - t) ** 2 * y0 + 2 * (1 - t) * t * cy + t * t * y1
        dx = 2 * (1 - t) * (cx - x0) + 2 * t * (x1 - cx)
        dy = 2 * (1 - t) * (cy - y0) + 2 * t * (y1 - cy)
        l = math.hypot(dx, dy) or 1
        px, py = -dy / l, dx / l
        taper = math.sin(math.pi * min(1, max(0, t * 1.08 - 0.02))) ** 0.45
        wv = width / 2 * taper * (1 + rng.uniform(-0.08, 0.08))
        top.append((x + px * wv, y + py * wv))
        bot.append((x - px * wv, y - py * wv))
        mids.append((x, y, px, py, wv))
    pts = top + bot[::-1]
    d = "M " + " L ".join(f"{x:.1f} {y:.1f}" for x, y in pts) + " Z"
    out = [f'<path d="{d}" fill="{color}" fill-opacity="{opacity}" filter="url(#{uid}rough)"/>']
    # dry-brush streaks trailing off the end
    for k in range(5):
        off = rng.uniform(-0.9, 0.9)
        start = rng.randint(n // 2, n - 4)
        seg = mids[start:]
        d2 = "M " + " L ".join(f"{x + px * wv * off:.1f} {y + py * wv * off:.1f}" for x, y, px, py, wv in seg)
        out.append(f'<path d="{d2}" fill="none" stroke="{color}" stroke-opacity="{opacity * 0.7:.2f}" '
                   f'stroke-width="{rng.uniform(1.5, 4) * width / 90:.1f}" stroke-linecap="round" filter="url(#{uid}rough)"/>')
    return "".join(out)


def texture_24(p, uid, w=W, h=H, seed=24):
    # Painted look: grey wash, big black brush strokes, hot-pink strokes and spatter.
    rng = random.Random(seed)
    s = w / W
    out = [f'<rect width="{w}" height="{h}" fill="#000" opacity="0.04" filter="url(#{uid}rough)"/>']
    strokes = [
        (-0.15, 0.20, 0.55, 0.05, 120, "#C9C8C7", 0.55),
        (0.45, 0.95, 1.15, 0.70, 150, "#CFCECD", 0.50),
        (-0.10, 0.62, 0.40, 0.48, 64, "#121214", 0.92),
        (0.62, 0.16, 1.12, 0.30, 70, "#121214", 0.92),
        (-0.12, 0.40, 0.30, 0.30, 54, "#FF1F8F", 0.95),
        (0.70, 0.52, 1.12, 0.40, 58, "#FF1F8F", 0.95),
        (0.55, 0.90, 1.10, 0.97, 40, "#FF1F8F", 0.90),
        (-0.10, 0.93, 0.35, 0.85, 34, "#121214", 0.85),
        (0.05, 0.08, 0.30, 0.15, 18, "#FF1F8F", 0.85),
    ]
    for x0, y0, x1, y1, wd, col, op in strokes:
        out.append(brush_stroke(rng, x0 * w, y0 * h, x1 * w, y1 * h, wd * s, col, op, uid))
    for _ in range(26):  # spatter
        col = "#FF1F8F" if rng.random() < 0.6 else "#121214"
        out.append(f'<circle cx="{rng.uniform(0, w):.1f}" cy="{rng.uniform(0, h):.1f}" r="{rng.uniform(1, 4.5) * s:.1f}" '
                   f'fill="{col}" opacity="{rng.uniform(0.5, 0.9):.2f}"/>')
    return "".join(out)


def star(cx, cy, r, color, opacity=1.0):
    pts = []
    for i in range(10):
        a = -math.pi / 2 + i * math.pi / 5
        rr = r if i % 2 == 0 else r * 0.42
        pts.append(f"{cx + rr * math.cos(a):.1f},{cy + rr * math.sin(a):.1f}")
    return f'<polygon points="{" ".join(pts)}" fill="{color}" fill-opacity="{opacity}"/>'


def texture_26(p, uid, w=W, h=H, seed=26):
    # Pinstripes over navy, with a red-and-white sash low on the card.
    s = w / W
    step = 17 * s
    out = [f"""
  <defs>
    <pattern id="{uid}pin" width="{step:.2f}" height="10" patternUnits="userSpaceOnUse">
      <rect x="{step / 2 - 0.8 * s:.2f}" width="{1.6 * s:.2f}" height="10" fill="#FFFFFF"/>
    </pattern>
    <linearGradient id="{uid}pinfade" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0" stop-color="#fff" stop-opacity="0.9"/><stop offset="1" stop-color="#fff" stop-opacity="0.35"/>
    </linearGradient>
    <mask id="{uid}pinmask"><rect width="{w}" height="{h}" fill="url(#{uid}pinfade)"/></mask>
  </defs>
  <rect width="{w}" height="{h}" fill="url(#{uid}pin)" opacity="0.13" mask="url(#{uid}pinmask)"/>"""]
    # sash: three bands, red / white / red, crossing behind the infield
    for i, col in enumerate(("#C8102E", "#F2F5FB", "#C8102E")):
        off = i * 17 * s
        x0 = w * 0.70 + off
        out.append(f'<polygon points="{x0:.1f},0 {x0 + 12 * s:.1f},0 {w},{(w - x0 - 12 * s) * 0.9:.1f} {w},{(w - x0) * 0.9:.1f}" '
                   f'fill="{col}" opacity="{0.75 if col != "#F2F5FB" else 0.35}"/>')
    return "".join(out)


def smoke_layer(uid, name, w, h, rgb, seed, cx, cy, r, freq=(0.006, 0.011), opacity=0.9):
    """One coloured smoke cloud faded by a radial mask (the recipe of texture_20)."""
    return f"""
  <defs>
    <filter id="{uid}{name}" x="0" y="0" width="100%" height="100%">
      <feTurbulence type="fractalNoise" baseFrequency="{freq[0]} {freq[1]}" numOctaves="5" seed="{seed}"/>
      <feColorMatrix type="matrix" values="0 0 0 0 {rgb[0]}  0 0 0 0 {rgb[1]}  0 0 0 0 {rgb[2]}  2.6 0 0 0 -1.05"/>
    </filter>
    <radialGradient id="{uid}{name}g" cx="{cx}" cy="{cy}" r="{r}"><stop offset="0" stop-color="#fff"/><stop offset="1" stop-color="#000"/></radialGradient>
    <mask id="{uid}{name}m"><rect width="{w}" height="{h}" fill="url(#{uid}{name}g)"/></mask>
  </defs>
  <rect width="{w}" height="{h}" filter="url(#{uid}{name})" mask="url(#{uid}{name}m)" opacity="{opacity}"/>"""


def texture_21(p, uid, w=W, h=H, seed=21):
    # Charcoal with teal smoke, teal paint strokes and a few gold flecks.
    rng = random.Random(seed)
    s = w / W
    out = [smoke_layer(uid, "smT", w, h, (0.20, 0.70, 0.74), seed, 0.95, 0.30, 0.85),
           smoke_layer(uid, "smT2", w, h, (0.12, 0.45, 0.48), seed + 4, 0.05, 0.90, 0.80, opacity=0.8)]
    strokes = [(-0.12, 0.30, 0.42, 0.20, 70, "#4CC3C8", 0.85), (0.62, 0.62, 1.12, 0.50, 80, "#4CC3C8", 0.80),
               (0.55, 0.12, 1.10, 0.22, 34, "#7FE3F0", 0.75), (-0.10, 0.82, 0.32, 0.94, 40, "#1E8F96", 0.85)]
    for x0, y0, x1, y1, wd, col, op in strokes:
        out.append(brush_stroke(rng, x0 * w, y0 * h, x1 * w, y1 * h, wd * s, col, op, uid))
    for _ in range(30):
        col = "#F2D21B" if rng.random() < 0.25 else ("#7FE3F0" if rng.random() < 0.5 else "#4CC3C8")
        out.append(f'<circle cx="{rng.uniform(0, w):.1f}" cy="{rng.uniform(0, h):.1f}" r="{rng.uniform(1, 4) * s:.1f}" '
                   f'fill="{col}" opacity="{rng.uniform(0.5, 0.9):.2f}"/>')
    return "".join(out)


def texture_22(p, uid, w=W, h=H, seed=22):
    # Red on red: a darker red wedge, a lighter corner and light motion streaks sweeping across.
    rng = random.Random(seed)
    s = w / W
    out = [f'<polygon points="0,{h * 0.62:.1f} {w},{h * 0.34:.1f} {w},{h * 0.52:.1f} 0,{h * 0.86:.1f}" fill="#7A0D12" opacity="0.55"/>',
           f'<polygon points="0,0 {w * 0.55:.1f},0 0,{h * 0.30:.1f}" fill="#E8333A" opacity="0.35"/>']
    for _ in range(34):
        y = rng.uniform(0, h)
        x0 = rng.uniform(-0.2 * w, 0.7 * w)
        ln = rng.uniform(0.15, 0.6) * w
        wd = rng.uniform(1, 5) * s
        col = "#FFFFFF" if rng.random() < 0.45 else "#FF8A8A"
        out.append(f'<line x1="{x0:.1f}" y1="{y:.1f}" x2="{x0 + ln:.1f}" y2="{y - ln * 0.18:.1f}" stroke="{col}" '
                   f'stroke-width="{wd:.1f}" stroke-linecap="round" stroke-opacity="{rng.uniform(0.10, 0.35):.2f}"/>')
    return "".join(out)


def texture_15(p, uid, w=W, h=H, seed=15):
    # Sunbeams fan out from above the light bank; low on the card the outfield is mown in two greens.
    s = w / W
    cx, cy = w * 0.5, -h * 0.05
    out = []
    for k in range(-9, 10):
        if k % 2:
            a, b = math.radians(90 + k * 9.5 - 4.4), math.radians(90 + k * 9.5 + 4.4)
            r = h * 1.6
            out.append(f'<polygon points="{cx:.1f},{cy:.1f} {cx + r * math.cos(a):.1f},{cy + r * math.sin(a):.1f} '
                       f'{cx + r * math.cos(b):.1f},{cy + r * math.sin(b):.1f}" fill="#FFFFFF" opacity="0.13"/>')
    top = h * 0.735
    field = f"M 0 {top:.1f} Q {w / 2:.1f} {top - 62 * s:.1f} {w} {top:.1f} L {w} {h} L 0 {h} Z"
    out.append(f'<defs><clipPath id="{uid}field"><path d="{field}"/></clipPath></defs>'
               f'<g clip-path="url(#{uid}field)"><rect y="{top - 80 * s:.1f}" width="{w}" height="{h}" fill="#1F7A45"/>')
    for k in range(-8, 9, 2):  # mowing stripes, narrow far away and wide near home plate
        x0, x1 = k * 17 * s, k * 78 * s
        out.append(f'<polygon points="{cx + x0:.1f},{top - 62 * s:.1f} {cx + x0 + 17 * s:.1f},{top - 62 * s:.1f} '
                   f'{cx + x1 + 78 * s:.1f},{h} {cx + x1:.1f},{h}" fill="#2F9A58"/>')
    out.append("</g>")
    return "".join(out)


def texture_16(p, uid, w=W, h=H, seed=16):
    # Two large ball seams curve in from the sides, over long low bands of evening light.
    s = w / W
    out = []
    for y, tall, col, op in ((0.30, 0.10, "#FFB45C", 0.20), (0.47, 0.07, "#FFD08A", 0.16), (0.62, 0.13, "#7A2508", 0.45),
                             (0.80, 0.20, "#4A1605", 0.55)):
        out.append(f'<polygon points="0,{h * y:.1f} {w},{h * (y - 0.045):.1f} {w},{h * (y - 0.045 + tall):.1f} 0,{h * (y + tall):.1f}" '
                   f'fill="{col}" opacity="{op}"/>')
    r = h * 0.62
    for side in (-1, 1):
        cx, cy = w / 2 + side * (w * 0.40 + r), h * 0.44
        out.append(f'<circle cx="{cx:.1f}" cy="{cy:.1f}" r="{r:.1f}" fill="none" stroke="#FFF1E0" stroke-opacity="0.75" stroke-width="{4 * s:.1f}"/>')
        for k in range(-17, 18):  # the stitches, each a small V over the seam
            a = (math.pi if side > 0 else 0) + k * 0.062
            x, y = cx + r * math.cos(a), cy + r * math.sin(a)
            nx, ny, tx, ty = math.cos(a), math.sin(a), side * math.sin(a), -side * math.cos(a)  # both seams point up
            for way in (-1, 1):
                out.append(f'<line x1="{x:.1f}" y1="{y:.1f}" x2="{x + (way * nx * 19 + tx * 9) * s:.1f}" y2="{y + (way * ny * 19 + ty * 9) * s:.1f}" '
                           f'stroke="#A81414" stroke-width="{5 * s:.1f}" stroke-linecap="round"/>')
    return "".join(out)


TEXTURES = {"15": texture_15, "16": texture_16, "20": texture_20, "21": texture_21, "22": texture_22, "23": texture_23, "24": texture_24, "26": texture_26}


# ---------------------------------------------------------------- card / thumb
def card_svg(year):
    p = YEARS[year]
    uid = f"c{year}"
    body = []
    body.append(f'<rect width="{W}" height="{H}" fill="url(#{uid}bg)"/>')
    body.append(TEXTURES[year](p, uid))
    body.append(light_tower(p, 256, 46, 1.0, uid))
    body.append(f'<rect width="{W}" height="{H}" filter="url(#{uid}grain)"/>')
    body.append(diamond(p))
    body.append(number(p, year, 256, 500, 330, 10, 10, echo=year != "24", uid=uid))
    # small plain-text title, no logo treatment
    body.append(f'<text x="256" y="560" font-family="OswaldTile" font-weight="500" font-size="25" text-anchor="middle" '
                f'letter-spacing="6" fill="{p["text"]}">{esc(p["name"].upper())}</text>')
    if year == "26":
        for i, dx in enumerate((-24, 0, 24)):
            body.append(star(256 + dx, 586, 7, "#FFFFFF" if i != 1 else p["accent"]))
    else:
        body.append(f'<rect x="226" y="578" width="60" height="4" rx="2" fill="{p["accent"]}"/>')
    body.append(f'<rect width="{W}" height="{H}" fill="url(#{uid}vig)"/>')
    return wrap(W, H, defs_common(p, uid), "".join(body))


def thumb_svg(year, tw=48, th=64):
    """Sidebar icon (24x32 shown; drawn at 48x64 and scaled by the renderer)."""
    p = YEARS[year]
    uid = f"t{year}"
    k = tw / W  # texture scale relative to the card
    body = [f'<rect width="{tw}" height="{th}" fill="url(#{uid}bg)"/>']
    tex = TEXTURES[year](p, uid, tw * 4, th * 4)  # texture drawn at 4x then scaled down for detail density
    body.append(f'<g transform="scale(0.25)">{tex}</g>')
    # tiny light bar at the top
    body.append(f'<rect x="{tw / 2 - 9}" y="4" width="18" height="5" rx="1.5" fill="{"#141418" if p["light"] else "#0C1220"}" '
                f'stroke="{p["accent"] if p["light"] else "rgba(255,255,255,0.35)"}" stroke-width="0.8"/>')
    body.append(f'<rect x="{tw / 2 - 7}" y="5.6" width="14" height="1.8" fill="#FDFDFF"/>')
    body.append(f'<ellipse cx="{tw / 2}" cy="7" rx="22" ry="14" fill="url(#{uid}glow)"/>')
    body.append(number(p, year, tw / 2, th * 0.80, 41, 2.2, 2.2, echo=False, uid=uid))
    body.append(f'<rect x="{tw / 2 - 7}" y="{th - 7}" width="14" height="2.2" rx="1" fill="{p["accent"]}"/>')
    body.append(f'<rect width="{tw}" height="{th}" fill="url(#{uid}vig)"/>')
    return wrap(tw, th, defs_common(p, uid), "".join(body))


def wrap(w, h, defs, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" xmlns:xlink="http://www.w3.org/1999/xlink" '
            f'width="{w}" height="{h}" viewBox="0 0 {w} {h}">\n{LICENCE_NOTE}\n'
            f'<defs><style>{FONT_CSS}</style>{defs}</defs>\n{body}\n</svg>\n')




# ---------------------------------------------------------------- rendering
def browser():
    for path in BROWSERS:
        if path and os.path.exists(path):
            return path
    sys.exit("no Chrome or Edge found: set LAUNCHER_ART_BROWSER")


def render(src, out, w, h, scale, profile):
    url = "file:///" + src.replace("\\", "/")
    cmd = [browser(), "--headless=new", "--disable-gpu", "--hide-scrollbars", "--disable-lcd-text",
           "--font-render-hinting=none", "--no-first-run", "--no-default-browser-check",
           f"--user-data-dir={profile}", f"--force-device-scale-factor={scale}", f"--window-size={w},{h}",
           "--virtual-time-budget=3000", f"--screenshot={out}", url]
    if os.path.exists(out):
        os.remove(out)
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
    if not os.path.exists(out):
        sys.exit("render failed: " + out)


def store(shot, out):
    """Keep a dithered 256-colour palette PNG: no visible banding at about a third of the size."""
    from PIL import Image
    image = Image.open(shot).convert("RGB")
    palette = image.quantize(256, method=Image.Quantize.MAXCOVERAGE)
    image.quantize(palette=palette, dither=Image.Dither.FLOYDSTEINBERG).save(out, "PNG", optimize=True)


def main():
    years = sys.argv[1:] or sorted(LISTED)
    for year in years:
        if year not in YEARS:
            sys.exit(f"no art for {year}: one of {', '.join(sorted(YEARS))}")
    with tempfile.TemporaryDirectory() as scratch:
        profile = os.path.join(scratch, "profile")
        for year in years:
            card = os.path.join(HERE, f"{year}-card.svg")
            thumb = os.path.join(HERE, f"{year}-thumb.svg")
            for path, svg in ((card, card_svg(year)), (thumb, thumb_svg(year))):
                with open(path, "w", encoding="utf-8", newline="") as stream:
                    stream.write(svg)
            if year in LISTED:
                out, name = IMG, LISTED[year]
            else:
                out, name = OTHER, "show" + year
            os.makedirs(out, exist_ok=True)
            for src, suffix, w, h, scale in ((card, "card", W, H, 1), (card, "card-2x", W, H, 2),
                                             (thumb, "thumb", 48, 64, 0.5), (thumb, "thumb-2x", 48, 64, 1)):
                shot = os.path.join(scratch, f"{year}-{suffix}.png")
                render(src, shot, w, h, scale, profile)
                target = os.path.join(out, f"{name}-{suffix}.png")
                store(shot, target)
                print(os.path.relpath(target, REPO).replace("\\", "/"), os.path.getsize(target))


if __name__ == "__main__":
    main()
