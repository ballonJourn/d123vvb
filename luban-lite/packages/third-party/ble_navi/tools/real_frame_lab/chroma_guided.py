import io, numpy as np
from PIL import Image
from skimage.metrics import structural_similarity as ssim
import os
exec(open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'dct_restore.py')).read().split("def run(")[0])   # reuse helpers (ref,R,ycc,torgb,up,met)
def box2(p): return p.reshape(p.shape[0]//2,2,p.shape[1]//2,2).mean((1,3))
def guided_up(c_lo, y_hi, sig, r=1):
    H,W=y_hi.shape; h,w=c_lo.shape
    y_lo=box2(y_hi)
    ii=np.arange(H); jj=np.arange(W)
    fy=(ii+0.5)/2-0.5; fx=(jj+0.5)/2-0.5
    y0=np.floor(fy).astype(int); x0=np.floor(fx).astype(int)
    num=np.zeros((H,W),np.float32); den=np.zeros((H,W),np.float32)
    for dy in range(-r,r+2):
        for dx in range(-r,r+2):
            yy=np.clip(y0+dy,0,h-1); xx=np.clip(x0+dx,0,w-1)
            sp=np.exp(-(((yy-fy)[:,None])**2+((xx-fx)[None,:])**2)/(2*0.7**2))
            rg=np.exp(-((y_lo[yy[:,None],xx[None,:]]-y_hi)**2)/(2*sig**2))
            wgt=sp*rg
            num+=wgt*c_lo[yy[:,None],xx[None,:]]; den+=wgt
    return num/np.maximum(den,1e-6)
def bil_up(c_lo):
    return np.asarray(Image.fromarray(c_lo.astype(np.float32),mode='F').resize((c_lo.shape[1]*2,c_lo.shape[0]*2),Image.BILINEAR))
for (w,h,q) in [(480,288,120),(320,192,130),(400,240,130)]:
    lr=ref.resize((w,h),Image.LANCZOS)
    b=io.BytesIO(); lr.save(b,'JPEG',quality=q-100,subsampling=2)
    dec=Image.open(io.BytesIO(b.getvalue())).convert('RGB')
    Y,Cb,Cr=ycc(dec); cbl,crl=box2(Cb),box2(Cr)
    print(f'--- {w}x{h} q{q} {len(b.getvalue())} B')
    print('  as decoded (VE/PIL)            %.2f/%.4f'%met(up(np.asarray(dec).astype(np.float32))))
    print('  bilinear chroma                %.2f/%.4f'%met(up(torgb(Y,bil_up(cbl),bil_up(crl)))))
    for sig in (6,12,24,48):
        o=up(torgb(Y,guided_up(cbl,Y,sig),guided_up(crl,Y,sig)))
        print(f'  luma-guided chroma sigma={sig:2d}      %.2f/%.4f'%met(o))
        if (w,sig)==(480,12): Image.fromarray(np.clip(o,0,255).astype(np.uint8)).save('/tmp/real_frame_lab_out.png')
Image.fromarray(np.clip(up(np.asarray(dec).astype(np.float32)),0,255).astype(np.uint8)).save('/tmp/real_frame_lab_out.png')
