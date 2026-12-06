"""Typeset the print edition from the same HTML used by the offline reader."""
from pathlib import Path
from html import escape
from io import BytesIO
import re
from lxml import html
from PIL import Image as PILImage
from reportlab.lib import colors
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import mm
from reportlab.lib.utils import ImageReader
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import (BaseDocTemplate, PageTemplate, Frame, Paragraph,
    PageBreak, NextPageTemplate, Spacer, Image, KeepTogether, Table, TableStyle)
from reportlab.platypus.tableofcontents import TableOfContents
from pypdf import PdfReader, PdfWriter

P=Path(__file__).resolve().parent
BOOK=P.parent
ROOT=BOOK.parent
fonts=ROOT/'.agents/skills/canvas-design/canvas-fonts'
for family,file in [('Crimson','CrimsonPro-Regular'),('CrimsonB','CrimsonPro-Bold'),('CrimsonI','CrimsonPro-Italic'),('Inst','InstrumentSans-Regular'),('InstB','InstrumentSans-Bold'),('Mono','JetBrainsMono-Regular')]:
    pdfmetrics.registerFont(TTFont(family,str(fonts/(file+'.ttf'))))
pdfmetrics.registerFontFamily('Crimson',normal='Crimson',bold='CrimsonB',italic='CrimsonI',boldItalic='CrimsonB')
ink='#241f1c';teal='#166665';copper='#91421e';rule='#d8cdbb';paper='#fbf6e9'
def style(name,font,size,lead,**kw):
    return ParagraphStyle(name,fontName=font,fontSize=size,leading=lead,textColor=ink,spaceAfter=kw.pop('spaceAfter',6),allowWidows=kw.pop('allowWidows',0),allowOrphans=kw.pop('allowOrphans',0),**kw)
body=style('body','Crimson',12.3,15.6)
lead=style('lead','Crimson',14.4,17.9)
head=style('head','CrimsonB',32,32.8,spaceAfter=12,keepWithNext=1)
sub=style('sub','CrimsonB',18.1,20.2,spaceBefore=6,keepWithNext=1)
kicker=style('kicker','InstB',9,12,keepWithNext=1,spaceAfter=5)
label=style('label','InstB',9,11,keepWithNext=1,spaceBefore=3,spaceAfter=2)
caption=style('caption','Inst',9,12,spaceBefore=4,spaceAfter=10)
code=style('code','Mono',8.3,11.2,leftIndent=8,rightIndent=5,spaceAfter=0,backColor='#f1eadd',allowWidows=1,allowOrphans=1)
cell=style('cell','Inst',9,11.8,spaceAfter=0)
small=style('small','Inst',9,12)
W,H=174*mm,248*mm
M=17*mm
live=W-2*M
docroot=html.fromstring((BOOK/'index.html').read_text())
toc=TableOfContents()
toc.levelStyles=[style('tc','Inst',10.6,13.6,spaceBefore=1,spaceAfter=1)]
story=[]
def inline(el):
    out=escape(el.text or '')
    for ch in el:
        val=inline(ch)
        if ch.tag=='code':val='<font name="Mono" size="8.4" color="'+copper+'">'+val+'</font>'
        if ch.tag in ('strong','b'):val='<b>'+val+'</b>'
        if ch.tag=='em':val='<i>'+val+'</i>'
        if ch.tag=='a' and ch.get('href','').startswith('#'):val='<link color="'+teal+'" href="'+ch.get('href')+'">'+val+'</link>'
        out+=val+escape(ch.tail or '')
    return out
def section(n,title,key):
    story.append(Paragraph('<font color="'+copper+'">'+escape(n)+'</font>',kicker))
    h=Paragraph(escape(title),head);h.anchor=key;h.name=title;h.number=n;story.append(h)
def flow(el,first=False):
    t=el.tag
    if t=='p':story.append(Paragraph(inline(el),label if el.get('class')=='file' else lead if first else body))
    elif t=='h3':story.append(Paragraph(inline(el),sub))
    elif t=='blockquote':
        story.append(Paragraph(inline(el[0]),style('pull','Crimson',12,15,leftIndent=10,rightIndent=9,borderPadding=6,spaceBefore=8,spaceAfter=10,backColor='#eee6d5')))
    elif t=='pre':
        lines=el.text_content().rstrip().expandtabs(4).splitlines()
        for line in lines:
            # Wrap shell commands at spaces and preserve C indentation.
            fitted=[]
            while len(line)>76:
                j=line.rfind(' ',1,76)
                if j<12:j=76
                fitted.append(line[:j]);line='    '+line[j:].lstrip()
            fitted.append(line)
            for l in fitted:
                spaces=len(l)-len(l.lstrip())
                story.append(Paragraph('&#160;'*(spaces+1)+escape(l.strip()) if l else '&#160;',code))
        story.append(Spacer(1,6))
    elif t=='figure':
        cap=el.find('figcaption').text_content()
        name=('ledger' if 'pressing Right' in cap else 'swatch' if 'ascending ramp' in cap else 'vram' if '256-line' in cap else 'pack' if '583-byte' in cap else 'tick' if 'foreground may' in cap else 'windows')
        path=P/'plates'/(name+'.png')
        w,h=PILImage.open(path).size
        width=live if name not in ('ledger','swatch') else 215
        img=Image(str(path),width,width*h/w,hAlign='LEFT')
        story.append(KeepTogether([Spacer(1,4),img,Paragraph(escape(cap),caption)]))
    elif t=='table':
        rows=[[Paragraph(inline(c),cell) for c in tr] for tr in el.xpath('.//tr')]
        n=len(rows[0]); widths=[.26,.32,.42] if n==3 else [1/n]*n
        if 'KOS_ENOSYS' in el.text_content():
            vals=[[escape(c.text_content()) for c in tr] for tr in el.xpath('.//tr')[1:]]
            half=(len(vals)+1)//2
            def errno_cell(v):
                return [Paragraph('<font name="Mono" size="7.8">'+v[0]+'  '+v[1]+'</font><br/>'+v[2],cell)]
            rows=[[Paragraph('Code and meaning',cell),Paragraph('Code and meaning',cell)]]
            for idx in range(half):
                right=errno_cell(vals[half+idx]) if half+idx<len(vals) else ['']
                rows.append(errno_cell(vals[idx])+right)
            widths=[.5,.5]
        table=Table(rows,colWidths=[live*v for v in widths],repeatRows=1,hAlign='LEFT')
        table.setStyle(TableStyle([('BACKGROUND',(0,0),(-1,0),colors.HexColor('#e8ddca')),('VALIGN',(0,0),(-1,-1),'TOP'),('LINEBELOW',(0,0),(-1,-1),.35,colors.HexColor(rule)),('TOPPADDING',(0,0),(-1,-1),4),('BOTTOMPADDING',(0,0),(-1,-1),4)]));story.extend([table,Spacer(1,7)])
    elif t=='ul':
        for li in el:story.append(Paragraph(inline(li),body))
    elif t=='div' and el.get('class')=='print-protos':
        for c in el:story.append(Paragraph(escape(c.text_content()),style('sig','Mono',8.3,10.8,spaceAfter=3.5)))
def cover(canv,doc):
    canv.setSubject('pBITz Technical Library, Volume 2')
    canv.setFillColor(ink);canv.rect(0,0,W,H,fill=1,stroke=0)
    canv.setFillColor(paper);canv.setFont('InstB',12);canv.drawString(M,H-22*mm,'pBITz Technical Library')
    canv.setFont('Inst',11);canv.drawRightString(W-M,H-22*mm,'Volume 2')
    canv.setStrokeColor('#807568');canv.line(M,H-29*mm,W-M,H-29*mm)
    canv.setFont('CrimsonB',71);canv.drawString(M-2,H-73*mm,'KonaOS')
    canv.setFont('Crimson',42);canv.drawString(M-1,H-89*mm,'Developer’s Workshop')
    canv.setFont('Inst',13);canv.drawString(M,H-109*mm,'Native programming on the Zephyr-80')
    canv.drawImage(str(P/'plates/cover.png'),M-12,37*mm,live+24,(live+24)*630/1280)
    canv.line(M,30*mm,W-M,30*mm);canv.setFont('Inst',10)
    canv.drawString(M,22*mm,'First edition');canv.drawRightString(W-M,22*mm,'December 2026')
def regular(canv,doc):
    canv.setFillColor(copper);canv.setFont('Inst',8);canv.drawString(M,H-10*mm,'pBITz Technical Library   /   Volume 2')
    canv.drawRightString(W-M,H-10*mm,'KonaOS Developer’s Workshop')
    canv.setStrokeColor(rule);canv.line(M,H-13*mm,W-M,H-13*mm)
    canv.setFillColor(ink);canv.setFont('Inst',8.5);canv.drawString(M,9*mm,doc.running)
    canv.drawRightString(W-M,9*mm,str(doc.page))
class Book(BaseDocTemplate):
    running=''
    def beforeDocument(self):self.running='Contents'
    def afterFlowable(self,f):
        if hasattr(f,'anchor'):
            self.canv.bookmarkPage(f.anchor);self.canv.addOutlineEntry(f.name,f.anchor,level=0)
            text=(f.number.split(' /')[0]+'    '+f.name) if f.anchor!='start' else f.name
            self.notify('TOCEntry',(0,text,self.page,f.anchor))
            self.running=f.name
def foot(canv,doc):
    canv.setFillColor('white');canv.rect(M-2,6*mm,live-18,7*mm,fill=1,stroke=0)
    canv.setFillColor(ink);canv.setFont('Inst',8.5);canv.drawString(M,9*mm,doc.running)
mem=BytesIO()
doc=Book(mem,pagesize=(W,H),title='KonaOS Developer’s Workshop',author='pBITz Technical Library')
frame=Frame(M,16*mm,live,H-35*mm,id='main',leftPadding=0,rightPadding=0,topPadding=0,bottomPadding=0)
doc.addPageTemplates([PageTemplate('cover',[frame],onPage=cover),PageTemplate('inside',[frame],onPage=regular,onPageEnd=foot)])
story.extend([NextPageTemplate('inside'),Spacer(1,2),PageBreak(),Paragraph('Volume 2',kicker),Paragraph('Contents',head),toc,PageBreak()])
for el in docroot.xpath('//main/section'):
    key=el.get('id');labeltext=el.find('div').text_content().replace('\xa0',' ').strip()
    section(labeltext,el.find('h2').text_content(),key)
    if key=='finder':
        flow(el.xpath('p')[0]);flow(el.xpath('p[@class="print-only"]')[0])
        for family in el.xpath('section'):
            for node in family:
                if node.tag=='p' and node.get('class')=='path':story.append(Paragraph(escape(node.text_content()),label))
                else:flow(node)
    else:
        first=True
        for node in el:
            if node.tag=='h2' or node.get('class') in ('meta','print-only','download'):continue
            flow(node,first);first=False
        if key=='start':
            story.append(Paragraph('The companion archive and offline HTML edition are also embedded as PDF attachments.',small))
    if key!='finder':story.append(PageBreak())
doc.multiBuild(story)
writer=PdfWriter(clone_from=PdfReader(mem))
for p in [BOOK/'KonaOS-workshop.zip',BOOK/'index.html']:writer.add_attachment(p.name,p.read_bytes())
with (BOOK/'KonaOS-Developers-Workshop.pdf').open('wb') as f:writer.write(f)
