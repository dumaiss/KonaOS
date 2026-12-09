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
    PageBreak, NextPageTemplate, Spacer, Image, KeepTogether, Table, TableStyle, Flowable)
from reportlab.platypus.tableofcontents import TableOfContents
from pypdf import PdfReader, PdfWriter

P=Path(__file__).resolve().parent
BOOK=P.parent
ROOT=BOOK.parent
fonts=ROOT/'.agents/skills/canvas-design/canvas-fonts'
for family,file in [('Crimson','CrimsonPro-Regular'),('CrimsonB','CrimsonPro-Bold'),('CrimsonI','CrimsonPro-Italic'),('Inst','InstrumentSans-Regular'),('InstB','InstrumentSans-Bold'),('Mono','JetBrainsMono-Regular'),('Tables','WorkSans-Regular')]:
    pdfmetrics.registerFont(TTFont(family,str(fonts/(file+'.ttf'))))
pdfmetrics.registerFontFamily('Crimson',normal='Crimson',bold='CrimsonB',italic='CrimsonI',boldItalic='CrimsonB')
ink='#15293c';teal='#126460';copper='#834620';rule='#bdccc4';paper='#f8f7f0'
def style(name,font,size,lead,**kw):
    return ParagraphStyle(name,fontName=font,fontSize=size,leading=lead,textColor=ink,spaceAfter=kw.pop('spaceAfter',6),allowWidows=kw.pop('allowWidows',0),allowOrphans=kw.pop('allowOrphans',0),**kw)
body=style('body','Crimson',12,15.1)
lead=style('lead','Crimson',13.7,17.2)
head=style('head','CrimsonB',32,32.8,spaceAfter=12,keepWithNext=1)
sub=style('sub','CrimsonB',18.1,20.2,spaceBefore=6,keepWithNext=1)
kicker=style('kicker','InstB',9,12,keepWithNext=1,spaceAfter=5)
label=style('label','InstB',9,11,keepWithNext=1,spaceBefore=3,spaceAfter=2)
caption=style('caption','Inst',9,12,spaceBefore=4,spaceAfter=10)
code=style('code','Mono',8.3,11.2,leftIndent=8,rightIndent=5,spaceAfter=0,backColor='#eaf0ea',allowWidows=1,allowOrphans=1)
cell=style('cell','Tables',9,11.8,spaceAfter=0)
assert pdfmetrics.getFont(cell.fontName).face.charToGlyph.get(ord('µ')), 'Table font must include U+00B5'
small=style('small','Inst',9,12)
W,H=174*mm,248*mm
M=17*mm
live=W-2*M
docroot=html.fromstring((BOOK/'index.html').read_text())
toc=TableOfContents(tableStyle=TableStyle([('VALIGN',(0,0),(-1,-1),'TOP'),('TOPPADDING',(0,0),(-1,-1),1),('BOTTOMPADDING',(0,0),(-1,-1),1),('LEFTPADDING',(0,0),(-1,-1),0),('RIGHTPADDING',(0,0),(-1,-1),0)]))
toc.levelStyles=[style('tc','Inst',10.5,13.6,spaceBefore=0,spaceAfter=0)]
story=[]
def inline(el):
    out=escape(el.text or '')
    for ch in el:
        val=inline(ch)
        if ch.tag=='code':val='<font name="Mono" size="8.4" color="'+copper+'">'+val+'</font>'
        if ch.tag in ('strong','b'):val='<b>'+val+'</b>'
        if ch.tag in ('i','em'):val='<i>'+val+'</i>'
        if ch.tag=='a' and ch.get('href','').startswith('#'):val='<link color="'+teal+'" href="'+ch.get('href')+'">'+val+'</link>'
        if ch.tag=='a' and ch.get('href','').startswith('../') and ch.get('href').endswith('/index.html'):
            folder=Path(ch.get('href')).parent
            val=f'<link color="{teal}" href="pdf:{folder}/{folder.name}.pdf">{val}</link>'
        out+=val+escape(ch.tail or '')
    return out
def section(n,title,key):
    story.append(Paragraph('<font color="'+copper+'">'+escape(n)+'</font>',kicker))
    h=Paragraph(escape(title),head);h.anchor=key;h.name=title;h.number=n;story.append(h)
class PageList(Flowable):
    def __init__(self,keys):
        super().__init__()
        self.keys=keys
    def wrap(self,w,h):
        self.para=Paragraph(', '.join(str(doc.locations.get(k,'–')) for k in self.keys),cell)
        return self.para.wrap(w,h)
    def draw(self):
        self.para.drawOn(self.canv,0,0)

def flow(el,first=False):
    t=el.tag
    if t=='p':story.append(Paragraph(inline(el),label if el.get('class')=='file' else lead if first else body))
    elif t=='h3':
        h=Paragraph(inline(el),sub)
        h.subtitle=el.text_content()
        story.append(h)
    elif t=='blockquote':
        story.append(Paragraph(inline(el[0]),style('pull','Crimson',12,15,leftIndent=10,rightIndent=9,borderPadding=6,spaceBefore=8,spaceAfter=10,backColor='#eaece0')))
    elif t=='pre':
        lines=el.text_content().rstrip().expandtabs(4).splitlines()
        block=[]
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
                block.append(Paragraph('&#160;'*(spaces+1)+escape(l.strip()) if l else '&#160;',code))
        story.append(KeepTogether(block));story.append(Spacer(1,6))
    elif t=='figure':
        cap=el.find('figcaption').text_content()
        name=el.get('data-plate')
        path=P/'plates'/(name+'.png')
        w,h=PILImage.open(path).size
        width=live
        img=Image(str(path),width,width*h/w,hAlign='LEFT')
        story.append(KeepTogether([Spacer(1,4),img,Paragraph(escape(cap),caption)]))
    elif t=='table':
        rows=[[Paragraph(inline(c),cell) for c in tr] for tr in el.xpath('.//tr')]
        n=len(rows[0]); widths=[.26,.32,.42] if n==3 else [1/n]*n
        if n==4:
            widths=[.30,.34,.18,.18] if 'Operation and destination' in el.text_content() else [.40,.20,.20,.20]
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
        column_title=el.xpath('.//th')[0].text_content()
        if column_title=='Your program or problem':
            widths=[.29,.71]
        if column_title=='Subject':
            rows[0].append(Paragraph('Page',cell));widths=[.38,.49,.13]
            for row,tr in zip(rows[1:],el.xpath('.//tr')[1:]):
                row.append(PageList([a.get('href')[1:] for a in tr.xpath('.//a')]))
        table=Table(rows,colWidths=[live*v for v in widths],repeatRows=1,hAlign='LEFT')
        pad=2 if 'KOS_ENOSYS' in el.text_content() or column_title in ('Subject', 'Your program or problem') else 4
        table.setStyle(TableStyle([('BACKGROUND',(0,0),(-1,0),colors.HexColor('#dce7e2')),('VALIGN',(0,0),(-1,-1),'TOP'),('LINEBELOW',(0,0),(-1,-1),.35,colors.HexColor(rule)),('TOPPADDING',(0,0),(-1,-1),pad),('BOTTOMPADDING',(0,0),(-1,-1),pad)]));story.extend([table,Spacer(1,7)])
    elif t=='ul':
        for li in el:story.append(Paragraph(inline(li),body))
    elif t=='div' and el.get('class')=='print-protos':
        for c in el:story.append(Paragraph(escape(c.text_content()),style('sig','Mono',8.3,10.8,spaceAfter=3.5)))
def cover(canv,doc):
    canv.setSubject('Native application programming on the Zephyr-80, SDK 0.2.0 and ABI 3');canv.setCreator('pBITz Technical Library');canv.setFillColor(ink);canv.rect(0,0,W,H,fill=1,stroke=0)
    canv.setFillColor(paper);canv.setFont('InstB',12);canv.drawString(M,H-22*mm,'pBITz Technical Library')
    canv.setFont('Inst',11);canv.drawRightString(W-M,H-22*mm,'Volume 1')
    canv.setStrokeColor('#807568');canv.line(M,H-29*mm,W-M,H-29*mm)
    canv.setFont('CrimsonB',71);canv.drawString(M-2,H-73*mm,'KonaOS')
    canv.setFont('Crimson',42);canv.drawString(M-1,H-89*mm,'Developer’s Manual')
    canv.setFont('Inst',13);canv.drawString(M,H-109*mm,'Native application programming on the Zephyr-80')
    canv.drawImage(str(P/'plates/cover.png'),M-12,37*mm,live+24,(live+24)*630/1280)
    canv.line(M,30*mm,W-M,30*mm);canv.setFont('Inst',10)
    canv.drawString(M,22*mm,'SDK 0.2.0    /    ABI 3');canv.drawRightString(W-M,22*mm,'First edition   ·   December 2026')
def regular(canv,doc):
    canv.setFillColor(copper);canv.setFont('Inst',8);canv.drawString(M,H-10*mm,'pBITz Technical Library   /   Volume 1')
    canv.drawRightString(W-M,H-10*mm,'KonaOS Developer’s Manual')
    canv.setStrokeColor(rule);canv.line(M,H-13*mm,W-M,H-13*mm)
class Book(BaseDocTemplate):
    running=''
    def beforeDocument(self):
        self.running='Contents'
        self.locations={}
        self.part=''
        self.subcount=0
    def afterFlowable(self,f):
        if hasattr(f,'anchor'):
            self.locations[f.anchor]=self.page
            if f.anchor.startswith('app-'):
                self.part=f.anchor.removeprefix('app-').upper()
            else:
                self.part={'ch1':'I','ch5':'II','ch16':'III'}.get(f.anchor,self.part)
            self.canv.bookmarkPage(f.anchor);self.canv.addOutlineEntry(f.name,f.anchor,level=0)
            group={'start':'Front matter','ch1':'I · Foundations','ch5':'II · Building and the SDK','ch16':'III · Applications in operation','app-a':'Appendices'}
            if f.anchor in group:
                self.notify('TOCEntry',(0,'<b>'+group[f.anchor]+'</b>',self.page,f.anchor))
            text=f.name if f.number=='Front matter' else f.number.split('/')[0].strip()+'    '+f.name
            self.notify('TOCEntry',(0,text,self.page,f.anchor))
            self.running=f.name
        elif hasattr(f,'subtitle'):
            self.subcount+=1
            marker='topic-'+str(self.subcount)
            self.canv.bookmarkHorizontalAbsolute(marker,self.frame._y)
            self.canv.addOutlineEntry(f.subtitle,marker,level=1,closed=True)
def foot(canv,doc):
    appendix=doc.part in tuple('ABCDE')
    if doc.part:
        if appendix:
            pos,color=3+ord(doc.part)-ord('A'),'#526369'
        else:
            pos,color={'I':(0,teal),'II':(1,ink),'III':(2,copper)}[doc.part]
        y=H-(46+pos*19)*mm
        canv.setFillColor(color);canv.rect(W-4.4*mm,y,4.4*mm,14*mm,fill=1,stroke=0)
        canv.saveState();canv.setFillColor('white');canv.setFont('InstB',7.4)
        canv.translate(W-1.25*mm,y+7*mm);canv.rotate(90);canv.drawCentredString(0,0,doc.part);canv.restoreState()
    canv.setFillColor(ink);canv.setFont('Inst',8.5);canv.drawString(M,9*mm,doc.running)
    folio=f'{doc.part} · {doc.page}' if appendix else str(doc.page)
    canv.drawRightString(W-M,9*mm,folio)
mem=BytesIO()
doc=Book(mem,pagesize=(W,H),title='KonaOS Developer’s Manual',author='pBITz Technical Library')
frame=Frame(M,16*mm,live,H-35*mm,id='main',leftPadding=0,rightPadding=0,topPadding=0,bottomPadding=0)
doc.addPageTemplates([PageTemplate('cover',[frame],onPage=cover),PageTemplate('inside',[frame],onPage=regular,onPageEnd=foot)])
story.extend([NextPageTemplate('inside'),Spacer(1,2),PageBreak(),Paragraph('Volume 1',kicker),Paragraph('Contents',head),toc,PageBreak()])
for el in docroot.xpath('//main/section'):
    key=el.get('id');labeltext=el.find('div').text_content().replace('\xa0',' ').strip()
    section(labeltext,el.find('h2').text_content(),key)
    first=True
    for node in el:
        if node.tag=='h2' or node.get('class') in ('meta','print-only','download'):continue
        flow(node,first);first=False

    if key!='app-e':story.append(PageBreak())
doc.multiBuild(story)
writer=PdfWriter(clone_from=PdfReader(mem))
for p in [BOOK/'index.html']:writer.add_attachment(p.name,p.read_bytes())
with (BOOK/'KonaOS-Developers-Manual.pdf').open('wb') as f:writer.write(f)
