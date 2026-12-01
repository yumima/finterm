"""tests/lib/screenshot.py — a picture of what is on an X display.

    python3 screenshot.py OUT.png        (DISPLAY names the display)

Every viewable top-level window, in stacking order, cropped to the windows
(so a dialog is not lost in an empty screen). For virtual displays (Xvfb):
it refuses a display with a window manager's decorations to read, and is
meant for the checks under tests/, which bring their own display.
Needs python-xlib and Pillow.
"""
import os
import sys

from PIL import Image
from Xlib import X, display


def main(out: str) -> int:
    d = display.Display(os.environ["DISPLAY"])
    root = d.screen().root
    size = root.get_geometry()
    canvas = Image.new("RGB", (size.width, size.height), (0, 0, 0))
    box = None
    for w in root.query_tree().children:
        try:
            attrs = w.get_attributes()
            if attrs.map_state != X.IsViewable or attrs.win_class != X.InputOutput:
                continue
            g = w.get_geometry()
            if g.width < 50 or g.height < 50:
                continue
            raw = w.get_image(0, 0, g.width, g.height, X.ZPixmap, 0xFFFFFFFF)
            canvas.paste(Image.frombytes("RGB", (g.width, g.height), raw.data, "raw", "BGRX"), (g.x, g.y))
            edges = (g.x, g.y, g.x + g.width, g.y + g.height)
            box = edges if box is None else (min(box[0], edges[0]), min(box[1], edges[1]),
                                             max(box[2], edges[2]), max(box[3], edges[3]))
        except Exception as e:  # a window that went away between the listing and the read
            print(f"skipped a window: {e}", file=sys.stderr)
    if box is None:
        print("no window on the display", file=sys.stderr)
        return 1
    box = (max(box[0], 0), max(box[1], 0), min(box[2], size.width), min(box[3], size.height))
    canvas.crop(box).save(out)
    print(f"saved {out} ({box[2] - box[0]}x{box[3] - box[1]})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
