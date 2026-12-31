#!/usr/bin/env python3
"""Generate the application icons for both utilities."""

from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[1]
SIZES = [(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]


def base() -> tuple[Image.Image, ImageDraw.ImageDraw]:
    image = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
    draw = ImageDraw.Draw(image)
    draw.rounded_rectangle(
        (48, 48, 976, 976),
        radius=190,
        fill=(10, 37, 74, 255),
        outline=(67, 180, 255, 255),
        width=18,
    )
    return image, draw


def draw_lock(draw: ImageDraw.ImageDraw) -> None:
    draw.arc((350, 205, 590, 455), start=180, end=355, fill=(67, 215, 255, 255), width=54)
    draw.line([(575, 330), (650, 250)], fill=(67, 215, 255, 255), width=54)
    draw.rounded_rectangle(
        (320, 430, 620, 760),
        radius=58,
        fill=(18, 83, 140, 255),
        outline=(245, 248, 255, 255),
        width=14,
    )
    draw.ellipse((435, 535, 505, 605), fill=(255, 255, 255, 255))
    draw.rectangle((458, 585, 482, 675), fill=(255, 255, 255, 255))


def folder_icon() -> Image.Image:
    image, draw = base()
    draw.rounded_rectangle((170, 300, 520, 430), radius=55, fill=(255, 193, 64, 255))
    draw.rounded_rectangle(
        (150, 390, 880, 790),
        radius=70,
        fill=(255, 193, 64, 255),
        outline=(255, 224, 150, 255),
        width=14,
    )
    draw_lock(draw)
    return image


def usb_icon() -> Image.Image:
    image, draw = base()
    draw.rounded_rectangle(
        (250, 300, 690, 760),
        radius=70,
        fill=(255, 193, 64, 255),
        outline=(255, 224, 150, 255),
        width=14,
    )
    draw.rounded_rectangle(
        (690, 390, 850, 670),
        radius=38,
        fill=(190, 205, 220, 255),
        outline=(245, 248, 255, 255),
        width=12,
    )
    draw.rectangle((745, 455, 795, 505), fill=(10, 37, 74, 255))
    draw.rectangle((745, 555, 795, 605), fill=(10, 37, 74, 255))
    draw_lock(draw)
    return image


def save(image: Image.Image, folder: str) -> None:
    target = ROOT / folder / "src"
    target.mkdir(parents=True, exist_ok=True)
    image.save(target / "icon.png")
    image.save(target / "app.ico", sizes=SIZES)


if __name__ == "__main__":
    save(folder_icon(), "sblocca-cartella")
    save(usb_icon(), "sblocca-disco-usb")
    print("Icons generated.")
