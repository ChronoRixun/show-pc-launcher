"""Rebuild the launcher's GitHub social preview (1280x640): the app mark, the title and the game cards.

    py -3.12 -B art/social/build.py

It reads the tile cards from src/launcher-ui/assets/img (written by art/tiles/build.py) and the
shared drawing helpers from art/tiles/build.py, writes art/social/social-preview.svg and renders
art/social/social-preview.png with Chrome or Edge (set LAUNCHER_ART_BROWSER to choose one).
The repository's Settings > Social preview takes the PNG; it is uploaded by hand.
social-preview-four-cards.svg is the earlier preview with the 20, 23, 24 and 26 cards.
"""
import base64
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
IMG = ROOT / "src/launcher-ui/assets/img"
sys.path.insert(0, str(ROOT / "art/tiles"))
from build import defs_common, diamond, render, wrap


def encoded(path):
    return base64.b64encode(path.read_bytes()).decode("ascii")


def social_svg():
    sw, sh = 1280, 640
    p = dict(bg=("#0B111B", "#13203A", "#070B13"), cone="#9CC9FF", line="#DDE8F7", accent="#5CC8FF", light=False)
    uid = "s"
    mark = encoded(IMG / "app-mark-256.png")
    body = [f'<rect width="{sw}" height="{sh}" fill="url(#{uid}bg)"/>']
    body.append(f'<ellipse cx="{sw * 0.72}" cy="-40" rx="620" ry="380" fill="url(#{uid}glow)"/>')
    body.append(f'<rect width="{sw}" height="{sh}" filter="url(#{uid}grain)"/>')
    # infield sweeping under the cards
    body.append(f'<clipPath id="{uid}right"><rect x="540" y="0" width="{sw}" height="{sh}"/></clipPath>'
                f'<g clip-path="url(#{uid}right)"><g transform="translate(560 64) scale(1.55 1.0)" opacity="0.55">'
                f'{diamond(p, cx=256, home_y=560, half_w=230, depth=150, lw=2)}</g></g>')
    # title block
    body.append(f'<image x="88" y="150" width="96" height="96" href="data:image/png;base64,{mark}"/>')
    body.append('<text x="84" y="350" font-family="OswaldTile" font-weight="700" font-size="104" letter-spacing="1" '
                'fill="#F2F6FC">show-pc</text>')
    body.append('<text x="88" y="410" font-family="OswaldTile" font-weight="400" font-size="46" letter-spacing="14" '
                'fill="#5CC8FF">LAUNCHER</text>')
    body.append('<text x="88" y="470" font-family="OswaldTile" font-weight="400" font-size="22" letter-spacing="1.15" '
                'fill="#9FB0C8">MLB The Show 20 · 21 · 22 · 23 · 24 · 26 on PC</text>')
    body.append('<rect x="88" y="494" width="64" height="4" rx="2" fill="#5CC8FF"/>')
    # Fan the cards along a shallow arc.
    years = ["20", "21", "22", "23", "24", "26"]
    cw, step = 130, 119
    ch = 1.5 * cw
    radius = 0.07 * cw
    middle = (len(years) - 1) / 2
    for i, year in enumerate(years):
        progress = (i - middle) / middle
        x = 897 + (i - middle) * step - cw / 2
        y = 338 - ch / 2 + 22 * progress ** 2
        a = 5 * progress
        art = encoded(IMG / f"show{year}-card-2x.png")
        body.append(f'<g transform="rotate({a:g} {x + cw / 2:g} {y + ch / 2:g})">'
                    f'<rect x="{x + 4}" y="{y + 14}" width="{cw}" height="{ch}" rx="{radius}" fill="#000" opacity="0.55" filter="url(#{uid}soft)"/>'
                    f'<image x="{x}" y="{y}" width="{cw}" height="{ch}" href="data:image/png;base64,{art}" clip-path="url(#{uid}clip{year})"/>'
                    f'<clipPath id="{uid}clip{year}"><rect x="{x}" y="{y}" width="{cw}" height="{ch}" rx="{radius}"/></clipPath>'
                    f'<rect x="{x}" y="{y}" width="{cw}" height="{ch}" rx="{radius}" fill="none" stroke="#fff" stroke-opacity="0.14" stroke-width="1.5"/>'
                    f'</g>')
    return wrap(sw, sh, defs_common(p, uid), "\n".join(body))


def main():
    svg = HERE / "social-preview.svg"
    svg.write_text(social_svg(), encoding="utf-8", newline="\n")
    with tempfile.TemporaryDirectory() as scratch:
        render(str(svg), str(HERE / "social-preview.png"), 1280, 640, 1, str(Path(scratch) / "profile"))


if __name__ == "__main__":
    main()
