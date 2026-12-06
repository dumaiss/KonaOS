"""Paginated call reference with a linked alphabetical index."""
from html import escape
from io import BytesIO
from pypdf import PdfReader, PdfWriter
from reportlab.lib import colors
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import mm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import BaseDocTemplate, Flowable, Frame, KeepTogether, PageBreak, PageTemplate, Paragraph, Spacer, TableStyle
from reportlab.platypus.tableofcontents import TableOfContents
from catalog import BOOK, FONTS

W,H=174*mm,248*mm
M=17*mm
WIDTH=W-2*M
INK='#193330'
GREEN='#2a6556'
MUTED='#4b625b'
LINE='#b4c9bf'
TINT='#edf2ea'

def style(name,face,size,lead,**kw):
    return ParagraphStyle(name,fontName=face,fontSize=size,leading=lead,textColor=INK,**kw)

def register_fonts():
    for name,file in [('Text','CrimsonPro-Regular'),('Display','CrimsonPro-Bold'),('Sans','InstrumentSans-Regular'),('Med','InstrumentSans-Bold'),('Mono','IBMPlexMono-Regular')]:
        pdfmetrics.registerFont(TTFont(name,str(FONTS/(file+'.ttf'))))

class ReferenceDoc(BaseDocTemplate):
    def beforeDocument(self):
        self.pages_by_name={}
        self.current=''
    def afterFlowable(self,flowable):
        if not hasattr(flowable,'marker'):
            return
        key,title,level=flowable.marker
        self.canv.bookmarkHorizontalAbsolute(key, self.frame._y+flowable.height)
        self.canv.addOutlineEntry(title,key,level=level,closed=True)
        if level==0:
            self.current=title
            self.notify('TOCEntry',(0,escape(title),self.page,key))
        if level==2:
            self.pages_by_name[title]=self.page

class Alphabet(Flowable):
    """A fixed two-column run; all destinations have been paginated by now."""
    ROWS=38
    LEAD=13.0
    def __init__(self,names):
        super().__init__()
        self.names=names
    def wrap(self,w,h):
        self.width=w
        self.height=min(len(self.names),self.ROWS)*self.LEAD
        return w,self.height
    def draw(self):
        c=self.canv
        for i,name in enumerate(self.names):
            column,row=divmod(i,self.ROWS)
            x=column*(self.width/2+5)
            right=x+self.width/2-9
            y=self.height-(row+1)*self.LEAD+3
            c.setFillColor(INK)
            c.setFont('Mono',7.7)
            c.drawString(x,y,name)
            c.setFont('Sans',8)
            c.setFillColor(GREEN)
            c.drawRightString(right,y,str(self._doctemplate.pages_by_name[name]))
            c.linkRect('', 'api-'+name, (x,y-2,right,y+9), relative=1,thickness=0)
            c.setStrokeColor(LINE); c.setLineWidth(.25)
            c.line(x,y-3,right,y-3)

def print_reference(libs):
    register_fonts()
    heading=style('section','Display',33,35,spaceAfter=8,keepWithNext=True)
    group=style('group','Display',19,21,spaceBefore=7,spaceAfter=3,keepWithNext=True)
    face=style('name','Med',12.6,15.2,spaceBefore=7,spaceAfter=3,keepWithNext=True)
    sig=style('signature','Mono',8.2,11.1,backColor=TINT,leftIndent=4,rightIndent=3,borderPadding=3,spaceAfter=6,keepWithNext=True)
    intro=style('intro','Text',13.2,16.2,spaceAfter=10)
    description=style('description','Text',11.5,14.2,spaceAfter=6,allowWidows=False,allowOrphans=False)
    label=style('label','Med',9.2,12,spaceAfter=3,keepWithNext=True)
    path=style('path','Mono',8.2,11,spaceAfter=4,keepWithNext=True)
    toc=TableOfContents(tableStyle=TableStyle([('LEFTPADDING',(0,0),(-1,-1),0),('RIGHTPADDING',(0,0),(-1,-1),0),('TOPPADDING',(0,0),(-1,-1),3),('BOTTOMPADDING',(0,0),(-1,-1),4)]))
    toc.levelStyles=[style('toc','Sans',11.6,14.2)]
    def pg(canvas,doc):
        canvas.setCreator('pBITz Technical Library')
        canvas.setSubject('KonaOS SDK 0.2.0 application libraries and ABI 3')
        canvas.setFillColor(GREEN)
        if doc.page==1:
            canvas.rect(0,H-9*mm,W,9*mm,stroke=0,fill=1)
        else:
            canvas.setFont('Med',8)
            canvas.drawString(M,H-10*mm,'KonaOS SDK Reference')
            canvas.drawRightString(W-M,H-10*mm,'SDK 0.2.0   /   ABI 3')
            canvas.setStrokeColor(LINE)
            canvas.line(M,H-13*mm,W-M,H-13*mm)
        canvas.setFont('Sans',8.4)
        canvas.drawRightString(W-M,9*mm,str(doc.page))
    def foot(canvas,doc):
        canvas.setFont('Sans',8.4)
        canvas.setFillColor(MUTED)
        canvas.drawString(M,9*mm,doc.current or 'pBITz Technical Library')
    buffer=BytesIO()
    doc=ReferenceDoc(buffer,pagesize=(W,H),title='KonaOS SDK Reference',author='pBITz Technical Library')
    frame=Frame(M,16*mm,WIDTH,H-35*mm,id='text',leftPadding=0,rightPadding=0,topPadding=0,bottomPadding=0)
    doc.addPageTemplates([PageTemplate('reference',[frame],onPage=pg,onPageEnd=foot)])
    story=[]
    def marked(text,st,key,title,level):
        h=Paragraph(escape(text),st)
        h.marker=(key,title,level)
        return h
    story.extend([Spacer(1,9),Paragraph('pBITz Technical Library',label),Paragraph('KonaOS SDK Reference',style('title','Display',44,44,spaceBefore=9,spaceAfter=12)),Paragraph('Application libraries for the Zephyr-80',intro),Paragraph('SDK 0.2.0   /   ABI 3   /   December 2026',label),Spacer(1,9),
                  Paragraph('Choose the library that owns the operation, or turn to the alphabetical index for a function by name. Each entry gives the target declaration and the conditions that matter at the call site. Link settings use the SDK’s exe_program rule.',description),
                  Paragraph('The companion offline HTML edition, attached to this PDF, includes searchable entries and complete public and ABI headers for the edition kit.',description),Spacer(1,8),Paragraph('Contents',group),toc])
    names=[]
    for i,lib in enumerate(libs,1):
        story.extend([PageBreak(),Paragraph(f'Library {i:02d}',label),marked(lib.title,heading,lib.key,lib.title,0),Paragraph(escape(lib.link),path),Paragraph(escape(lib.intro),intro)])
        for h in lib.headers:
            story.extend([marked(h.title,group,'header-'+h.path.replace('/','-'),h.title,1),Paragraph(escape(h.path),path),Paragraph(escape(h.note),description)])
            for entry in h.entries:
                names.append(entry.name)
                title=entry.name+('  ·  macro' if entry.macro else '')
                story.append(KeepTogether([marked(title,face,'api-'+entry.name,entry.name,2),Paragraph(escape(entry.signature),sig),Paragraph(escape(entry.description),description)]))
    names.sort(key=str.lower)
    nper=2*Alphabet.ROWS
    for k in range(0,len(names),nper):
        chunk=names[k:k+nper]
        story.append(PageBreak())
        if k==0:
            story.append(marked('Alphabetical index',heading,'index','Alphabetical index',0))
        else:
            story.append(Paragraph('Alphabetical index',group))
        story.extend([Paragraph(escape(chunk[0])+'   –   '+escape(chunk[-1]),path),Spacer(1,4),Alphabet(chunk)])
    doc.multiBuild(story)
    writer=PdfWriter(clone_from=PdfReader(buffer))
    writer.add_attachment('index.html',(BOOK/'index.html').read_bytes())
    with (BOOK/'KonaOS-SDK-Reference.pdf').open('wb') as out:
        writer.write(out)
