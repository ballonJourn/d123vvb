import os
import io, sys, numpy as np
from PIL import Image, ImageFilter
from skimage.metrics import structural_similarity as ssim
from scipy import ndimage as ndi
ref=Image.open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','samples','erya_map_640x384_q80.jpg')).convert('RGB')
ref800=ref.resize((800,480),Image.LANCZOS)
R=np.asarray(ref800).astype(np.float32)
def enc(img,q):
    b=io.BytesIO(); img.save(b,'JPEG',quality=q,subsampling=2); return b.getvalue()
def met(a):
    a=np.clip(a,0,255)
    mse=((a-R)**2).mean(); p=10*np.log10(255**2/mse)
    return p, ssim(R,a,channel_axis=2,data_range=255)
def up(lr,kind):
    return np.asarray(Image.fromarray(np.clip(lr,0,255).astype(np.uint8)).resize((800,480),kind)).astype(np.float32)
def unsharp_clamp(x,lr_bil,amt=0.8,sig=1.2):
    bl=ndi.gaussian_filter(x,(sig,sig,0))
    y=x+amt*(x-bl)
    mx=ndi.maximum_filter(lr_bil,(3,3,1)); mn=ndi.minimum_filter(lr_bil,(3,3,1))
    return np.minimum(np.maximum(y,mn),mx)
def ibp(lr,iters=8,lam=1.0):
    h,w=lr.shape[:2]
    hr=up(lr,Image.BICUBIC)
    L=Image.fromarray(np.clip(lr,0,255).astype(np.uint8))
    for _ in range(iters):
        d=np.asarray(Image.fromarray(np.clip(hr,0,255).astype(np.uint8)).resize((w,h),Image.BOX)).astype(np.float32)
        err=lr-d
        hr=hr+lam*up(err+128,Image.BICUBIC)-lam*128
    return hr
def run(w,h,q):
    lr_img=ref.resize((w,h),Image.LANCZOS)
    j=enc(lr_img,q-100)
    lr=np.asarray(Image.open(io.BytesIO(j)).convert('RGB')).astype(np.float32)
    out={}
    out['bilinear']=up(lr,Image.BILINEAR)
    out['lanczos']=up(lr,Image.LANCZOS)
    bil=out['bilinear']
    out['bicubic+usm']=unsharp_clamp(up(lr,Image.BICUBIC),bil,0.8,1.2)
    out['lanczos+usm']=unsharp_clamp(out['lanczos'],bil,1.0,1.2)
    out['ibp8']=ibp(lr,8,1.0)
    out['ibp8+clamp']=np.minimum(np.maximum(out['ibp8'],ndi.minimum_filter(bil,(5,5,1))),ndi.maximum_filter(bil,(5,5,1)))
    print(f'--- {w}x{h} q{q}: {len(j)} bytes')
    for k,v in out.items():
        p,s=met(v); print(f'  {k:14s} PSNR {p:5.2f} SSIM {s:.4f}')
    return out
for cfg in [(320,192,130),(352,208,120),(400,240,130),(480,288,120)]:
    o=run(*cfg)
    if cfg==(320,192,130):
        for k in ('bilinear','lanczos','ibp8+clamp','lanczos+usm'):
            Image.fromarray(np.clip(o[k],0,255).astype(np.uint8)).save(f'/tmp/real_frame_lab_c320_{k}.png')
