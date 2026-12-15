import io
from pathlib import Path
import pytest
from PIL import Image


def test_pair_and_diff():
    assert Path('debugger/frames.py').is_file(), 'No frame store'
    from debugger.frames import Frames
    frames=Frames()
    rgb=b'\x00\x11\x22'*400*240 + bytes(320*240*3)
    first=frames.add(2,rgb)
    assert first['top']['mean_rgb']==[0,17,34] and first['bottom']['black_pct']==100
    second=frames.add(5,rgb[:-3]+bytes([5,4,3]))
    assert first['id']!=second['id']
    diff=frames.diff(first['id'],second['id'],'bottom',None,0)
    assert diff['changed']==1 and diff['bounds']==[319,239,1,1] and diff['max_delta']==5
    assert frames.diff(first['id'],second['id'],'top',None,0)['changed']==0
    assert frames.diff(first['id'],second['id'],'bottom',(318,238,2,2),5)['changed']==0
    assert frames.diff(first['id'],second['id'],'bottom',(318,238,2,2),4)['changed_pct']==25
    png=frames.png(second['id'],'bottom')
    with Image.open(io.BytesIO(png)) as img:
        assert img.size==(320,240) and img.getpixel((319,239))==(5,4,3)
    for box in [(320,0,1,1),(0,0,-1,5),(315,0,6,7),(0,238,2,3)]:
        with pytest.raises(ValueError):
            frames.diff(first['id'],second['id'],'bottom',box,0)
    with pytest.raises(ValueError):
        frames.add(6,rgb[:-1])
    for i in range(20):
        frames.add(i+8,rgb)
    with pytest.raises(ValueError):
        frames.png(first['id'],'top')