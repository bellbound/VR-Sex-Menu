"""The menu's icons, from svg/ and pngs/ to the mod's textures.

    python convert_to_dds.py [--sheet <picture to look at>]

An svg without a png is drawn first. The drawings are grey and see-through; `punch` makes them solid,
stretches their shades and puts a dark edge round them, or they look washed out in the game.
Needs ImageMagick, texconv, Pillow and numpy."""
import argparse
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

HERE = Path(__file__).parent.resolve()
MOD_TEXTURES = HERE.parents[3] / "papyrus" / "mods" / "VR Sex Menu" / "textures" / "VRSexMenu"
AS_DRAWN = {"relocate-ring", "creature", "ostim", "sexlab"}
DARKEST, BRIGHTEST = 75, 255
EDGE = 13  # pixels, of 512


def punch(image):
    pixels = np.asarray(image.convert("RGBA")).astype(float)
    colour, alpha = pixels[..., :3], pixels[..., 3] / 255
    solid = np.clip(alpha / 0.6, 0, 1)
    value = colour.max(2)
    low, high = np.percentile(value[alpha > 0.5], [2, 98])
    stretched = np.clip(DARKEST + (value - low) / max(high - low, 1) * (BRIGHTEST - DARKEST), 60, 255)
    colour = np.clip(colour * (stretched / np.maximum(value, 1))[..., None], 0, 255)
    mask = Image.fromarray((solid * 255).astype("uint8"))
    edge = np.asarray(mask.filter(ImageFilter.MaxFilter(EDGE)).filter(ImageFilter.GaussianBlur(2))) / 255
    colour = colour * solid[..., None] + 12 * (1 - solid[..., None])
    return Image.fromarray(np.dstack([colour, np.maximum(solid, edge) * 255]).astype("uint8"), "RGBA")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sheet")
    parser.add_argument("--to", type=Path, default=MOD_TEXTURES)
    args = parser.parse_args()

    for svg in (HERE / "svg").glob("*.svg"):
        png = HERE / "pngs" / f"{svg.stem}.png"
        if not png.exists():
            subprocess.run(["magick", "-background", "none", str(svg), f"PNG32:{png}"], check=True)

    ready = HERE / "dds" / "from"
    ready.mkdir(parents=True, exist_ok=True)
    icons = {}
    for png in sorted((HERE / "pngs").glob("*.png")):
        image = Image.open(png).convert("RGBA")
        icons[png.stem] = image if png.stem in AS_DRAWN else punch(image)
        icons[png.stem].save(ready / png.name)

    args.to.mkdir(parents=True, exist_ok=True)
    subprocess.run(["texconv", "-nologo", "-f", "BC7_UNORM", "-y", "-o", str(args.to), str(ready / "*.png")],
                   check=True, stdout=subprocess.DEVNULL)
    print(f"{len(icons)} icons in {args.to}")

    if args.sheet:
        sheet = Image.new("RGB", (10 * 140, (len(icons) + 9) // 10 * 140), (96, 72, 48))
        for i, icon in enumerate(icons.values()):
            icon = icon.resize((130, 130))
            sheet.paste(icon, (i % 10 * 140 + 5, i // 10 * 140 + 5), icon)
        sheet.save(args.sheet)


if __name__ == "__main__":
    main()
