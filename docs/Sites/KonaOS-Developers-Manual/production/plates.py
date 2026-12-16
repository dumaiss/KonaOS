"""Original edition plates. Coordinates in plate pixels, lettering in bundled fonts."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont
from math import cos, sin, pi

P=Path(__file__).resolve().parent
F=P.parents[1]/'.agents/skills/canvas-design/canvas-fonts'
navy='#15293c'
paper='#f6f5ee'
ink='#182f41'
teal='#186a68'
aqua='#81c5bb'
amber='#d98a4a'
ochre='#975025'
muted='#4a6067'
stroke='#b6c7c2'
def font(name,size):
    return ImageFont.truetype(str(F/(name+'.ttf')),size)
def label(x,y,s,size=27,col=ink,face='InstrumentSans-Regular',anchor=None):
    d.text((x,y),s,font=font(face,size),fill=col,anchor=anchor)
def mono(x,y,s,size=24,col=muted):
    label(x,y,s,size,col,'IBMPlexMono-Regular')
def plate(i,s,h):
    global im,d
    im=Image.new('RGB',(1280,h),paper)
    d=ImageDraw.Draw(im)
    mono(42,30,'FIG. '+i,24,ochre)
    label(202,17,s,42,ink,'CrimsonPro-Bold')
    d.line((42,81,1238,81),stroke,2)
def save(name):
    im.save(P/'plates'/(name+'.png'),optimize=True)
def box(x,y,w,h,bg,lg,fg=ink):
    d.rounded_rectangle((x,y,x+w,y+h),radius=6,fill=bg)
    label(x+w/2,y+h/2,lg,30,fg,'InstrumentSans-Bold','mm')
def arrow(x1,y,x2,c=teal):
    d.line((x1,y,x2,y),c,4)
    d.polygon([(x2,y),(x2-14,y-8),(x2-14,y+8)],fill=c)
plate('01','Who owns the processor?',345)
for x,t in [(225,'launch'),(615,'child runs'),(1000,'return')]:
    mono(x,104,t)
label(43,164,'Parent',30)
label(43,237,'Child',30)
box(221,159,207,54,navy,'running',paper)
box(433,159,515,54,'#e1e4de','suspended')
box(953,159,276,54,navy,'resumes',paper)
box(433,229,515,54,teal,'fresh image and stack',paper)
d.line((428,213,439,229),ochre,5)
d.line((938,229,957,214),ochre,5)
mono(221,296,'EXEC retains the parent until exit or fault.',23)
save('lifetime')
plate('02','One address space, eight windows',490)
for n in range(8):
    x=44+n*150
    base=n*8192
    mono(x,126,f'{base:04X}h',26)
    col=[navy,'#c6d3cf',teal,teal,'#a6612f','#a6612f','#c6d3cf',navy][n]
    box(x,180,139,130,col,str(n),paper if n not in (1,6) else navy)
for x,w,s in [(44,139,'Low'),(194,139,'Home'),(344,289,'DATA zone'),(644,289,'CODE zone'),(944,139,'Home'),(1094,139,'Common')]:
    d.line((x,332,x+w,332),ink,3)
    label(x+w/2,368,s,27,ink,'InstrumentSans-Regular','mm')
mono(44,426,'Example zones: pages 2–3 for data, 4–5 for code. Each window holds 2000h bytes.',23)
save('map')
plate('03','A pointer has a shorter life than its object',410)
for y,t,start,end,c in [(163,'Owned object',248,1236,navy),(239,'Prepared view',402,1095,teal),(315,'Visible pointer',604,889,ochre)]:
    label(43,y-12,t,26)
    d.rounded_rectangle((start,y-8,end,y+21),radius=8,fill=c)
for x,t in [(248,'allocate'),(402,'prepare'),(604,'open'),(889,'close'),(1066,'release'),(1212,'free')]:
    mono(x-26,103,t,22)
    d.line((x,143,x,154),muted,2)
mono(248,367,'Only the open interval authorizes dereferencing the pointer.',22)
save('views')
plate('04','Rows in the V9958 bitmap',385)
for i in range(2):
    x=50+i*610
    mono(x,111,'PAGE '+str(i))
    y=164; w=584
    d.rectangle((x,y,x+w,y+86),fill=teal if i==0 else navy)
    label(x+20,y+22,f'{i*256}–{i*256+211}   visible picture',33,paper,'InstrumentSans-Bold')
    d.rectangle((x,y+92,x+w,y+143),fill='#e2d0b4')
    label(x+20,y+100,f'{i*256+212}–{i*256+255}   off-screen band',26,ink)
mono(50,335,'Page flip selects a picture. Bitmap commands address a row in the complete layout.',22)
save('video')
plate('05','Decoded PCM ring at 16,000 samples/s',410)
for i in range(8):
    x=47+149*i
    col='#e3e5dd' if i==7 else (navy if i%2==0 else teal)
    box(x,151,137,103,col,str(i),ink if i==7 else paper)
    if i<7:mono(x+23,272,'16 ms',24)
    else:mono(x+12,272,'reserve',24)
mono(48,106,'Eight pages  /  256 decoded samples per page',24)
label(48,329,'Seven available pages × 16 ms = 112 ms at maximum fill.',30,ink,'InstrumentSans-Bold')
save('audio')

im=Image.new('RGB',(1280,630),navy);d=ImageDraw.Draw(im)
# Eight stepped plates echo the CPU windows. Per-plate ticks follow bit positions.
for i in range(8):
    x=69+i*122; y=220-i*16
    pts=[(x,y),(x+163,y-66),(x+274,y+25),(x+109,y+91)]
    color=['#2a6571','#356f78','#40828a','#509895','#65ada8','#85c6b8','#cbab71','#e09b59'][i]
    d.polygon([(a,b+81) for a,b in pts],fill='#101e2e')
    d.polygon([pts[3],pts[2],(pts[2][0],pts[2][1]+76),(pts[3][0],pts[3][1]+76)],fill='#243d4a',outline=color,width=2)
    d.polygon(pts,fill=color,outline=navy,width=3)
    for j in range(1,8):
        u=j/8
        xx=x+int(163*u);yy=y-int(66*u)
        d.line((xx,yy,xx+109,yy+90),fill=navy,width=2)
    kx=pts[3][0]+11;ky=pts[3][1]+82
    d.line((kx,ky,kx,ky+44+i*16),fill='#779697',width=2)
    mono(kx-17,425,f'{i:02}',24,aqua)
d.line((55,498,1224,498),fill='#739397',width=2)
mono(62,521,'0000h',24,aqua)
label(640,539,'ZE P H Y R – 8 0'.replace('ZE P','Z E P'),22,paper,'IBMPlexMono-Regular','mm')
mono(1136,521,'FFFFh',24,aqua)
save('cover')

plate('06','Two ways to keep a selection visible',708)
for x,name,title in [(48,'tui-dialog','Clipped text surface'),(662,'gfx-mouse','Exclusive bitmap session')]:
    mono(x,103,title,27,ink)
    capture=Image.open(P/'plates'/(name+'.png')).convert('RGB')
    capture.thumbnail((567,498),Image.Resampling.NEAREST)
    im.paste(capture,(x,165))
label(48,646,'Reverse cell attribute',26,muted)
label(662,646,'Graphics pointer',26,muted)
save('displays')

plate('07','Two 4 KiB refills against a 20 ms budget',364)
x0,x1=370,1200
scale=(x1-x0)/80
for ms in [0,20,40,60,80]:
    x=round(x0+ms*scale)
    d.line((x,141,x,288),stroke,2)
    label(x,311,str(ms)+' ms',24,muted,'InstrumentSans-Regular','mm')
for y,value,name,color in [(164,15.7988,'Block-cache hit',teal),(234,70.6728,'Cache-populating miss',navy)]:
    label(42,y+16,name,27,ink,'InstrumentSans-Bold','lm')
    end=round(x0+value*scale)
    d.rectangle((x0,y,end,y+33), fill=color)
    label(end-6,y+16,f'{value:.1f}',24,paper,'InstrumentSans-Bold','rm')
deadline=round(x0+20*scale)
d.line((deadline,137,deadline,282),ochre,4)
label(deadline,116,'20 ms deadline',26,ochre,'InstrumentSans-Bold','mm')
save('refill-cost')

# Lettered inserts preserve the figure numbers of the first edition.
def band(x1, x2, y, h, color, text='', fg=paper, size=30):
    d.rectangle((x1, y, x2-2, y+h), fill=color)
    if text:
        label((x1+x2)/2, y+h/2, text, size, fg, 'InstrumentSans-Bold', 'mm')


plate('02a', 'Two status words in one CALL', 388)
# Both bands share a scale, so frame +30 sits exactly above CALL +40.
origin, unit = 47, 27
def offset(n):
    return origin+n*unit

mono(origin, 101, 'CALL  /  44 bytes', 26, ink)
for start, stop, fill, word, color in [
        (0,10,navy,'Call arguments',paper),
        (10,42,teal,'Embedded IPC frame',paper),
        (42,44,ochre,'',paper)]:
    band(offset(start),offset(stop),174,62,fill,word,color)
for n in [0,10,42]:
    mono(offset(n),138,'+'+str(n),24)
d.line((offset(10),237,offset(10),291),teal,2)
d.line((offset(42)-2,237,offset(42)-2,291),teal,2)
mono(origin,295,'FRAME',26,ink)
mono(origin,328,'32 bytes',24)
for start,stop,color,word in [(0,6,navy,'Prefix'),(6,30,teal,'Payload'),(30,32,ochre,'')]:
    band(offset(10+start),offset(10+stop),293,54,color,word)
for n in [0,6,30]:
    mono(offset(10+n),257,'+'+str(n),24)
# Leader below the frame runs to the centre of the status word.
x=offset(41)
d.line((x,348,x,369,offset(34),369),ochre,2)
label(offset(34)-9,368,'Frame status',25,ochre,'InstrumentSans-Bold','rm')
d.line([(offset(44)-1,203),(1253,203),(1253,118),(offset(39),118)],fill=ochre,width=2)
label(offset(39)-9,117,'CALL status',25,ochre,'InstrumentSans-Bold','rm')
save('call-frame')

plate('03a', 'Across a single CODE zone', 414)
# Read left to right; each vertical move changes where the CPU fetches code.
for y,word in [(168,'Permanent'),(279,'CODE zone')]:
    label(44,y,word,27,ink,'InstrumentSans-Bold','lm')
    d.line((207,y,1230,y),stroke,2)
for x1,x2,word,color in [(207,410,'A calls B',teal),(580,843,'B executes',ochre),(1022,1230,'A resumes',teal)]:
    band(x1,x2,251,57,color,word)
for x1,x2,word in [(358,623,'ENTER B'),(790,1064,'LEAVE B')]:
    band(x1,x2,140,57,navy,word)
# Corners distinguish the two returns from the entry into B.
def route(x1,y1,x2,y2):
    mid=(y1+y2)//2
    d.line([(x1,y1),(x1,mid),(x2,mid),(x2,y2)],fill=ink,width=4)
    direction=1 if y2>y1 else -1
    d.polygon([(x2,y2),(x2-8,y2-13*direction),(x2+8,y2-13*direction)],fill=ink)
for coords in [(354,251,412,198),(568,198,630,251),(781,251,842,198),(1008,198,1077,251)]:
    route(*coords)
label(490,112,'Map B',25,muted,'InstrumentSans-Regular','mm')
label(927,112,'Restore A',25,muted,'InstrumentSans-Regular','mm')
d.line((479,347,936,347),ochre,3)
for x in (479,936):
    d.ellipse((x-5,342,x+5,352),fill=ochre)
label(707,380,'Activation cookie for this call',26,ochre,'InstrumentSans-Bold','mm')
save('code-crossing')

plate('03b', 'Three ways to meet a clock', 467)
# Follow each lane separately. Column alignment compares stages, not elapsed time.
mono(313,101,'WHEN',24)
mono(728,101,'WHERE THE WORK RUNS',24)
for y,title,color,trigger,where,detail in [
        (149,'Foreground poll',teal,'Loop calls timer_now','Foreground loop','Compare the snapshot with a saved count.'),
        (246,'Deferred event',navy,'Eligible delivery boundary','Permanent process stack','Push a 22-byte frame and enter the trampoline.'),
        (343,'RT NMI',ochre,'IOC clock, even under DI','Common F000h–FCFFh','Registered handler returns with RETN.')]:
    d.line((46,y+83,1235,y+83),stroke,2)
    band(46,290,y,62,color,title,size=27)
    label(313,y+31,trigger,27,ink,'InstrumentSans-Regular','lm')
    arrow(647,y+31,701,color)
    label(728,y+14,where,29,ink,'InstrumentSans-Bold','lm')
    label(728,y+56,detail,23,muted,'InstrumentSans-Regular','lm')
save('timing-tiers')

plate('04a', 'Four pixels share one chroma pair', 443)
mono(48,100,'ONE PIXEL BYTE',24)
for x1,x2,color,word in [(48,644,navy,'7–4   Y / palette'),(644,792,ochre,'3   A'),(792,1232,teal,'2–0   J/K share')]:
    band(x1,x2,143,56,color,word)
mono(48,224,'ALIGNED GROUP  /  palette overlay at pixel 1',24)
for i,(name,share) in enumerate([('YJK','K[2:0]'),('Palette','K[5:3]'),('YJK','J[2:0]'),('YJK','J[5:3]')]):
    x=48+i*296
    band(x,x+296,268,56,ochre if i==1 else navy,f'{i}   {name}',size=28)
    band(x,x+296,327,49,teal,share,size=26)
d.line([(48,383),(48,394),(1230,394),(1230,383)],fill=teal,width=3)
label(640,420,'Shared K and J still use the low bits of all four bytes.',27,teal,'InstrumentSans-Bold','mm')
save('chroma')

plate('04b', 'Two lives of a KRES file', 401)
# Equal record widths in both bars.  The abandoned extent never enters the copy.
unit=131
x0=48
def records(first, end, y, color, text, fg=paper):
    band(x0+first*unit,x0+end*unit,y,61,color,text,fg,26)
mono(48,103,'MUTABLE  /  record 0 selects catalog B',25,ink)
for start,end,color,name in [(0,1,navy,'Header'),(1,2,teal,'Cat. A'),(2,3,teal,'Cat. B'),(3,5,'#d6d5c9',''),(5,7,navy,'Tiles'),(7,9,navy,'Score')]:
    records(start,end,148,color,name)
# The hatch stays visible at page size and in monochrome.
for x in range(x0+3*unit+3,x0+5*unit-14,18):
    d.line((x,206,x+15,183),fill='#9a9991',width=2)
label(x0+4*unit,170,'Abandoned',26,ink,'InstrumentSans-Bold','mm')
mono(48,236,'SEALED COPY  /  record 0 points to one sorted catalog',25,ink)
for start,end,color,name in [(0,1,navy,'Header'),(1,3,navy,'Score'),(3,5,navy,'Tiles'),(5,6,teal,'Catalog')]:
    records(start,end,278,color,name)
for i in range(10):
    x=x0+unit*i
    d.line((x,350,x,358),muted,2)
    label(x,377,str(i),22,muted,'IBMPlexMono-Regular','mm')

save('kres-layout')
