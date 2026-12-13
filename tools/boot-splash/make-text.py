#!/usr/bin/env python3
"""The boot screen's texts beyond "Starting Zandex" (which is exported from
Figma) as white-on-transparent PNGs in assets/boot, in Inter like it:

  updating@1x.png     "Installing update"           (Setup 12, kernel)
  keepon@1x.png       "Don't turn off your PC"
  digits@1x.png       0123456789 in cells of equal width (percent@1x.png: %)
  ts-*.png            the Troubleshoot menu (iboot, F9; plans/update-service.md)

Needs Pillow (a venv is fine):  python3 tools/boot-splash/make-text.py
then  python3 tools/boot-splash/make-art.py
"""
import os

from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
ASSETS = os.path.join(ROOT, "assets", "boot")
FONTS = os.path.join(ROOT, "assets", "fonts")

TEXTS = [
    # name, text, weight, px
    ("updating", "Installing update", "Medium", 15),
    ("keepon", "Don't turn off your PC", "Regular", 13),
    ("ts-title", "Troubleshoot", "SemiBold", 22),
    ("ts-sub", "Choose how Zandex starts", "Regular", 13),
    ("ts-continue", "Continue to Zandex", "Medium", 14),
    ("ts-goback", "Go back to the previous version", "Medium", 14),
    ("ts-safe", "Start with safe settings", "Medium", 14),
    ("ts-log", "Show the boot log", "Medium", 14),
    ("ts-firmware", "UEFI firmware settings", "Medium", 14),
    ("ts-restart", "Restart", "Medium", 14),
    ("ts-noprev", "No previous version is kept", "Regular", 12),
    ("ts-keys", "Up and Down to choose, Enter to start, Esc to continue", "Regular", 12),
    ("ts-failed", "The new version did not start. Going back in", "Regular", 13),
    ("ts-seconds", "s", "Regular", 13),
    ("ts-hint", "F9: Troubleshoot", "Regular", 12),
    ("percent", "%", "Medium", 15),
]


def render(text, weight, px):
    font = ImageFont.truetype(os.path.join(FONTS, "Inter-%s.ttf" % weight), px)
    left, top, right, bottom = font.getbbox(text)
    ascent, descent = font.getmetrics()
    w, h = right - left + 2, ascent + descent + 2
    im = Image.new("RGBA", (w, h), (255, 255, 255, 0))
    mask = Image.new("L", (w, h), 0)
    ImageDraw.Draw(mask).text((1 - left, 1), text, font=font, fill=255)
    im.putalpha(mask)
    return im


def main():
    for name, text, weight, px in TEXTS:
        render(text, weight, px).save(os.path.join(ASSETS, name + "@1x.png"))
    # digits: one cell per character, all as wide as the widest
    font = ImageFont.truetype(os.path.join(FONTS, "Inter-Medium.ttf"), 15)
    chars = "0123456789"
    cell = max(font.getbbox(c)[2] for c in chars) + 1
    ascent, descent = font.getmetrics()
    mask = Image.new("L", (cell * len(chars), ascent + descent + 2), 0)
    draw = ImageDraw.Draw(mask)
    for i, c in enumerate(chars):
        w = font.getbbox(c)[2]
        draw.text((i * cell + (cell - w) // 2, 1), c, font=font, fill=255)
    im = Image.new("RGBA", mask.size, (255, 255, 255, 0))
    im.putalpha(mask)
    im.save(os.path.join(ASSETS, "digits@1x.png"))
    print("wrote %d pictures to %s (digit cell %d px)" % (len(TEXTS) + 1, ASSETS, cell))


if __name__ == "__main__":
    main()
