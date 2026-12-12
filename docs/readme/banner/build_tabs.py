"""docs/readme/tabs.jpg: the phone pictures two by two, on the banner's background."""
from pathlib import Path
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
SRC = HERE.parent
W, GAP, R, BG, COLS = 1200, 28, 26, (30, 20, 31), 2
names = ['station.jpg', 'widget.jpg', 'upnext.jpg', 'settings.jpg']
pw = (W - GAP * (COLS + 1)) // COLS
rows = (len(names) + COLS - 1) // COLS
ims = [Image.open(SRC / n).convert('RGB') for n in names]
ph = round(ims[0].height * pw / ims[0].width)
out = Image.new('RGB', (W, rows * ph + (rows + 1) * GAP), BG)
for i, im in enumerate(ims):
    im = im.resize((pw, ph), Image.LANCZOS)
    mask = Image.new('L', (pw * 4, ph * 4)); ImageDraw.Draw(mask).rounded_rectangle((0, 0, pw * 4 - 1, ph * 4 - 1), radius=R * 4, fill=255)
    out.paste(im, (GAP + i % COLS * (pw + GAP), GAP + i // COLS * (ph + GAP)), mask.resize((pw, ph), Image.LANCZOS))
out.save(SRC / 'tabs.jpg', quality=88, optimize=True)
print(out.size)
