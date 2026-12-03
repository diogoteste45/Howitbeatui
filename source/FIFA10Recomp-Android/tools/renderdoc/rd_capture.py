# Runs inside qrenderdoc (--python). Starts the game through RenderDoc (rd_capture.json: exe, workdir,
# cmdline, out), then waits: each time the file "trigger" appears next to this script it captures
# `frames` consecutive frames (the game draws at ~30 fps while the window presents at the monitor's
# rate, so a single present-to-present frame often holds no game drawing). Ends when the game exits.
import json, os, time, traceback
import ctypes
import renderdoc as rd

HERE = os.path.dirname(os.path.abspath(__file__))
cfg = json.load(open(os.path.join(HERE, 'rd_capture.json')))
log = open(os.path.join(HERE, 'rd_capture.log'), 'w')


def say(*a):
    log.write(time.strftime('%H:%M:%S ') + ' '.join(str(x) for x in a) + '\n')
    log.flush()


try:
    opts = rd.CaptureOptions()
    res = rd.ExecuteAndInject(cfg['exe'], cfg['workdir'], cfg['cmdline'], [], cfg['out'], opts, False)
    say('inject', res.result, 'ident', res.ident)
    tc = None
    for _ in range(100):
        tc = rd.CreateTargetControl('', res.ident, 'fifa10-recomp', True)
        if tc is not None:
            break
        time.sleep(0.5)
    say('connected', tc is not None)
    trigger = os.path.join(HERE, 'trigger')
    f9_was = False
    while True:
        f9 = bool(ctypes.windll.user32.GetAsyncKeyState(0x78) & 0x8000)  # F9
        if f9 and not f9_was:
            open(trigger, 'w').write('6')
        f9_was = f9
        if os.path.exists(trigger):
            try:
                n = int(open(trigger).read().strip() or '6')
            except Exception:
                n = 6
            os.remove(trigger)
            tc.TriggerCapture(n)
            say('triggered', n, 'frames')
        msg = tc.ReceiveMessage(None)
        if msg.type == rd.TargetControlMessageType.Disconnected:
            say('game closed')
            break
        if msg.type == rd.TargetControlMessageType.NewCapture:
            say('capture', msg.newCapture.path, 'frame', msg.newCapture.frameNumber)
        time.sleep(0.05)
    tc.Shutdown()
except Exception:
    say('ERROR', traceback.format_exc())
log.close()
os._exit(0)
