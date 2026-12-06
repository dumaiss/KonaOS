"""Build the offline edition from the manuscript, edition sources and SDK declarations."""
import argparse
import base64
import html
from pathlib import Path
import re

from markdown_it import MarkdownIt

P = Path(__file__).resolve().parent
BOOK = P.parent
ROOT = BOOK.parent
FONT = ROOT / ".agents/skills/canvas-design/canvas-fonts"
parser = argparse.ArgumentParser()
parser.add_argument("sdk", type=Path)
parser.add_argument("checkout", type=Path)
args = parser.parse_args()
headers = args.sdk / "include"
md = MarkdownIt("commonmark", {"html": True}).enable("table")
esc = html.escape

def data(path, mime):
    return "data:" + mime + ";base64," + base64.b64encode(path.read_bytes()).decode()

def tag(anchor):
    return re.sub("[^a-z0-9]+", "-", anchor.lower()).strip("-")

def ident(line):
    return tag(line.split("|")[0].strip())


captions = {
    "call-frame": "Offsets are decimal and start at zero in each band. The signed status at frame +30 occupies CALL bytes 40–41. The enclosing status occupies bytes 42–43. An early refusal can leave either word unchanged.",
    "code-crossing": "A calls the permanent veneer. ENTER maps B into A’s zone and returns a cookie. B returns to permanent code, where LEAVE uses that cookie to restore A before the return into A.",
    "timing-tiers": "A poll samples the clock when the loop reaches it. A posted event waits for a delivery boundary and consumes permanent stack space. The IOC’s NMI can interrupt a DI interval, so its handler and state must remain accessible across map changes.",
    "chroma": "At pixel 1, set A to 1 and put the palette index in bits 7–4. Preserve bits 2–0. They supply the upper half of K for the three neighbouring YJK pixels. With A clear, the upper nibble encodes half the luminance value.",
    "kres-layout": "Each division is a 512-byte record. Sealing copies the live extents to a new file, then writes its sorted catalog. The abandoned records stay behind.",
    "refill-cost": "At 10 MHz the two simulated SDK reads delivered the same 4 KiB in 15.8 and 70.7 ms. The vertical line is an example application deadline.",
    "displays": "Zephyr-80 emulator captures of the kit’s tui_dialog and gfx_mouse examples. A list row stays selected across a text redraw. The bitmap program tracks a position and shows the pointer in its current mode.",
    "lifetime": "A synchronous launch keeps the parent’s storage and handles alive while the child owns the foreground.",
    "map": "One possible assignment. A pointer retains its thirteen low address bits when the mapper selects a different backing page.",
    "views": "Closing ends access through the pointer. The descriptor and the object can survive for a later opening.",
    "video": "The two visible pictures are separated by a 44-row band. Account for sprite tables and glyph atlases before assigning either off-screen band.",
    "audio": "Page numbers illustrate capacity. The reserved slot moves with the ring indices. An underrun can repeat an already finished page."
}
plate_descriptions = {
    "call-frame": "Two aligned byte bands. CALL arguments occupy bytes 0–9, the embedded frame 10–41 and the outer status 42–43. Within the frame the prefix occupies 0–5, the payload 6–29 and the signed status 30–31.",
    "code-crossing": "Control alternates between two lanes. Segment A calls permanent code to ENTER B. B executes in the same CODE zone and returns to permanent code, which performs LEAVE B using its activation cookie. Execution resumes in A.",
    "timing-tiers": "Three lanes. Foreground polling reads timer_now in the loop. At an eligible boundary, deferred delivery pushes a 22-byte frame on the permanent process stack. An IOC NMI reaches its common handler at F000h–FCFFh even under DI and returns with RETN.",
    "chroma": "YJK+YAE byte fields are 7–4 Y or palette index, 3 attribute, 2–0 shared chroma. In an aligned four-pixel group the low fields store K bits 2–0, K bits 5–3, J bits 2–0 and J bits 5–3. Pixel 1 displays a palette colour but still contributes K bits 5–3.",
    "kres-layout": "Mutable example in record order: header selecting B, catalog A, catalog B, abandoned extent, live tiles and score. Sealed copy: header, packed score and tiles, then a single sorted catalog.",
}
def plate(name):
    src=data(P/"plates"/(name+".png"),"image/png")
    return f'<figure id="fig-{name}" data-plate="{name}"><img src="{src}" alt="{esc(plate_descriptions.get(name,captions[name]))}"><figcaption>{esc(captions[name])}</figcaption></figure>'

def section_content(content):
    content=re.sub(r"^@plate (.+)$",lambda m:plate(m[1]),content,flags=re.M)
    if "@errors" in content:
        rows=(ROOT/"sources/abi.md").read_text().split("### errno values")[1].split("###")[0].strip()
        content=content.replace("@errors",rows)
    return md.render(content)
fonts=""
for family_name,filename,weight in [("Crimson","CrimsonPro-Regular",400),("Crimson","CrimsonPro-Bold",600),("Instrument","InstrumentSans-Regular",400),("Instrument","InstrumentSans-Bold",600),("Tables","WorkSans-Regular",400),("Tables","WorkSans-Bold",700)]:
    fonts+="@font-face{font-family:"+family_name+";font-weight:"+str(weight)+";src:url("+data(FONT/(filename+".ttf"),"font/ttf")+") format('truetype')}\n"
notices="\n\n".join((p.read_text() for p in [args.checkout/"LICENSE",FONT/"CrimsonPro-OFL.txt",FONT/"InstrumentSans-OFL.txt",FONT/"JetBrainsMono-OFL.txt",FONT/"IBMPlexMono-OFL.txt",FONT/"WorkSans-OFL.txt"]))
head='<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>KonaOS Developer’s Manual | pBITz Technical Library</title><style>'+fonts+(P/"book.css").read_text()+'</style></head>'
parts=["Foundations", "Building and the SDK", "Applications in operation", "Reference"]
links=[]
sections=[]
chapter_sources=["foundations.md","core.md","interfaces.md","operation.md"]
def add(key,num,part,title,body):
    links.append((num,key,title,part))
    label=("Chapter "+num+"  /  "+part) if num.isdecimal() else "Appendix "+num
    sections.append(f'<section class="chapter" id="{key}"><div class="meta">{label}</div><h2>{esc(title)}</h2>{body}</section>')
def read_chapters(names):
    for path in names:
        chunks=re.split(r"^# (.+?) \| (.+)\n",(P/path).read_text(),flags=re.M)[1:]
        for n,title,body in zip(chunks[0::3],chunks[1::3],chunks[2::3]):
            part=parts[0 if n.isdigit() and int(n)<5 else 1 if n.isdigit() and int(n)<16 else 2 if n.isdigit() else 3]
            add("ch"+n if n.isdigit() else "app-"+n.lower(),n,part,title,section_content(body))
read_chapters(chapter_sources)
read_chapters(["costs.md", "appendices.md"])
sections[-1]=sections[-1].removesuffix("</section>")+f'<h3>Edition and sources</h3><p>First edition, December 2026. Written for the pBITz Technical Library from the KonaOS 0.2.0 public kit, the matching implementations and the current platform documentation. The October 2026 Programmer’s Guide supplied the scope and arrangement of subjects. Figures and examples were drawn and written for this manual.</p><details class="raw"><summary>Software and font licences</summary><pre>{esc(notices)}</pre></details></section>'
def toclinks():
    blocks=[]
    for i,part in enumerate(parts):
        blocks.append(f'<div class="part">{["PART I","PART II","PART III","APPENDICES"][i]} · {part}</div>')
        for n,key,title,p in links:
            if p==part:
                blocks.append(f'<a href="#{key}"><small>{n}</small><span>{esc(title)}</span></a>')
    return "".join(blocks)
toc=toclinks()
cover=f'''<a class="skip" href="#start">Skip to the manual</a><header><div class="cover-inner"><div class="imprint"><strong>pBITz Technical Library</strong><span>Volume 1</span></div><div class="cover-body"><div><h1>KonaOS<span>Developer’s Manual</span></h1><p class="deck">Native application programming on the Zephyr-80</p></div><img alt="Eight page windows span the 16-bit address space of the Zephyr-80." src="{data(P/"plates/cover.png","image/png")}"></div><div class="cover-foot"><span>SDK 0.2.0 &nbsp; / &nbsp; ABI 3</span><span>First edition · December 2026</span></div></div></header>'''
front_sections=[]
front_links=['<div class="part">Front matter</div>']
chunks=re.split(r"^# (.+?) \| (.+)\n",(P/"front-matter.md").read_text(),flags=re.M)[1:]
for key,title,body in zip(chunks[0::3],chunks[1::3],chunks[2::3]):
    front_sections.append(f'<section class="front" id="{key}"><div class="meta">Front matter</div><h2>{esc(title)}</h2>{section_content(body)}</section>')
    front_links.append(f'<a href="#{key}">{esc(title)}</a>')
front="".join(front_sections)
script="""document.documentElement.classList.add('enhanced');
const nav=document.querySelector('nav'), menu=document.querySelector('#contents-toggle');
menu.addEventListener('click',()=>{const open=nav.classList.toggle('expanded');menu.setAttribute('aria-expanded',String(open));});
nav.addEventListener('click',ev=>{if(ev.target.closest('a')){nav.classList.remove('expanded');menu.setAttribute('aria-expanded','false');}});
"""
reader=head+'<body>'+cover+'<div class="shell"><nav aria-label="Book contents"><h2>Contents</h2><button id="contents-toggle" aria-expanded="false" aria-controls="contents-items">Contents</button><div class="items" id="contents-items">'+''.join(front_links)+toc+'</div></nav><main>'+front+"".join(sections)+'</main></div><footer>pBITz Technical Library · Volume 1 &nbsp; <a href="#start">Return to front matter</a></footer><script>'+script+'</script></body></html>'
(BOOK/"index.html").write_text(reader)
print(f"Published {len(links)} chapters and appendices.")
