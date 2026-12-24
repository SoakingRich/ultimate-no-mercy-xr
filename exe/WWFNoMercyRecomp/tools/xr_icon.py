"""Draws the Quest app's icon (our own drawing, no game art): xr_icon.py assets/InterVariable.ttf quest/res/drawable/icon.png"""
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont, ImageChops
N=2048; img=Image.new('RGB',(N,N),(13,16,30)); 
g=Image.new('L',(1,N)); [g.putpixel((0,y),int(90*(y/N))) for y in range(N)]
img=Image.composite(Image.new('RGB',(N,N),(44,40,110)),img,g.resize((N,N)))
glow=Image.new('RGB',(N,N)); d=ImageDraw.Draw(glow); d.ellipse((200,900,1848,1760),fill=(0,120,170)); img=ImageChops.add(img,glow.filter(ImageFilter.GaussianBlur(150)))
d=ImageDraw.Draw(img); cx=1024
B=(cx,820); R=(1790,1190); F=(cx,1590); L=(258,1190); H=150
up=lambda p,h:(p[0],p[1]-h)
d.polygon([L,F,up(F,-H),up(L,-H)],fill=(24,28,52)); d.polygon([F,R,up(R,-H),up(F,-H)],fill=(16,19,38))
d.polygon([B,R,F,L],fill=(226,232,244)); mid=lambda a,b,t:(a[0]+(b[0]-a[0])*t,a[1]+(b[1]-a[1])*t)
c=(cx,1200); d.line([L,F,R],fill=(70,200,255),width=16)
ropes=[(130,(255,70,80)),(230,(245,245,250)),(330,(60,170,255))]
def rope(a,b,w):
    for h,col in ropes: d.line([up(a,h),up(b,h)],fill=col,width=w)
def post(p,w): d.rounded_rectangle((p[0]-w,p[1]-380,p[0]+w,p[1]+10),w,fill=(200,208,225)); d.rounded_rectangle((p[0]-w,p[1]-380,p[0]-w//3,p[1]+10),w//3,fill=(255,255,255))
rope(L,B,14); rope(B,R,14); post(B,20); post(L,30); post(R,30)
f=ImageFont.truetype(sys.argv[1],400)
try: f.set_variation_by_axes([32,900])
except Exception: pass
t=Image.new('L',(N,N)); ImageDraw.Draw(t).text((cx,1085),'XR',font=f,fill=255,anchor='mm')
t=t.resize((N,int(N*0.62)),Image.LANCZOS); m=Image.new('L',(N,N)); m.paste(t,(0,int(1085-1085*0.62))); img.paste((28,34,70),(0,0),m)
d=ImageDraw.Draw(img); rope(L,F,20); rope(F,R,20); post(F,38)
img=img.resize((512,512),Image.LANCZOS); img.save(sys.argv[2],optimize=True)
