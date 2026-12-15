"""One debugger session. Serialises every request; restores playback on exit."""
import asyncio

from .controls import Action
from .frames import Frames
from .link import Link

MAX_STEPS = 24
FIELD_TYPES = {'frame':int,'paused':bool,'actions':int,'button':(str,type(None)),
               'touch':(list,type(None))}


class Station:
    def __init__(self, args):
        self.args = args
        self.link = None
        self.frames = Frames()
        self.evidence = None
        self.paused_by_us = False
        self.lock = asyncio.Lock()

    @property
    def control(self):
        return self.args.control

    def summary(self):
        info = self.link.info if self.link and self.link.connected else None
        state = self.link.state if info else None
        return {'connected': bool(info),'mode': self.link.mode if info else 'fixture',
                'target': self.args.target,'read_only': not self.control,
                'build': info['build'] if info else None,
                'scene': info['scene'] if info else None,
                'executable_sha256': info['executable_sha256'] if info else None,
                **({k: state[k] for k in ('frame','paused','actions','button','touch')} if state else {}),
                'last_error': self.link.last_error if self.link else None}

    async def connect(self):
        async with self.lock:
            if self.link and self.link.connected:
                raise ValueError('Disconnect the active session first.')
            self.link = Link(self.args.forward,self.args.build,self.args.target,timeout=self.args.timeout)
            await self.link.connect()
            await self.link.request('STATUS')
            self.paused_by_us = False
            self.evidence = None
            return {**self.summary(),'connected':True}

    async def disconnect(self):
        async with self.lock:
            restored = await self._resume()
            if self.link:
                await self.link.close()
            self.evidence = None
            return {'connected':False,'restored':restored}

    async def _resume(self):
        if not self.paused_by_us or not (self.link and self.link.connected) or not self.control:
            self.paused_by_us = False
            return True
        try:
            await self.link.request('RESUME')
            self.paused_by_us = False
            return True
        except ValueError:
            return False

    def _need_control(self):
        if not self.control:
            raise ValueError('Read-only session. Reconnect with --control to change playback or input.')
        if not (self.link and self.link.connected):
            raise ValueError('Connect first.')

    async def _pause_for_input(self, state=None):
        if state is None:
            state = await self.link.request('STATUS')
        if not state['paused']:
            state = await self.link.request('PAUSE')
            self.paused_by_us = True
        return state

    async def step(self,frames):
        self._need_control()
        async with self.lock:
            await self._pause_for_input()
            return await self.link.request(f'STEP {Action(op="step",frames=frames).frames}')

    async def press(self,button):
        self._need_control()
        async with self.lock:
            action = Action(op='press',button=button)
            await self._pause_for_input()
            return await self.link.request(action.command())

    async def playback(self,action):
        self._need_control()
        async with self.lock:
            if action == 'pause':
                state = await self.link.request('PAUSE')
                self.paused_by_us = True
            else:
                state = await self.link.request('RESUME')
                self.paused_by_us = False
            return state

    async def capture(self,screen):
        if not (self.link and self.link.connected):
            raise ValueError('Connect first.')
        async with self.lock:
            if screen not in ('top','bottom'):
                raise ValueError('Unknown screen.')
            packet = await self.link.request('CAPTURE')
            info = self.frames.add(packet['frame'],packet['rgb'])
            return {**info[screen],'id':info['id'],'frame':info['frame']}

    async def stats(self):
        if not (self.link and self.link.connected):
            raise ValueError('Connect first.')
        async with self.lock:
            return await self.link.request('STATS')

    async def events(self):
        if not (self.link and self.link.connected):
            raise ValueError('Connect first.')
        async with self.lock:
            return await self.link.request('EVENTS')

    async def scenario(self,steps):
        self._need_control()
        actions = self._parse(steps)
        async with self.lock:
            start = await self.link.request('STATUS')
            final_pause = start['paused']
            await self._pause_for_input(start)
            report = {'passed':False,'steps':[],'failed_step':None,'frames':[],'stats':None,'restored':True}
            try:
                for number,action in enumerate(actions,1):
                    entry = await self._apply(action)
                    report['steps'].append(entry)
                    if entry.get('id'):
                        report['frames'].append(entry['id'])
                    if not entry['ok']:
                        report['failed_step'] = number
                        break
                else:
                    report['passed'] = True
                try:
                    report['stats'] = await self.link.request('STATS')
                except ValueError:
                    report['stats'] = None
            except ValueError:
                if report['failed_step'] is None:
                    report['failed_step'] = len(report['steps']) + 1
            finally:
                if not final_pause:
                    report['restored'] = await self._resume()
                else:
                    self.paused_by_us = False
            try:
                state = await self.link.request('STATUS')
            except ValueError:
                state = None
            self.evidence = {'scenario':report,'state':state}
            return report

    def _parse(self,steps):
        if not isinstance(steps,list) or not 1 <= len(steps) <= MAX_STEPS:
            raise ValueError(f'Provide 1-{MAX_STEPS} steps.')
        if sum(step.get('frames') or 0 for step in steps if isinstance(step,dict)) > 600:
            raise ValueError('At most 600 stepped frames per scenario.')
        actions = []
        for step in steps:
            try:
                actions.append(Action.model_validate(step))
            except Exception:
                raise ValueError('Invalid step.') from None
        return actions

    async def _apply(self,action):
        if action.op == 'expect':
            state = await self.link.request('STATUS')
            actual = state[action.field]
            if action.value is None:
                ok = actual is None
            elif isinstance(action.value,bool):
                ok = actual is action.value
            else:
                ok = type(actual) is int and actual == action.value
            return {'op':'expect','field':action.field,'ok':bool(ok)}
        if action.op == 'capture':
            packet = await self.link.request('CAPTURE')
        else:
            await self.link.request(action.command())
        if action.op == 'capture':
            info = self.frames.add(packet['frame'],packet['rgb'])
            return {'op':'capture','ok':True,'id':info['id']}
        return {'op':action.op,'ok':True}
