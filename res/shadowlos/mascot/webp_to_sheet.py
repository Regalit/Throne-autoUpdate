# Rebuilds stand.png and run.png from the Android app's deer (shadowlos, app/assets/mascot/
# stand.webp and run.webp: 420x300, transparent, 12 fps; the design library's variant 3).
#
# Our static Qt has no qwebp image plugin, so the frames ship as PNG strips: every frame
# side by side, left to right, each W x H. PNG keeps the alpha, so the deer sits on any card.
#
# Usage: python webp_to_sheet.py <in.webp> <out.png> [height=200]   (needs Pillow)
import sys
from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
height = int(sys.argv[3]) if len(sys.argv) > 3 else 200
im = Image.open(src)
w = round(im.width * height / im.height)
sheet = Image.new('RGBA', (w * im.n_frames, height), (0, 0, 0, 0))
for i in range(im.n_frames):
    im.seek(i)
    sheet.paste(im.convert('RGBA').resize((w, height), Image.LANCZOS), (i * w, 0))
sheet.save(dst, optimize=True)
print(dst, im.n_frames, 'frames', w, 'x', height)
