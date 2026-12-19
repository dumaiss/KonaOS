"""Build the offline edition from the manuscript, kit and companion sources."""
import argparse
import base64
import html
from pathlib import Path
import re
from zipfile import ZipFile, ZIP_DEFLATED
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
    "windows": "The row pointer names bytes at 4000h while the summing routine runs at 8000h. Both windows remain visible on the same instruction.",
    "vram": "Two 256-line pages leave two bands outside the visible 212-line pictures. Set aside device reservations before allocating those bands to artwork.",
    "pack": "The 583-byte score occupies two records. Its logical end falls 71 bytes into the second. The catalog starts at record 3.",
    "tick": "The foreground may finish early. The tick engine waits for the musical boundary before consuming the next published order. Spacing is schematic.",
    "ledger": "Emulator capture after pressing Right once. The first line now reports sixteen bytes in band 1.",
    "swatch": "Emulator capture of the ascending ramp. Each occupied tile represents one byte. The first palette index blends into the background."
}
def plate(name):
    image = data(P / "plates" / (name + ".png"), "image/png")
    capture = "capture" if name in ("ledger", "swatch") else ""
    return f'<figure class="{capture}"><img src="{image}" alt="{esc(captions[name])}"><figcaption>{esc(captions[name])}</figcaption></figure>'
def section_content(content):
    def listing(match):
        name=match[1]
        source=(BOOK/"workshop"/name).read_text().rstrip()
        return f'<p class="file">{name}</p>\n\n~~~c\n{source}\n~~~'
    content = re.sub(r"^@listing (.+)$", listing, content, flags=re.M)
    content = re.sub(r"^@plate (.+)$", lambda m:plate(m[1]), content, flags=re.M)
    if "@errors" in content:
        rows=(args.checkout/"docs/abi.md").read_text().split("### errno values")[1].split("###")[0].strip()
        content=content.replace("@errors",rows)
    return md.render(content)

symbols = 0
def family(path, title, note):
    global symbols
    src=(headers/path).read_text()
    mask = re.sub(r"/\*[\s\S]*?\*/",lambda m:re.sub(r"[^\n]"," ",m[0]),src)
    # Function prototypes start at the left margin. Struct members and
    # callback typedefs are deliberately left in the header view.
    pat=r"^((?!(?:typedef|extern|return|_Static_assert|if)\b)[A-Za-z_]\w*(?:[ \t]+(?:[A-Za-z_]\w*[ \t]+)*|[ \t]*\*+[ \t]*)(?:\*+[ \t]*)?([A-Za-z_]\w*)\s*\([^;{}#]*?\)\s*;)"
    entries=[]; declarations=[]
    for m in re.finditer(pat,mask,re.M):
        name=m[2]
        proto=" ".join(m[1].split())
        # Look only at the contiguous comment directly before the declaration.
        before=src[:m.start()].rstrip()
        comment=""
        if before.endswith("*/"):
            start=before.rfind("/*")
            comment=before[start+2:-2].strip("* \n")
            comment=" ".join(re.sub(r"^\s*\*\s?","",line) for line in comment.splitlines())
        contract=re.split(r"\s+(?=@(?:param|return|retval|note|brief))",comment)
        commentary="".join("<p>"+esc(s.removeprefix("@brief ").replace("@return ","Returns ").replace("@note ","").replace("@retval ","Outcome ").replace("@param","Parameter "))+"</p>" for s in contract if s)
        entries.append(f'<details class="entry" id="api-{tag(path)}-{name}"><summary><code>{name}</code></summary><pre class="proto">{esc(proto)}</pre><div class="contract">{commentary}</div></details>')
        declarations.append(f"<code>{esc(proto)}</code>")
    symbols+=len(entries)
    raw=f'<details class="raw"><summary>Read the complete header</summary><pre>{esc(src)}</pre></details>'
    group_label = f"Browse {len(entries)} calls and header definitions" if entries else "Browse header definitions"
    group = f'<details class="group"><summary>{group_label}</summary>' + "".join(entries) + raw + "</details>"
    return f'<section class="family" id="h-{tag(path)}"><h3>{esc(title)}</h3><p class="path">{path}</p><p>{esc(note)}</p>'+ group+'<div class="print-protos">'+ "".join(declarations)+'</div></section>'
families=[]
for line in (P/"families.tsv").read_text().splitlines():
    families.append(family(*line.split("\t")))
listed={s.split("\t")[0] for s in (P/"families.tsv").read_text().splitlines()}
assert listed == {p.relative_to(headers).as_posix() for p in headers.rglob("*.h") if "abi" not in p.relative_to(headers).parts}
for p in sorted((headers/"abi/kos").glob("*.h")):
    src=esc(p.read_text())
    families.append(f'<details class="raw abi"><summary>ABI definition · {p.relative_to(headers)}</summary><pre>{src}</pre></details>')
chapter_src=(P/"manuscript.md").read_text()+"\n"+(P/"field-notes.md").read_text()
chapter_list=re.split(r"^# (.+?) \| (.+)\n",chapter_src,flags=re.M)[1:]
chapters=[];links=[]
parts=["First programs","The display and its devices","Music and resources","Inside a running system"]
for i in range(0,len(chapter_list),3):
    n,title,content=chapter_list[i:i+3]
    number=i//3
    part=parts[0 if number<3 else 1 if number<6 else 2 if number<8 else 3]
    key="ch"+n if n.isdigit() else "field"
    links.append((n,key,title))
    label=f"Chapter {n} &nbsp;/&nbsp; {part}" if n.isdigit() else "Appendix A"
    chapters.append(f'<section class="chapter" id="{key}"><div class="meta">{label}</div><h2>{title}</h2>{section_content(content)}</section>')
links.append(("B","finder","SDK finder"))
def toclinks():
    return "".join(f'<a href="#{key}"><small>{n}</small> {title}</a>' for n,key,title in links)
zipfile=BOOK/"KonaOS-workshop.zip"
with ZipFile(zipfile,"w",ZIP_DEFLATED) as z:
    for p in sorted((BOOK/"workshop").rglob("*")):
        if p.is_file() and "build" not in p.relative_to(BOOK/"workshop").parts:z.write(p,p.relative_to(BOOK))
fonts=""
for family_name,filename,weight in [("Crimson","CrimsonPro-Regular",400),("Crimson","CrimsonPro-Bold",600),("Instrument","InstrumentSans-Regular",400),("Instrument","InstrumentSans-Bold",600)]:
    fonts+="@font-face{font-family:"+family_name+";font-weight:"+str(weight)+";src:url("+data(FONT/(filename+".ttf"),"font/ttf")+") format('truetype')}\n"
notices="\n\n".join((p.read_text() for p in [args.checkout/"LICENSE",FONT/"CrimsonPro-OFL.txt",FONT/"InstrumentSans-OFL.txt"]))
head='<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>KonaOS Developer’s Workshop | pBITz Technical Library, Volume 2</title><style>'+fonts+(P/"book.css").read_text()+'</style></head>'
cover=f'''<a class="skip" href="#start">Skip to the workshop</a><header><div class="cover-inner"><div class="imprint"><strong>pBITz Technical Library</strong><span>Volume 2</span></div><h1>KonaOS<span>Developer’s Workshop</span></h1><img alt="" src="{data(P/"plates/cover.png","image/png")}"><div class="cover-foot"><span>Native programming on the Zephyr-80</span><span>First edition · December 2026</span></div></div></header>'''
toc=toclinks()
front=f'''<section class="front" id="start"><div class="meta">From the editor’s bench</div><h2>Before you switch on</h2>
<p>A file of 256 consecutive bytes makes a fine test instrument. You can predict its histogram, recognise it as a picture and spot a missing byte without a debugger. Keep the little ramp file that comes with this book. We will put it to work three different ways.</p>
<p>This volume assumes you can read C. Bring a Zephyr-80 or its emulator when you want to run a program. The first chapter needs only the host tools until you reach the shell command. All examples target SDK 0.2.0, KEX2 format 4, ABI 3 and board 1.</p>
<h3>Find your workbench</h3><ul class="readingpaths"><li><b>Writing a utility?</b> Start with <a href="#ch1">the first EXE</a> and <a href="#ch2">the file sampler</a>.</li><li><b>Running short of memory?</b> Build <a href="#ch3">the mapped row sum</a> and compare its map with yours.</li><li><b>Building an interface?</b> The same bytes drive <a href="#ch4">a text instrument</a> and <a href="#ch5">a colour display</a>.</li><li><b>Playing music?</b> Follow <a href="#ch6">the clock</a>, <a href="#ch7">the score</a> and <a href="#ch8">the player</a> in order.</li></ul>
<p>Keep the <a href="#field">bench reference</a> open when you place a segment or interpret an error. The <a href="#finder">SDK finder</a> gives the exact calling contracts for this edition.</p>
<a class="download" href="{data(zipfile,"application/zip")}" download="KonaOS-workshop.zip">Download the workshop sources and assets</a>
<div class="print-only"><h3>Contents</h3><div class="tocprint">{toc}</div><p class="tiny">Companion files: KonaOS-workshop.zip and the searchable HTML edition.</p></div></section>'''
finder=f'''<section id="finder"><div class="meta">Appendix B</div><h2>SDK finder</h2><p>Choose the interface by the object you hold. The path beside each family is its public include name. Link libkos through the ordinary program rule, and select gfx, snd, kres, tui or tui_widgets:tui for the corresponding features.</p><p class="screen-only">Open a name for its prototype and the kit’s contract. The complete header includes constants, structures, callback types and macros. ABI definitions follow the wrapper families.</p><p class="print-only">The printed register lists function signatures. The companion HTML adds searchable per-call contracts, constants, types and ABI records.</p><div class="ref-tools"><label for="query">Find an SDK name or header</label><input type="search" id="query" placeholder="Try vopen, snd_ztr or kos/fs.h"><p class="tiny" id="found" aria-live="polite"></p></div>{"".join(families)}<details class="raw"><summary>Edition credits and licences</summary><p>SDK declarations and contracts from KonaOS SDK 0.2.0. Typography uses Crimson Pro and Instrument Sans. Workshop programs, figures and teaching text prepared for pBITz Technical Library, volume 2.</p><pre>{esc(notices)}</pre></details></section>'''
script="""const input=document.querySelector('#query'),found=document.querySelector('#found');
input.addEventListener('input',()=>{const q=input.value.trim().toLowerCase();let shown=0;
for(const f of document.querySelectorAll('.family')){const label=f.querySelector('h3').textContent+' '+f.querySelector('.path').textContent;const all=label.toLowerCase().includes(q);let any=false;
for(const e of f.querySelectorAll('.entry')){const hit=all||e.querySelector('summary').textContent.toLowerCase().includes(q);e.hidden=!hit;if(hit){any=true;shown++}}
const raw=f.querySelector('.raw');const member=q&&raw.querySelector('pre').textContent.toLowerCase().includes(q);raw.hidden=!(all||member);f.querySelector('.group').open=!!q;f.hidden=!(all||any||member)}
for(const a of document.querySelectorAll('.abi'))a.hidden=!a.textContent.toLowerCase().includes(q);
const matches=document.querySelectorAll('.family:not([hidden]),.abi:not([hidden])').length;
found.textContent=q?(matches?shown+' matching function names. '+matches+' header groups.':'No matching names or headers.'):'';
});"""
(BOOK/"index.html").write_text(head+'<body>'+cover+'<div class="shell"><nav aria-label="Book contents"><h2>Contents</h2><div class="items">'+toc+'</div></nav><main>'+front+"".join(chapters)+finder+'</main></div><footer>pBITz Technical Library · Volume 2 &nbsp; <a href="#start">Back to the beginning</a></footer><script>'+script+'</script></body></html>')
print(f"{symbols} function declarations, {len(listed)} public headers, {len(families)-len(listed)} ABI headers.")
