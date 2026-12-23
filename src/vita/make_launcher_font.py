"""Run with a directory containing Pretendard-Regular.ttf and Pretendard-Bold.ttf. Requires Pillow."""
from pathlib import Path
import sys
from PIL import Image, ImageDraw, ImageFont

def glyph(ch, font, size):
    image = Image.new("L", (size,size))
    draw = ImageDraw.Draw(image)
    ascent, descent = font.getmetrics()
    draw.text((0,(size+ascent-descent)//2),ch,fill=255,font=font,anchor="ls")
    return image.tobytes()

with Path(__file__).with_name("launcher_font.bin").open("wb") as out:
    for cell,px,weight in [(16,15,"Regular"), (24,21,"Regular"), (32,27,"Bold"), (40,35,"Bold")]:
        font = ImageFont.truetype(str(Path(sys.argv[1])/f"Pretendard-{weight}.ttf"), px)
        for i in range(32,127):
            out.write(bytes([round(font.getlength(chr(i)))]))
            out.write(glyph(chr(i), font, cell))
    # A row-sized glyph is reused for Korean file names at other scales.
    font = ImageFont.truetype(str(Path(sys.argv[1])/"Pretendard-Regular.ttf"), 21)
    for i in range(0xac00,0xd7a4):
        a = glyph(chr(i),font,24)
        out.write(bytes((a[j]&240)|(a[j+1]>>4) for j in range(0,len(a),2)))
