"""Translate a GamePad tap into one lower-screen pixel, or refuse it."""
from typing import Annotated, Literal

from pydantic import BaseModel, ConfigDict, Field, model_validator

LEFT = (854 - 640) // 2
RIGHT = LEFT + 640
BUTTONS = ('A','B','X','Y','L','R','START','SELECT','UP','DOWN','LEFT','RIGHT')
FIELDS = ('frames','button','space','x','y','screen','field','value')


class Action(BaseModel):
    model_config = ConfigDict(strict=True, extra='forbid')
    op: Literal['step','press','touch','capture','expect']
    frames: Annotated[int,Field(ge=0,le=600)] | None = None
    button: Literal['A','B','X','Y','L','R','START','SELECT','UP','DOWN','LEFT','RIGHT'] | None = None
    space: Literal['gamepad','lower'] | None = None
    x: Annotated[int,Field(ge=0,le=853)] | None = None
    y: Annotated[int,Field(ge=0,le=479)] | None = None
    screen: Literal['top','bottom'] | None = None
    field: Literal['frame','paused','actions','button','touch'] | None = None
    value: bool | int | None = None

    @model_validator(mode='after')
    def shape(self):
        allowed = {'step':{'frames'},'press':{'button'},'touch':{'space','x','y','frames'},
                   'capture':{'screen'},'expect':{'field','value'}}[self.op]
        if {k for k in FIELDS if getattr(self,k) is not None} != allowed:
            raise ValueError('Wrong fields for ' + self.op)
        if self.op == 'step' and not self.frames:
            raise ValueError('Step needs 1-600 frames.')
        if self.op == 'touch' and self.frames is None:
            self.frames = 1
        if self.op == 'touch':
            self.pixel()
        return self

    def command(self):
        if self.op == 'touch':
            return f'TOUCH {self.pixel()[0]} {self.pixel()[1]} {self.frames}'
        if self.op == 'step':
            return f'STEP {self.frames}'
        if self.op == 'press':
            return f'PRESS {self.button} 1'
        raise ValueError('No direct command for ' + self.op)

    def pixel(self):
        if self.space == 'gamepad':
            if not (LEFT <= self.x < RIGHT and 0 <= self.y < 480):
                raise ValueError('Tap outside the lower screen.')
            return min(319,(self.x-LEFT)*320//640), min(239,self.y*240//480)
        if not (0 <= self.x < 320 and 0 <= self.y < 240):
            raise ValueError('Point outside the lower screen.')
        return self.x, self.y


def Touch(**data):
    return Action(**{'op':'touch','frames':1,**data})
