from pathlib import Path
import pytest


def test_vectors():
    assert Path('debugger/controls.py').exists(), 'Missing GamePad mapping'
    from debugger.controls import Touch
    for x,y,a,b in [(107,0,0,0),(108,1,0,0),(426,239,159,119),(427,240,160,120),(746,479,319,239)]:
        assert Touch(op='touch',space='gamepad',x=x,y=y).command()==f'TOUCH {a} {b} 1'
    for x,y in [(106,0),(747,0),(0,0),(853,0),(120,-1),(745,480)]:
        with pytest.raises(ValueError):
            Touch(op='touch',space='gamepad',x=x,y=y)