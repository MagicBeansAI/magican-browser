# Key the approved Magican art (AppIcon.icon/Assets/magican.png, 1024 full-bleed) off its
# cream gradient and split it into animation layers. Pixels come only from the approved art.
import numpy as np, json
from PIL import Image
D='/private/tmp/claude-502/-Volumes-SSD1-magican-browser/a4116e3c-c6a7-404f-95bf-960e2568b0c7/scratchpad/brand/'
src=np.array(Image.open(D+'appicon_magican.png').convert('RGB')).astype(float)
H,W,_=src.shape; ys=np.arange(H)
vals=[]
for y in range(H):
    if 200<=y<=824: px=np.concatenate([src[y,20:60],src[y,964:1004]])
    elif y<200: px=src[y,200:700]
    else: px=src[y,620:900]
    vals.append(np.median(px,axis=0))
vals=np.array(vals); m=(ys>=70)&(ys<=954)
coef=[np.polyfit(ys[m],vals[m,c],4) for c in range(3)]
B=np.stack([np.polyval(coef[c],ys) for c in range(3)],1)
Bimg=np.repeat(B[:,None,:],W,1)
d=np.sqrt(((src-Bimg)**2).sum(2))
T=64.0; lo=3.0
def dil(x):
    y=x.copy(); y[1:]|=x[:-1]; y[:-1]|=x[1:]; y[:,1:]|=x[:,:-1]; y[:,:-1]|=x[:,1:]; return y
passable=d<T
out=(d<4)
while True:
    n=dil(out)&passable
    if (n==out).all(): break
    out=n
a=np.ones((H,W)); F=src.copy()
t=np.clip((d-lo)/(T-lo),0,1)
# shadow / dark-edge model: pixel is a darkened copy of the background
s=(src/Bimg).mean(2)
res=np.sqrt(((src-s[...,None]*Bimg)**2).sum(2))
ink=np.array([22.,16.,14.]); s_ink=(ink/B.mean(0)).mean()
inkNear=(src.mean(2)<80)
for _ in range(3): inkNear=dil(inkNear)
dark=out&(((res<10)&(s<0.995))|inkNear)
a_dark=np.clip((1-s)/(1-s_ink),0,1)
gen=out&~dark
a[gen]=t[gen]
a[dark]=a_dark[dark]
aa=np.maximum(a,1e-3)[...,None]
F=np.where(gen[...,None], Bimg+(src-Bimg)/aa, F)
F=np.where(dark[...,None], ink, F)
F=np.clip(F,0,255)
a[a<0.015]=0
X,Y=np.meshgrid(np.arange(W),ys)
for cx,cy in [(0,0),(W,0),(0,H),(W,H)]:
    a[(np.abs(X-cx)+np.abs(Y-cy))<260]=0
alpha=a
rgba=np.dstack([F,alpha*255]).astype(np.uint8)
Image.fromarray(rgba,'RGBA').save(D+'char_keyed.png')

lum=src.mean(2)
# --- layers ---
inBall=((X-700)**2+(Y-287)**2)<75**2
lines=(X>=740)&(Y<330)&~inBall&(alpha>0)
ball=inBall&(alpha>0)
# arm: dark pixels right of the shoulder seam, below the star's right point
armRegion=(X>=598)&(Y>=505)&(Y<=665)&(X<=740)
armCore=armRegion&(lum<120)
armMask=armCore.copy()
for _ in range(4): armMask=dil(armMask)&armRegion&(lum<225)
# star silhouette by radial trace of yellow pixels from the centroid
yellow=(src[...,0]>170)&(src[...,1]>100)&(src[...,2]<170)&(src[...,0]-src[...,2]>80)
cy,cx=np.argwhere(yellow).mean(0)
ang=np.radians(np.arange(0,360,0.5)); R=[]
for th in ang:
    r=np.arange(0,520,0.5); px=(cx+r*np.cos(th)).astype(int); py=(cy+r*np.sin(th)).astype(int)
    ok=(px>=0)&(px<W)&(py>=0)&(py<H); r,px,py=r[ok],px[ok],py[ok]
    hit=yellow[py,px]; R.append(r[hit].max() if hit.any() else 0)
R=np.array(R)
n=len(R); Rm=np.array([np.median(np.r_[R,R,R][n+i-8:n+i+9]) for i in range(n)])
R=np.maximum(R,Rm)
json.dump({'cx':float(cx),'cy':float(cy),'R':R.tolist()},open(D+'star_radial.json','w'))
# polygon mask of the star body
from PIL import ImageDraw
poly=[(cx+r*np.cos(t),cy+r*np.sin(t)) for r,t in zip(R,ang)]
pm=Image.new('L',(W,H),0); ImageDraw.Draw(pm).polygon(poly,fill=255)
starMask=np.array(pm)>0
am=armMask.copy()
for _ in range(2): am=dil(am)
hole=am&starMask   # star pixels hidden under the hand
# inpaint hole from surrounding body colour
body=rgba.copy().astype(float)
known=~armMask&(alpha>0.99)
cur=body[...,:3].copy(); kn=known.copy(); target=hole.copy()
for _ in range(40):
    if not (target&~kn).any(): break
    acc=np.zeros_like(cur); cnt=np.zeros((H,W))
    for dy,dx in [(-1,0),(1,0),(0,-1),(0,1),(-1,-1),(1,1),(-1,1),(1,-1)]:
        sh=np.roll(np.roll(cur,dy,0),dx,1); sk=np.roll(np.roll(kn,dy,0),dx,1)
        acc+=sh*sk[...,None]; cnt+=sk
    new=target&~kn&(cnt>0)
    cur[new]=acc[new]/cnt[new][:,None]; kn=kn|new
bodyL=rgba.copy()
bodyL[...,:3]=np.where(hole[...,None],cur,bodyL[...,:3]).astype(np.uint8)
bodyL[...,3]=np.where(hole,255,np.where(armMask|ball|lines,0,bodyL[...,3]))
def layer(mask):
    L=rgba.copy(); L[...,3]=np.where(mask,L[...,3],0); return L
Image.fromarray(bodyL,'RGBA').save(D+'L_body.png')
armL=rgba.copy()
cov=np.clip((225-lum)/110,0,1)
armA=np.where(alpha<1, alpha*255, cov*255)
armL[...,3]=np.where(armMask&~(hole&(cov<1)), armA, 0).astype(np.uint8)
armL[...,:3]=np.where(((cov<1)&(alpha>=1))[...,None], ink, armL[...,:3]).astype(np.uint8)
Image.fromarray(armL,'RGBA').save(D+'L_arm.png')
Image.fromarray(layer(ball),'RGBA').save(D+'L_ball.png')
# three motion lines as separate layers via column/row split (connected comps by flood)
lab=np.zeros((H,W),int); k=0
pts=np.argwhere(lines&(alpha>0.3))
for (py,px) in pts:
    if lab[py,px]: continue
    k+=1; comp=np.zeros((H,W),bool); comp[py,px]=True
    while True:
        n=dil(comp)&lines
        if (n==comp).all(): break
        comp=n
    lab[comp]=k
print('line comps',k)
for i in range(1,k+1):
    yy,xx=np.argwhere(lab==i).mean(0); print(i,round(xx),round(yy),(lab==i).sum())
    Image.fromarray(layer(lab==i),'RGBA').save(D+f'L_line{i}.png')
print('centroid',cx,cy)
p=Image.new('RGBA',(W,H),(29,22,34,255)); p.alpha_composite(Image.fromarray(bodyL,'RGBA'))
p.convert('RGB').resize((512,512),Image.LANCZOS).save(D+'prev_body_dark.png')
