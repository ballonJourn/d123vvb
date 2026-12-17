import os
import io, numpy as np
from PIL import Image
from skimage.metrics import structural_similarity as ssim
ref=Image.open(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','samples','erya_map_640x384_q80.jpg')).convert('RGB')
R=np.asarray(ref.resize((800,480),Image.LANCZOS)).astype(np.float32)
def m(a):
    mse=((a-R)**2).mean(); return 10*np.log10(255**2/mse), ssim(R,a,channel_axis=2,data_range=255)
def up(im): return np.asarray(im.resize((800,480),Image.LANCZOS)).astype(np.float32)
print("size   q   bytes | lossless-resize PSNR/SSIM | after JPEG PSNR/SSIM | JPEG cost dSSIM")
for (w,h) in [(320,192),(400,240),(480,288),(640,384)]:
    lr=ref.resize((w,h),Image.LANCZOS)
    a=m(up(lr))
    for q in (120,140,160):
        b=io.BytesIO(); lr.save(b,'JPEG',quality=q-100,subsampling=2)
        d=Image.open(io.BytesIO(b.getvalue())).convert('RGB')
        c=m(up(d))
        print(f"{w}x{h} {q} {len(b.getvalue()):6d} | {a[0]:.2f}/{a[1]:.4f} | {c[0]:.2f}/{c[1]:.4f} | {a[1]-c[1]:.4f}")
