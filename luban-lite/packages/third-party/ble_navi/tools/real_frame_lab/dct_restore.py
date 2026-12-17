import os
import io, numpy as np
from PIL import Image
from scipy import ndimage as ndi
from scipy.fft import dctn, idctn
from skimage.metrics import structural_similarity as ssim
ref=Image.open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','samples','erya_map_640x384_q80.jpg')).convert('RGB')
R=np.asarray(ref.resize((800,480),Image.LANCZOS)).astype(np.float32)
STD=np.array([16,11,10,16,24,40,51,61,12,12,14,19,26,58,60,55,14,13,16,24,40,57,69,56,14,17,22,29,51,87,80,62,18,22,37,56,68,109,103,77,24,35,55,64,81,104,113,92,49,64,78,87,103,121,120,101,72,92,95,98,112,100,103,99],float).reshape(8,8)
def qtab(qual):
    s=5000/qual if qual<50 else 200-2*qual
    return np.clip(np.floor((STD*s+50)/100),1,255)
def blocks(p):
    h,w=p.shape; return p.reshape(h//8,8,w//8,8).transpose(0,2,1,3)
def unblocks(b):
    nh,nw=b.shape[:2]; return b.transpose(0,2,1,3).reshape(nh*8,nw*8)
def fdct(p): return dctn(blocks(p),axes=(2,3),norm='ortho')
def idct(c): return unblocks(idctn(c,axes=(2,3),norm='ortho'))
def sigma_filter(p,sig,r=1):
    # edge-preserving: average neighbours within +-sig of centre
    h,w=p.shape; pp=np.pad(p,r,mode='edge'); num=np.zeros_like(p); den=np.zeros_like(p)
    for dy in range(-r,r+1):
        for dx in range(-r,r+1):
            n=pp[r+dy:r+dy+h, r+dx:r+dx+w]; wgt=(np.abs(n-p)<=sig).astype(np.float32)
            num+=wgt*n; den+=wgt
    return num/den
def restore(plane,Q,iters,sig,r=1):
    c0=np.round(fdct(plane-128)/Q)            # recover the quantised indices
    lo=(c0-0.5)*Q; hi=(c0+0.5)*Q
    x=idct(c0*Q)+128
    for _ in range(iters):
        y=sigma_filter(x,sig,r)
        c=np.clip(fdct(y-128),lo,hi)
        x=idct(c)+128
    return x
def ycc(img): 
    a=np.asarray(img.convert('YCbCr')).astype(np.float32); return a[...,0],a[...,1],a[...,2]
def torgb(y,cb,cr):
    return np.stack([y+1.402*(cr-128), y-0.344136*(cb-128)-0.714136*(cr-128), y+1.772*(cb-128)],-1)
def up(a): 
    return np.asarray(Image.fromarray(np.clip(a,0,255).astype(np.uint8)).resize((800,480),Image.LANCZOS)).astype(np.float32)
def met(a):
    mse=((a-R)**2).mean(); return 10*np.log10(255**2/mse), ssim(R,a,channel_axis=2,data_range=255)
def run(w,h,q,iters_list,sigs):
    lr=ref.resize((w,h),Image.LANCZOS)
    pad=lambda im:im
    b=io.BytesIO(); lr.save(b,'JPEG',quality=q-100,subsampling=2)
    dec=Image.open(io.BytesIO(b.getvalue())).convert('RGB')
    W,H=(w//8)*8,(h//8)*8
    assert (w%16==0 and h%16==0)
    Y,Cb,Cr=ycc(dec)
    Qy=qtab(q-100)
    base=up(np.asarray(dec).astype(np.float32))
    print(f'--- {w}x{h} q{q} {len(b.getvalue())} B   baseline lanczos: PSNR/SSIM = %.2f/%.4f'%met(base))
    for sig in sigs:
        for it in iters_list:
            Yr=restore(Y,Qy,it,sig)
            out=up(torgb(Yr,Cb,Cr))
            print(f'   luma restore iters={it} sigma={sig:2d}: PSNR/SSIM = %.2f/%.4f'%met(out))
    return dec,Y,Cb,Cr
run(480,288,120,[1,2,4],[8,14,22])
run(320,192,130,[2],[14])

print("=== which plane carries the JPEG loss? (480x288 q120) ===")
w,h,q=480,288,120
lr=ref.resize((w,h),Image.LANCZOS)
b=io.BytesIO(); lr.save(b,'JPEG',quality=q-100,subsampling=2)
dec=Image.open(io.BytesIO(b.getvalue())).convert('RGB')
y0,cb0,cr0=ycc(lr); y1,cb1,cr1=ycc(dec)
print('MSE luma %.1f  Cb %.1f  Cr %.1f'%(((y0-y1)**2).mean(),((cb0-cb1)**2).mean(),((cr0-cr1)**2).mean()))
def m(a): 
    mse=((a-R)**2).mean(); return '%.2f/%.4f'%(10*np.log10(255**2/mse), ssim(R,a,channel_axis=2,data_range=255))
print('lossless lowres            ', m(up(np.asarray(lr).astype(np.float32))))
print('jpeg luma + TRUE chroma    ', m(up(torgb(y1,cb0,cr0))))
print('TRUE luma + jpeg chroma    ', m(up(torgb(y0,cb1,cr1))))
print('jpeg everything            ', m(up(np.asarray(dec).astype(np.float32))))
