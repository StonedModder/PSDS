"""Bounded, in-memory captures. No camera data or screenshot files on disk."""
from collections import OrderedDict
from hashlib import sha256
from io import BytesIO
from secrets import token_hex
from typing import Literal

from PIL import Image, ImageChops, ImageStat

from .link import PAIR_BYTES

Screen=Literal['top','bottom']


def strongest(image):
    r,g,b=image.split()
    return ImageChops.lighter(ImageChops.lighter(r,g),b)


def describe(image):
    return {'width':image.width,'height':image.height,
            'sha256':sha256(image.tobytes()).hexdigest(),
            'black_pct':round(100*strongest(image).histogram()[0]/(image.width*image.height),5),
            'mean_rgb':[round(x,2) for x in ImageStat.Stat(image).mean]}


class Frames:
    def __init__(self):
        self.pairs=OrderedDict()

    def add(self, frame, rgb):
        if len(rgb)!=PAIR_BYTES:
            raise ValueError('Incomplete capture.')
        key=token_hex(8)
        split=400*240*3
        pair={'top':Image.frombytes('RGB',(400,240),rgb[:split]),
              'bottom':Image.frombytes('RGB',(320,240),rgb[split:])}
        self.pairs[key]=pair
        if len(self.pairs)>16:
            self.pairs.popitem(last=False)
        return {'id':key,'frame':frame,**{k:describe(im) for k,im in pair.items()}}

    def _image(self,key,screen):
        try:
            return self.pairs[key][screen]
        except KeyError:
            raise ValueError('Capture not found or expired.') from None

    def png(self,key,screen):
        buffer=BytesIO()
        self._image(key,screen).save(buffer,'PNG')
        return buffer.getvalue()

    def diff(self,before,after,screen,region,tolerance):
        a,b=(self._image(k,screen) for k in (before,after))
        x,y,w,h=region or (0,0,a.width,a.height)
        if x<0 or y<0 or w<1 or h<1 or x+w>a.width or y+h>a.height:
            raise ValueError('Region outside the screen.')
        box=(x,y,x+w,y+h)
        delta=strongest(ImageChops.difference(a.crop(box),b.crop(box)))
        mask=delta.point(lambda value: 255 if value>tolerance else 0)
        changed=mask.histogram()[255]
        bbox=mask.getbbox()
        bounds=None
        if bbox:
            x0,y0,x1,y1=bbox
            bounds=[x+x0,y+y0,x1-x0,y1-y0]
        return dict(screen=screen,region=[x,y,w,h],tolerance=tolerance,changed=changed,
                    changed_pct=round(changed*100/(w*h),6),bounds=bounds,max_delta=delta.getextrema()[1])
