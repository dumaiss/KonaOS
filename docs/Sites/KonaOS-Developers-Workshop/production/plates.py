"""Draw the ink separations and the four explanatory plates at double scale."""
from pathlib import Path
from math import exp, sin
from PIL import Image, ImageDraw, ImageFont

root = Path(__file__).resolve().parent
out = root / "plates"
out.mkdir(exist_ok=True)
fonts = root.parents[1] / ".agents/skills/canvas-design/canvas-fonts"
ink, paper, pale, ocean, copper = "#241f1c", "#fbf6e9", "#e6daBF", "#166665", "#a24e29"
def font(name, size):
    return ImageFont.truetype(str(fonts / (name + ".ttf")), size)
def txt(x,y,s,size=29, color=ink, name="InstrumentSans-Regular"):
    d.text((x,y), s, font=font(name,size), fill=color)
def bar(x,y,w,h,color):
    d.rectangle((x,y,x+w,y+h),fill=color)
def save(n):
    im.save(out / (n+".png"),optimize=True)

im = Image.new("RGB",(1280,630),ink)
d = ImageDraw.Draw(im)
for r in range(48):
    points = []
    for j in range(113):
        x=80+j*10
        u=j/112
        ridge=exp(-((u-.6+.08*sin(r/11))/.22)**2) + .33*exp(-((u-.28)/.105)**2)
        y=round((113+8*r-74*ridge-31*ridge*sin(j/7+r/9))/4)*4
        if points: points.append((x,points[-1][1]))
        points.append((x,y))
    d.line(points,fill=("#efab71" if r%8<4 else "#62ada3"),width=3)
for j in range(0,113,7):
    x=80+j*10
    d.line((x,529,x,538 if j%14==0 else 534), fill=pale,width=2)
txt(78,555,"00h",21,pale,"DMMono-Regular")
txt(1036,555,"FFh",21,pale,"DMMono-Regular")
save("cover")

im=Image.new("RGB",(1280,425),paper);d=ImageDraw.Draw(im)
txt(45,22,"A row sum in two independent windows",41,name="CrimsonPro-Bold")
for i in range(8):
    x=48+148*i
    col=ocean if i==2 else copper if i==4 else "#d7cbb8" if i<7 else "#82786e"
    bar(x,134,139,78,col)
    txt(x+14,154,f"{8192*i:04X}h",25,"white" if i in (2,4,7) else ink,"DMMono-Regular")
for i,lines in [(2,("DATA","row[0..15]")),(4,("CODE","sum_row")),(7,("Common","gate"))]:
    x=48+148*i
    d.line((x+14,214,x+14,247),fill=ink,width=2)
    txt(x,258,lines[0],26);txt(x,302,lines[1],22,ocean,"DMMono-Regular")
txt(48,365,"Eight equal bands, each 2000h bytes wide. The stack occupies the high end of page 6.",25)
save("windows")
im=Image.new("RGB",(1280,387),paper);d=ImageDraw.Draw(im)
txt(45,20,"Budget VRAM by scanline",42,name="CrimsonPro-Bold")
for r in range(2):
    y=126+r*102; x=226
    txt(50,y+11,"Page "+str(r),30)
    bar(x,y,794,61,ocean);bar(x+798,y,165,61,pale)
    txt(x+20,y+13,f"Visible rows   {r*256}–{r*256+211}",27,"white")
    txt(x+811,y+15,f"{r*256+212}–{r*256+255}",24)
txt(226,326,"Shared spare rows must accommodate any atlas, saved rectangles and pointer reservations.",22)
save("vram")
im=Image.new("RGB",(1280,370),paper);d=ImageDraw.Draw(im)
txt(45,22,"Anatomy of BELLS.KPR",42,name="CrimsonPro-Bold")
for i,lab in enumerate(["Header","BELL.ZTR","BELL.ZTR","Catalog"]):
    x=48+i*297
    txt(x,117,f"Record {i}",23,ocean,"DMMono-Regular")
    bar(x,160,286,76,pale if i in (0,3) else ocean)
    if i==2:bar(x+40,160,246,76,"#cec5b8")
    if i!=2:txt(x+15,182,lab,27,ink if i in (0,3) else "white")
    else:txt(x+59,183,"unused capacity",24)
txt(48,280,"512 bytes per record. The score uses one full record and 71 bytes of the next.",27)
save("pack")
im=Image.new("RGB",(1280,380),paper);d=ImageDraw.Draw(im)
txt(45,20,"One order ahead",42,name="CrimsonPro-Bold")
for i,label in enumerate(["Foreground","Music tick"]):
    txt(50,132+i*85,label,29)
bar(263,126,235,60,copper);txt(275,139,"Prepare order 0",25,"white")
bar(520,126,282,60,copper);txt(535,139,"Refill order 1",25,"white")
bar(505,210,349,61,ocean);txt(523,226,"Consume order 0",26,"white")
bar(860,210,332,61,ocean);txt(877,226,"Consume order 1",26,"white")
txt(264,310,"Publish the complete buffer before the tick engine reaches the order boundary.",24)
save("tick")
