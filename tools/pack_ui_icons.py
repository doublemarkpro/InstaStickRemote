"""Pack the ImageGen icon atlas into the firmware's M5GFX 4-bit sprites.

Requires Pillow. Run with: python tools/pack_ui_icons.py
"""

from pathlib import Path

from PIL import Image


ROOT = Path(__file__).resolve().parents[1]
ATLAS = ROOT / "assets/ui/stick-icons.png"
OUTPUT = ROOT / "src/ui_icon_bitmaps.inc"
ROWS = (
    ("Offline", "Bluetooth", "Wake", "Power"),
    ("Scan", "Link", "Photo", "Video"),
    ("Timer", "Settings", "Info", "Grid"),
    ("ZoomIcon", "Audio", "Storage", "Sun"),
    ("Unlink", "Modes", "Saved", "SwitchMode"),
)


def pack_sprite(cell, size, padding):
    # Discard the atlas background and quantize luminance as opacity.
    opacity = cell.point(lambda value: min(255, max(0, (value - 16) * 255 // 224)))
    bounds = opacity.getbbox()
    if bounds is None:
        raise ValueError("The icon cell is empty")
    glyph = opacity.crop(bounds)
    glyph.thumbnail((size - 2 * padding, size - 2 * padding), Image.Resampling.LANCZOS)
    sprite = Image.new("L", (size, size))
    sprite.paste(glyph, ((size - glyph.width) // 2, (size - glyph.height) // 2))
    pixels = [(value + 8) // 17 for value in sprite.tobytes()]
    return [(left << 4) | right for left, right in zip(pixels[::2], pixels[1::2])]


def main():
    with Image.open(ATLAS) as image:
        atlas = image.convert("L")
    width, height = atlas.size
    lines = [
        "// Generated from assets/ui/stick-icons.png by tools/pack_ui_icons.py.",
        "// Row-major pixels, two 4-bit opacity levels per byte.",
    ]
    for variant, size, padding in (("Small", 18, 1), ("Large", 52, 4)):
        lines.append(f"constexpr int {variant}IconSize = {size};")
        lines.append(f"constexpr uint8_t {variant}Icons[][{size * size // 2}] = {{")
        for row, names in enumerate(ROWS):
            for col, name in enumerate(names):
                cell = atlas.crop((col * width // 4, row * height // 5,
                                   (col + 1) * width // 4, (row + 1) * height // 5))
                sprite = pack_sprite(cell, size, padding)
                lines.append(f"    {{  // {name}")
                for start in range(0, len(sprite), 16):
                    packed = ", ".join(f"0x{byte:02X}" for byte in sprite[start:start + 16])
                    lines.append(f"        {packed},")
                lines.append("    },")
        lines.extend(("};", ""))
    OUTPUT.write_text("\n".join(lines), encoding="ascii", newline="\n")


if __name__ == "__main__":
    main()
