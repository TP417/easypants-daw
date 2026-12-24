"""End-to-end checks on an isolated local profile. No artist media or account."""
from pathlib import Path
from tempfile import TemporaryDirectory
import argparse
import array
import json
import math
import os
import plistlib
import subprocess
import time
import wave


def check(bundle, count, seconds):
    exe = bundle.resolve()/'Contents/MacOS/EasypantsConnect'
    with TemporaryDirectory(prefix='Easypants production ') as folder:
        root = Path(folder)
        data = root/'Data'
        agents = data/'agents'
        agents.mkdir(mode=0o700, parents=True)
        (agents/'enabled').touch(mode=0o600)
        env = dict(os.environ, TGP_DATA=str(data), TGP_PLUGIN_TEST_ROOT=str(root/'Plugins'),
                   TGP_SCREENSHOT=str(root/'Silent.png'), TGP_SCREENSHOT_FRAME='0')
        guard = {}

        def call(op, reject=False, **args):
            body = {} if op in ('session','mix','guide','close') else guard.copy()
            body.update(args)
            result = subprocess.run([exe,'--call','easypants_'+op], text=True, capture_output=True,
                                    env=env, input=json.dumps(body)+'\n', timeout=240)
            assert result.stdout, (op, result.stderr)
            answer = json.loads(result.stdout)
            assert ('error' in answer) == reject, (op, str(answer)[:500])
            if not reject:
                guard.update({k:answer[k] for k in ('revision','session','token') if k in answer})
            return answer

        def ready():
            for _ in range(1800):
                state = call('session')
                if not state.get('loading'):
                    assert not state['issues'] and state['mode']=='headless'
                    return state
                time.sleep(.1)
            raise TimeoutError('Loading media')

        def close():
            call('close', session=guard['session'],revision=guard['revision'],approved=True)
            guard.clear()
            time.sleep(.5)

        assert 'Mastering' in call('guide',topic='mastering')['section']
        assert not (agents/'session.lock').exists()
        rate = 48000
        tone = array.array('h',(int(110*math.sin(j*math.tau*997/rate)) for j in range(rate)))
        paths = []
        total = [v*count for v in tone]
        for i in range(count):
            p = root/(str(i)+' untrimmed '+'x'*118+'.wav')
            # Distinct sample-accurate markers make misalignment visible.
            data = tone[:]
            data[i] += 1000+i
            total[i] += 1000+i
            with wave.open(str(p),'wb') as f:
                f.setparams((1,2,rate,0,'NONE',''))
                for _ in range(seconds):
                    f.writeframesraw(data)
            paths.append(str(p))
        then = time.monotonic()
        call('mix',privateSession=True,scope='mix',stems=paths)
        state = ready()
        assert state['trackCount']==count+1 and state['durationSeconds']==seconds
        pid = int((agents/'session.lock').read_text())
        rss = int(subprocess.check_output(['ps','-p',str(pid),'-o','rss=']))
        times = {'loadedSeconds':time.monotonic()-then,'residentKiB':rss}
        tracks = [t['id'] for t in state['tracks']]
        t = tracks[0]
        call('mixer',token='wrong',trackId=t,level=-5,reject=True)
        then = time.monotonic()
        wav = root/'Unity.wav'
        assert call('render',path=str(wav))['frames']==rate*seconds
        times['renderSeconds']=time.monotonic()-then
        expected = array.array('f',(i/32768 for i in total for _ in range(2))).tobytes()
        with wav.open('rb') as f:
            assert f.read(44)[36:40]==b'data'
            for _ in range(seconds):
                assert f.read(len(expected))==expected, 'nonzero residual'
            assert not f.read(1)
        for i in (0,count//2,count-1):
            call('mixer',trackId=tracks[i],mute=True)
            muted = root/f'Without {i}.wav'
            call('render',path=str(muted),endSeconds=.1)
            samples=array.array('f',muted.read_bytes()[44:])
            assert samples[2*i]==(count-1)*tone[i]/32768
            call('history',action='undo')
        then = time.monotonic()
        levels=call('analyze',timelineBins=4)['measurement']
        assert levels['frames']==seconds*rate and levels['correlation']==1 and len(levels['timeline'])==4
        times['analysisSeconds']=time.monotonic()-then
        if seconds<=5:
            assert call('analyze',file=str(wav),timelineBins=4)['measurement']==levels
        call('scan',all=True,reject=True)
        assert not call('scan',all=True,approved=True)['scanning']
        print('PASS',count,'tracks,',seconds,'s, all samples match;',times,flush=True)
        call('save_copy',path=str(root/'Source.easypants')) if seconds<=5 else None
        if seconds>5:
            # Avoid collecting gigabytes of test data. Terminate only this test-owned, unsaved tone.
            assert int((agents/'session.lock').read_text())==pid
            os.kill(pid,15)
            time.sleep(.4)
            return
        call('snapshot',action='mark',name='Flat')
        call('mixer',trackId=t,level=-5,pan=20)
        call('snapshot',action='restore',name='Flat')
        assert abs(call('session')['tracks'][0]['level'])<.01
        bus=call('routing',action='group',name='Music')['trackId']
        ret=call('routing',action='return',name='Room',pre=True)['trackId']
        call('routing',action='route',trackId=t,destinationId=bus)
        call('routing',action='send',trackId=t,destinationId=ret,level=-12)
        call('routing',action='sidechain',trackId=t,sourceId=tracks[1],threshold=-65,depth=7)
        call('routing',action='sidechain',trackId=tracks[1],sourceId=t,reject=True)
        call('automation',trackId=t,control='level',points=[0,-6,2,-12,4,-6])
        call('automation',trackId=t,control='level',points=[0,0],reject=True)
        ready()
        edited=call('analyze',reference=str(wav))
        assert abs(edited['matchGainDb'])>.001
        file=root/'Routed.easypants'
        call('save_copy',path=str(file))
        assert plistlib.loads((file/'Project.plist').read_bytes())['version']==2
        close()
        call('mix',source=str(file),privateSession=True,scope='mix')
        s=ready()
        assert s['tracks'][0]['groupId']==bus and s['tracks'][0]['duck']['sourceId']==tracks[1]
        assert call('analyze')['measurement']==edited['measurement']
        call('transport',action='locate',beat=1)
        call('transport',action='play')
        time.sleep(.4)
        assert call('session')['beat']>1
        call('transport',action='stop')
        close()
        print('PASS mixer, scoped permissions, snapshot, group, return, send, sidechain, automation, recall, muted transport')


if __name__=='__main__':
    args=argparse.ArgumentParser()
    args.add_argument('--bundle',type=Path,default=Path('build/Easypants.app'))
    args.add_argument('--large',action='store_true')
    opts=args.parse_args()
    check(opts.bundle,100,120 if opts.large else 4)
