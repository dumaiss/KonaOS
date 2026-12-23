"""Build both offline editions: python publish.py /path/to/kit /path/to/checkout."""
import argparse
import base64
from html import escape as e
from catalog import BOOK, FONTS, P, read_catalog
from pathlib import Path
from print_reference import print_reference

def fontcss(family, filename, weight):
    encoded=base64.b64encode((FONTS/(filename+".ttf")).read_bytes()).decode()
    return f"@font-face{{font-family:{family};font-weight:{weight};src:url(data:font/ttf;base64,{encoded})}}"

def raw(path, source):
    return f'<details class="raw"><summary>{e(path)} · complete header</summary><pre>{e(source)}</pre></details>'

def html_reference(libs, abi, notices):
    sections=[]
    names=[]
    nav=[]
    for i,lib in enumerate(libs,1):
        nav.append(f'<a href="#{lib.key}">{e(lib.title)}</a>')
        families=[]
        for h in lib.headers:
            entries=[]
            for entry in h.entries:
                name=e(entry.name)
                kind=" · macro" if entry.macro else ""
                entries.append(f'<article class="entry" id="api-{name}"><h4>{name}{kind}</h4><pre class="proto">{e(entry.signature)}</pre><p>{e(entry.description)}</p></article>')
                names.append(entry.name)
            families.append(f'<section class="family"><h3>{e(h.title)}</h3><code>{e(h.path)}</code><p class="note">{e(h.note)}</p>{"".join(entries)}{raw(h.path,h.source)}</section>')
        sections.append(f'<section class="library" id="{lib.key}"><div class="meta">Library {i:02d}</div><h2>{e(lib.title)}</h2><p class="format">{e(lib.link)}</p><p class="intro">{e(lib.intro)}</p>{"".join(families)}</section>')
    fonts=''.join(fontcss(*row) for row in [('Serif','CrimsonPro-Regular',400),('Serif','CrimsonPro-Bold',600),('Sans','InstrumentSans-Regular',400),('Sans','InstrumentSans-Bold',650),('Mono','IBMPlexMono-Regular',400)])
    names.sort(key=str.lower)
    index=''.join(f'<li><a href="#api-{n}">{n}</a></li>' for n in names)
    css=fonts+(P/"reference.css").read_text()
    script=(P/"search.js").read_text()
    page=f'''<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>KonaOS SDK Reference · SDK 0.2.0</title><style>{css}</style></head><body>
<a class="skip" href="#lookup">Skip to function search</a>
<header><div class="mast"><div class="imprint"><strong>pBITz Technical Library</strong><span>SDK 0.2.0 &nbsp; / &nbsp; ABI 3</span></div><h1>KonaOS SDK Reference</h1><p>Native application interfaces for the Zephyr-80</p></div></header>
<div class="spread"><nav aria-label="Reference contents"><details open id="navigation"><summary>Contents</summary><a href="#lookup">Find a function</a>{''.join(nav)}<hr><a href="#definitions">ABI headers</a><a href="#index">Alphabetical index</a><a href="../KonaOS-Developers-Manual/index.html">Developer’s Manual</a></details></nav>
<main><div class="search"><label for="lookup">Search by function, header, library or operation</label><input id="lookup" type="search" placeholder="e.g. vreplace, kos/gfx.h, palette"><p class="hits" aria-live="polite" id="hits"></p></div><p>Each entry gives its declaration and the caller’s obligations. The complete header follows each group for exact types, flags and detailed contracts. The link settings refer to the SDK’s <code>exe_program</code> rule.</p>{''.join(sections)}
<section id="definitions"><h2>ABI headers</h2><p>These packed records and constants define the boundary beneath the application wrappers. Decode multibyte fields in target order when inspecting them on the host.</p>{''.join(raw(path,src) for path,src in abi)}</section>
<section id="index"><h2>Alphabetical index</h2><ul class="names">{index}</ul></section>
<details class="raw"><summary>Edition and licences</summary><p>December 2026. Declarations and header text come from KonaOS SDK 0.2.0. Function descriptions were written for this reference.</p><pre>{e(notices)}</pre></details></main></div><footer>pBITz Technical Library · December 2026 &nbsp; <a href="#lookup">Return to search</a></footer><script>{script}</script></body></html>'''
    (BOOK/"index.html").write_text(page)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kit",type=Path)
    parser.add_argument("checkout",type=Path)
    args=parser.parse_args()
    libs,abi=read_catalog(args.kit)
    notices="\n\n".join(p.read_text() for p in [args.checkout/"LICENSE",*(FONTS/(name+"-OFL.txt") for name in ["CrimsonPro","InstrumentSans","IBMPlexMono"])])
    html_reference(libs,abi,notices)
    print_reference(libs)
    print("Published KonaOS SDK Reference")

if __name__=="__main__":
    main()
