# Runs inside qrenderdoc (--python). Reads rd_job.json next to this file:
#   {"mode": "thumb", "captures": [...], "out": dir}
#   {"mode": "pixel", "capture": path, "x": X, "y": Y, "out": file}
# and writes its results, then closes RenderDoc.
import json, os, sys, traceback
import renderdoc as rd

HERE = os.path.dirname(os.path.abspath(__file__))
job = json.load(open(os.path.join(HERE, 'rd_job.json')))
log_path = os.path.join(HERE, 'rd_job.log')
log = open(log_path, 'w')


def say(*a):
    log.write(' '.join(str(x) for x in a) + '\n')
    log.flush()


def open_capture(path):
    cap = rd.OpenCaptureFile()
    result = cap.OpenFile(path, '', None)
    if result != rd.ResultCode.Succeeded:
        raise RuntimeError('open failed: ' + str(result))
    if not cap.LocalReplaySupport():
        raise RuntimeError('no local replay')
    result, controller = cap.OpenCapture(rd.ReplayOptions(), None)
    if result != rd.ResultCode.Succeeded:
        raise RuntimeError('replay failed: ' + str(result))
    return cap, controller


def actions_flat(controller):
    out = []

    def walk(lst):
        for a in lst:
            out.append(a)
            walk(a.children)
    walk(controller.GetRootActions())
    return out


def last_present_texture(controller):
    acts = actions_flat(controller)
    for a in reversed(acts):
        if a.flags & rd.ActionFlags.Present:
            return a, a.copyDestination
    return acts[-1], None


try:
    if job['mode'] == 'thumb':
        for path in job['captures']:
            cap, ctl = open_capture(path)
            act, tex = last_present_texture(ctl)
            ctl.SetFrameEvent(act.eventId, True)
            if tex == rd.ResourceId.Null():
                tex = ctl.GetPipelineState().GetOutputTargets()[0].resource
            s = rd.TextureSave()
            s.resourceId = tex
            s.destType = rd.FileType.PNG
            out = os.path.join(job['out'], os.path.splitext(os.path.basename(path))[0] + '.png')
            ctl.SaveTexture(s, out)
            say('thumb', path, '->', out, 'actions', len(actions_flat(ctl)))
            ctl.Shutdown()
            cap.Shutdown()
    elif job['mode'] == 'count':
        for path in job['captures']:
            cap, ctl = open_capture(path)
            acts = actions_flat(ctl)
            draws = sum(1 for a in acts if a.flags & rd.ActionFlags.Drawcall)
            say('count', path, 'actions', len(acts), 'draws', draws)
            if draws > 50:
                act, tex = last_present_texture(ctl)
                ctl.SetFrameEvent(act.eventId, True)
                s = rd.TextureSave(); s.resourceId = tex; s.destType = rd.FileType.JPG
                ctl.SaveTexture(s, os.path.splitext(path)[0] + '.jpg')
            ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'textures':
        for path in job['captures']:
            cap, ctl = open_capture(path)
            acts = actions_flat(ctl)
            ctl.SetFrameEvent(acts[-1].eventId, True)
            tag = os.path.splitext(os.path.basename(path))[0]
            n = 0
            for tx in ctl.GetTextures():
                fmt = tx.format.Name()
                say('tex', tag, tx.resourceId, tx.width, tx.height, tx.arraysize, tx.mips, fmt)
                if tx.width == job['w'] and tx.height == job['h'] and tx.arraysize == 1:
                    s = rd.TextureSave(); s.resourceId = tx.resourceId; s.destType = rd.FileType.PNG
                    s.mip = 0
                    out = os.path.join(job['out'], '%s_%s_%s.png' % (tag, str(int(tx.resourceId)), fmt.replace(' ', '')))
                    ctl.SaveTexture(s, out); n += 1
            say('saved', n, 'textures from', tag)
            ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'save':
        cap, ctl = open_capture(job['capture'])
        acts = actions_flat(ctl)
        ev = job.get('event')
        if not ev:
            # after the largest run of draws into the target (before the buffer is reused)
            evs = [a.eventId for a in acts if (a.flags & rd.ActionFlags.Drawcall) and any(str(o) == job['target'] for o in a.outputs)]
            runs, cur = [], [evs[0]]
            for e in evs[1:]:
                if e - cur[-1] > 40: runs.append(cur); cur = [e]
                else: cur.append(e)
            runs.append(cur)
            best = max(runs, key=len)
            ev = best[-1]
            say('draw runs into target:', [(r[0], r[-1], len(r)) for r in runs])
        ctl.SetFrameEvent(ev, True)
        tid = [t.resourceId for t in ctl.GetTextures() if str(t.resourceId) == job['target']][0]
        s = rd.TextureSave(); s.resourceId = tid; s.destType = rd.FileType.PNG
        s.comp.blackPoint = 0.0; s.comp.whitePoint = job.get('white', 1.0)
        ctl.SaveTexture(s, job['out'])
        say('saved', job['target'], 'at event', ev, '->', job['out'])
        ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'debug':
        cap, ctl = open_capture(job['capture'])
        tid = [t.resourceId for t in ctl.GetTextures() if str(t.resourceId) == job['target']][0]
        ti = [t for t in ctl.GetTextures() if t.resourceId == tid][0]
        results = []
        for (x, y) in job['pixels']:
            hist = ctl.PixelHistory(tid, x, y, rd.Subresource(0, 0, 0), ti.format.compType)
            evs = [m.eventId for m in hist if m.Passed() and m.eventId <= job['maxEvent']]
            say('pixel', x, y, 'history events', evs[-6:])
            if not evs:
                results.append({'x': x, 'y': y, 'error': 'no draw'}); continue
            ev = evs[-1]
            ctl.SetFrameEvent(ev, True)
            ps = ctl.GetPipelineState().GetShaderReflection(rd.ShaderStage.Pixel)
            if job.get('disasm') and not results:
                pipe = ctl.GetPipelineState().GetGraphicsPipelineObject()
                tgts = ctl.GetDisassemblyTargets(True)
                open(job['disasm'], 'w').write(ctl.DisassembleShader(pipe, ps, tgts[0]))
                say('disassembly target', tgts[0])
            inputs = rd.DebugPixelInputs()
            trace = ctl.DebugPixel(x, y, inputs)
            if trace is None or trace.debugger is None:
                results.append({'x': x, 'y': y, 'event': ev, 'error': 'no trace'}); continue
            steps = []
            while True:
                states = ctl.ContinueDebug(trace.debugger)
                if not states: break
                for st in states:
                    ch = []
                    for c in st.changes:
                        v = c.after
                        if v.name and v.rows * v.columns <= 4:
                            ch.append([v.name, [round(v.value.f32v[i], 5) for i in range(v.rows * v.columns)]])
                    steps.append([st.stepIndex, st.nextInstruction, ch])
            ctl.FreeTrace(trace)
            results.append({'x': x, 'y': y, 'event': ev, 'steps': steps,
                            'source': [f.contents for f in trace.debugger.__class__.__dict__.get('files', [])] if False else None})
            say('pixel', x, y, 'event', ev, 'steps', len(steps))
        json.dump(results, open(job['out'], 'w'), default=str)
        ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'bindings':
        cap, ctl = open_capture(job['capture'])
        ctl.SetFrameEvent(job['event'], True)
        pipe = ctl.GetPipelineState()
        texinfo = {t.resourceId: t for t in ctl.GetTextures()}
        for stage in (rd.ShaderStage.Vertex, rd.ShaderStage.Pixel):
            for used in pipe.GetReadOnlyResources(stage, True):
                d = used.descriptor
                rid = d.resource
                ti = texinfo.get(rid)
                say(str(stage), 'access', used.access.index, used.access.arrayElement, 'res', rid,
                    (ti.width, ti.height, ti.depth, ti.arraysize, ti.mips, ti.format.Name()) if ti else '')
        ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'stats':
        for path in job['captures']:
            cap, ctl = open_capture(path)
            acts = actions_flat(ctl)
            tag = os.path.splitext(os.path.basename(path))[0]
            # each texture of that size, at the event of its last use as a shader input or at the end
            for tx in ctl.GetTextures():
                if tx.width != job['w'] or tx.height != job['h']:
                    continue
                for ev in job.get('events', {}).get(tag, [acts[-1].eventId]):
                    ctl.SetFrameEvent(ev, True)
                    mn, mx = ctl.GetMinMax(tx.resourceId, rd.Subresource(0, 0, 0), rd.CompType.Typeless)
                    hist = ctl.GetHistogram(tx.resourceId, rd.Subresource(0, 0, 0), rd.CompType.Typeless, 0.0, 1.0, (True, False, False, False))
                    say('stats', tag, tx.resourceId, tx.format.Name(), 'event', ev, 'min', round(mn.floatValue[0], 5), 'max', round(mx.floatValue[0], 5),
                        'hist16', [sum(hist[i * 16:(i + 1) * 16]) for i in range(16)])
            ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'passes':
        cap, ctl = open_capture(job['capture'])
        acts = actions_flat(ctl)
        sf = ctl.GetStructuredFile()
        prev = None
        n = 0
        for a in acts:
            if not (a.flags & (rd.ActionFlags.Drawcall | rd.ActionFlags.Clear | rd.ActionFlags.Copy | rd.ActionFlags.Resolve)):
                continue
            ctl.SetFrameEvent(a.eventId, False)
            pipe = ctl.GetPipelineState()
            dt = pipe.GetDepthTarget().resource
            outs = [str(o.resource) for o in pipe.GetOutputTargets() if o.resource != rd.ResourceId.Null()]
            key = (str(dt), tuple(outs))
            if key != prev or (a.flags & rd.ActionFlags.Clear) or (a.flags & rd.ActionFlags.Copy):
                vp = pipe.GetViewport(0); sc = pipe.GetScissor(0)
                say(a.eventId, a.GetName(sf)[:60], 'depth', dt, 'colour', outs, 'idx', a.numIndices,
                    'vp', (round(vp.x), round(vp.y), round(vp.width), round(vp.height)), 'sc', (sc.x, sc.y, sc.width, sc.height))
                prev = key; n += 1
                if n > job.get('limit', 80): break
        ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'postvs':
        cap, ctl = open_capture(job['capture'])
        ctl.SetFrameEvent(job['event'], True)
        pipe = ctl.GetPipelineState()
        vp = pipe.GetViewport(0)
        say('viewport', vp.x, vp.y, vp.width, vp.height, 'depth target', pipe.GetDepthTarget().resource)
        mesh = ctl.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
        import struct
        data = ctl.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, mesh.numIndices * mesh.vertexByteStride)
        for i in range(mesh.numIndices):
            x, y, z, w = struct.unpack_from('4f', data, i * mesh.vertexByteStride)
            sx = (x / w * 0.5 + 0.5) * vp.width; sy = (0.5 - y / w * 0.5) * vp.height
            say('vertex', i, 'clip', round(x, 3), round(y, 3), round(z, 4), round(w, 3), '-> pixel', round(sx), round(sy))
        ds = pipe.GetDepthState() if hasattr(pipe, 'GetDepthState') else None
        ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'rects':
        import struct
        cap, ctl = open_capture(job['capture'])
        for a in actions_flat(ctl):
            if not (job['from'] <= a.eventId <= job['to']) or not (a.flags & rd.ActionFlags.Drawcall):
                continue
            ctl.SetFrameEvent(a.eventId, True)
            pipe = ctl.GetPipelineState(); vp = pipe.GetViewport(0)
            mesh = ctl.GetPostVSData(0, 0, rd.MeshDataStage.VSOut)
            pts = []
            if mesh.numIndices and mesh.numIndices <= 12:
                data = ctl.GetBufferData(mesh.vertexResourceId, mesh.vertexByteOffset, mesh.numIndices * mesh.vertexByteStride)
                for i in range(mesh.numIndices):
                    x, y, z, w = struct.unpack_from('4f', data, i * mesh.vertexByteStride)
                    pts.append((round((x / w * 0.5 + 0.5) * vp.width), round((0.5 - y / w * 0.5) * vp.height)))
            xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
            sc = pipe.GetScissor(0)
            try:
                d3d = ctl.GetD3D12PipelineState()
                ds = d3d.outputMerger.depthStencilState
                say('   scissor', (sc.x, sc.y, sc.width, sc.height), 'depthfunc', ds.depthFunction, 'write', ds.depthWrites, 'test', ds.depthEnable,
                    'z', [round(struct.unpack_from('4f', data, i * mesh.vertexByteStride)[2], 4) for i in range(mesh.numIndices)] if pts else '')
            except Exception as e:
                say('   scissor', (sc.x, sc.y, sc.width, sc.height), 'err', e)
            say(a.eventId, 'idx', a.numIndices, 'depth', pipe.GetDepthTarget().resource,
                'extent', (min(xs), min(ys), max(xs), max(ys)) if pts else '-', 'points', pts if pts else '')
        ctl.Shutdown(); cap.Shutdown()
    elif job['mode'] == 'pixel':
        cap, ctl = open_capture(job['capture'])
        act, tex = last_present_texture(ctl)
        ctl.SetFrameEvent(act.eventId, True)
        say('present event', act.eventId, 'texture', tex)
        res = {'present': act.eventId}
        # every colour target written in the frame: find the one that holds the 3D scene at full size,
        # then its history at the pixel
        acts = actions_flat(ctl)
        targets = {}
        for a in acts:
            if a.flags & rd.ActionFlags.Drawcall:
                for o in a.outputs:
                    if o != rd.ResourceId.Null():
                        targets[o] = targets.get(o, 0) + 1
        texinfo = {t.resourceId: t for t in ctl.GetTextures()}
        res['targets'] = [(str(t), n, texinfo[t].width, texinfo[t].height, str(texinfo[t].format.Name()))
                          for t, n in sorted(targets.items(), key=lambda kv: -kv[1])[:12] if t in texinfo]
        say('targets', res['targets'])
        tgt = job.get('target')
        if tgt:
            tid = [t for t in targets if str(t) == tgt][0]
            ti = texinfo[tid]
            x, y = job['x'], job['y']
            hist = ctl.PixelHistory(tid, x, y, rd.Subresource(0, 0, 0), ti.format.compType)
            rows = []
            for m in hist:
                ev = m.eventId
                a = ctl.GetAction(ev)
                rows.append({'event': ev, 'name': a.GetName(ctl.GetStructuredFile()) if a else '',
                             'pre': list(m.preMod.col.floatValue), 'shader': list(m.shaderOut.col.floatValue),
                             'post': list(m.postMod.col.floatValue), 'passed': m.Passed()})
            res['history'] = rows
            say('history rows', len(rows))
        json.dump(res, open(job['out'], 'w'), indent=1, default=str)
        ctl.Shutdown()
        cap.Shutdown()
    say('DONE')
except Exception:
    say('ERROR', traceback.format_exc())
log.close()
os._exit(0)
