"""Generate the vector mark and the desktop icon sizes from the same geometry."""

from math import cos, exp, pi, sin
from pathlib import Path
from PIL import Image, ImageDraw

ASSETS = Path(__file__).resolve().parents[1] / "assets"


def points(compact=False):
    columns = 21 if compact else 111
    strands = 4 if compact else 15
    for ix in range(columns):
        u = 2 * ix / (columns - 1) - 1
        envelope = exp(-2.2 * u**4) * max(0, 1 - u**2)
        for iy in range(strands):
            v = iy / (strands - 1)
            phase = pi * (1.1 * u + 0.1) + pi * v
            height = sin(phase) * (0.82 + 0.18 * cos(2 * pi * v))
            height += 0.055 * sin(2 * phase)
            emphasis = abs(cos(phase + 2.4 * u)) ** 4
            x = 128 + u * 115
            y = 128 + envelope * height * 36
            if compact:
                radius = (2.5 + 2.7 * emphasis) * envelope + 0.6
                opacity = 0.64 + 0.36 * emphasis
            else:
                radius = (0.34 + 1.13 * emphasis) * envelope + 0.16
                opacity = (0.4 + 0.6 * emphasis) * (0.38 + 0.62 * envelope)
            yield x, y, radius, opacity


def svg():
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256">',
             '<rect width="256" height="256" rx="33" fill="#060606"/>',
             '<g fill="#fff">']
    for x, y, radius, opacity in points():
        lines.append(f'<circle cx="{x:.2f}" cy="{y:.2f}" r="{radius:.2f}" opacity="{opacity:.2f}"/>')
    lines.extend(["</g>", "</svg>"])
    return "\n".join(lines) + "\n"


def raster(size):
    scale = 4
    canvas = Image.new("RGBA", (size * scale, size * scale))
    draw = ImageDraw.Draw(canvas)
    unit = size * scale / 256
    draw.rounded_rectangle((0, 0, size * scale - 1, size * scale - 1), radius=33 * unit, fill="#060606")
    for x, y, radius, opacity in points(size <= 48):
        color = round(6 + 249 * opacity)
        draw.ellipse(((x-radius)*unit, (y-radius)*unit, (x+radius)*unit, (y+radius)*unit),
                     fill=(color, color, color, 255))
    return canvas.resize((size, size), Image.Resampling.LANCZOS)


def main():
    (ASSETS / "app_icon.svg").write_text(svg(), encoding="utf-8")
    sizes = [16, 24, 32, 48, 64, 128, 256]
    icons = [raster(size) for size in sizes]
    icons[-1].save(ASSETS / "app_icon.png")
    icons[2].save(ASSETS / "app_icon_small.png")
    icons[-1].save(ASSETS / "app_icon.ico", sizes=[(size, size) for size in sizes],
                   append_images=icons[:-1])


if __name__ == "__main__":
    main()
