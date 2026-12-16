"""Runs inside TouchDesigner (see make_probe.py). Opened as ClapProbe.toe it checks the cook thread, plays a note and
saves ClapProbeSaved.toe; opened as that, it checks the state came back and reloads. Writes a .json and a .wav, then quits."""
import ctypes
import json
import os
import struct
import time
import traceback
import wave

import numpy as np

FOLDER = project.folder
SECOND = project.name.startswith("ClapProbeSaved")
NAME = "second" if SECOND else "first"
CLAP = FOLDER + "/Swarm.clap"
home = op("/project1")
result = {"build": app.build, "project": project.name, "steps": []}
heard = []
info = None


def note(step, **values):
    result["steps"].append({"step": step, "t": round(time.perf_counter() - began, 3), **values})
    with open(f"{FOLDER}/{NAME}.json", "w") as f:
        json.dump(result, f, indent=1)


def facts():
    info.cook(force=True)
    return {ch.name: ch.eval() for ch in info.chans()}


def release():
    return round(next(p["value"] for p in host.params() if p["name"] == "Release"), 3)


CALLBACKS = """def onNoteEnd(op, noteId, key, channel, seconds):
	op.parent().fetch('ends').append((noteId, key, channel, seconds, absTime.frame))
"""


def voice_steps():
    """A hundred notes, each steered by itself every frame: what a hundred particles would ask for."""
    ends = home.fetch("ends")
    ends.clear()
    ids = [host.noteOn(60, velocity=0.12) for _ in range(100)]
    cost = []
    for frame_ in range(120):
        t = time.perf_counter()
        for i, n in enumerate(ids):
            angle = frame_ * 0.04 + i * 0.0628
            host.paramMod("Pitch", 18 * np.sin(angle * 2), noteId=n)
            host.paramMod("Pan", 0.95 * np.cos(angle), noteId=n)
            host.paramMod("Brightness", 0.4 * np.sin(angle * 3), noteId=n)
        cost.append((time.perf_counter() - t) * 1000)
        yield
        if frame_ == 60 and window():
            picture(window()["handle"], f"{FOLDER}/window-swarm.bmp")
    knobs = [p["value"] for p in host.params()][:3]
    held = len([e for e in ends if e[0] in ids])
    ends[:] = [e for e in ends if e[0] in ids]  # the note before these may have faded only now
    for n in ids:
        host.noteOff(n)
    off = absTime.frame
    for _ in range(90):
        yield
    note("a hundred voices", ended_while_held=held, ended=sorted(e[0] for e in ends) == ids,
         frames_to_end=[min(e[4] for e in ends) - off, max(e[4] for e in ends) - off] if ends else None,
         example=ends[:1], knobs=knobs, python_ms=round(sum(cost) / len(cost), 2), sounding=facts()["notes_sounding"])

    refused = []
    for call in (lambda: host.paramMod("Attack", 1.0), lambda: host.paramMod("Nothing", 1.0), lambda: host.paramMod("Pan", 1.0, noteId=-4),
                 lambda: host.paramMod("Pan", 1.0, noteId="x")):
        try:
            call()
            refused.append("no error")
        except Exception as e:
            refused.append(f"{type(e).__name__}: {e}")
    note("refused", errors=refused, ended_note=host.paramMod("Pan", 1.0, noteId=ids[0]))


user = ctypes.windll.user32
for name in ("FindWindowExW", "GetWindow"):
    getattr(user, name).restype = ctypes.c_void_p


def window():
    """The plugin's window as Windows has it: its title, whose it is, and whether the plugin fills it."""
    handle, process = None, ctypes.c_ulong()

    while True:  # other projects may have such windows open: only this one's counts
        handle = user.FindWindowExW(None, ctypes.c_void_p(handle), "ClapCHOPPluginWindow", None)

        if not handle:
            return None

        user.GetWindowThreadProcessId(ctypes.c_void_p(handle), ctypes.byref(process))

        if process.value == os.getpid():
            break

    def text(h):
        out = ctypes.create_unicode_buffer(300)
        user.GetWindowTextW(ctypes.c_void_p(h), out, 300)
        return out.value

    def size(h):
        r = (ctypes.c_long * 4)()
        user.GetClientRect(ctypes.c_void_p(h), r)
        return [r[2], r[3]]

    child = user.GetWindow(ctypes.c_void_p(handle), 5)
    return {"title": text(handle), "owner": text(user.GetWindow(ctypes.c_void_p(handle), 4)), "size": size(handle),
            "plugin": size(child), "handle": handle, "visible": bool(user.IsWindowVisible(ctypes.c_void_p(handle)))}


def picture(handle, file):
    gdi = ctypes.windll.gdi32
    for f in (user.GetDC, gdi.CreateCompatibleDC, gdi.CreateDIBSection, gdi.SelectObject):
        f.restype = ctypes.c_void_p
    ptr = ctypes.c_void_p
    w, h = window()["size"]
    screen = user.GetDC(None)
    dc = gdi.CreateCompatibleDC(ptr(screen))
    head = struct.pack("<IiiHHIIiiII", 40, w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
    bits = ptr()
    bitmap = gdi.CreateDIBSection(ptr(dc), head, 0, ctypes.byref(bits), None, 0)
    gdi.SelectObject(ptr(dc), ptr(bitmap))
    user.PrintWindow(ptr(handle), ptr(dc), 3)
    data = ctypes.string_at(bits, w * h * 4)
    with open(file, "wb") as f:
        f.write(struct.pack("<2sIHHI", b"BM", 54 + len(data), 0, 0, 54) + head + data)
    gdi.DeleteDC(ptr(dc))
    gdi.DeleteObject(ptr(bitmap))
    user.ReleaseDC(None, ptr(screen))


def window_steps():
    def wait(frames, times=None):
        last = time.perf_counter()
        for _ in range(frames):
            yield
            now = time.perf_counter()
            if times is not None:
                times.append((now - last) * 1000)
            last = now

    shut, shown = [], []
    yield from wait(120, shut)
    host.par.Displaygui.pulse()
    yield from wait(60)
    w = window()
    note("window opened", warnings=host.warnings(), window=w, open=facts()["window_open"])

    if w is None:
        return

    picture(w["handle"], f"{FOLDER}/window.bmp")
    first = len(heard)
    held = host.noteOn(60, velocity=0.8)
    yield from wait(120, shown)
    host.noteOff(held)
    picture(w["handle"], f"{FOLDER}/window-playing.bmp")
    yield from voice_steps()
    note("played with the window open", peak=float(max(np.abs(s).max() for s in heard[first:])),
         frame_ms_shut=[round(sum(shut) / len(shut), 2), round(max(shut), 2)],
         frame_ms_open=[round(sum(shown) / len(shown), 2), round(max(shown), 2)])

    host.par.Reload.pulse()
    yield from wait(60)
    again = window()
    note("reloaded with the window open", new=again is not None and again["handle"] != w["handle"], window=again)

    user.PostMessageW(ctypes.c_void_p(again["handle"]), 0x0010, 0, 0)  # its close button
    yield from wait(30)
    note("closed", window=window(), open=facts()["window_open"])

    extra = home.create("ClaphostCHOP", "extra")
    extra.par.File = CLAP
    extra.cook(force=True)
    extra.par.Displaygui.pulse()
    yield from wait(5)
    extra.cook(force=True)
    yield from wait(30)
    opened = window() is not None
    extra.destroy()
    yield from wait(30)
    note("operator deleted with its window open", opened=opened, window=window())


def steps():
    """Each yield is one frame, in which the CHOP cooks and is recorded."""
    global host, info
    host = op("/project1/clap")

    if host is None:
        host = home.create("ClaphostCHOP", "clap")
        host.par.File = CLAP

    info = op("/project1/info") or home.create(infoCHOP, "info")
    info.par.op = host
    home.store("ends", [])
    calls = op("/project1/calls") or home.create(textDAT, "calls")
    calls.text = CALLBACKS
    host.par.callbacks = calls

    for _ in range(30):
        yield

    note("loaded", errors=host.errors(), facts=facts())

    if not facts()["loaded"]:
        return

    if SECOND:
        note("state", release=release())  # the default while TouchDesigner hands loadData() nothing
        taken = host.loadState(home.fetch("clap_state"))
        note("from storage", taken=taken, release=release())
        host.par.Reload.pulse()
        for _ in range(10):
            yield
        note("reloaded", release=release(), errors=host.errors(), facts=facts())
    else:
        host.setParam("Release", 0.25)
        yield
        yield
        note("set", release=release())

    first, start = len(heard), time.perf_counter()
    low = host.noteOn(60, velocity=0.8)
    for _ in range(90):
        yield
    host.noteOff(low)
    high = host.noteOn(60, velocity=0.8)
    host.noteExpression(high, "tuning", 7.0)
    for _ in range(90):
        yield
    host.noteOff(high)
    for _ in range(60):
        yield
    slices = [s.shape[1] for s in heard[first:]]
    note("played", seconds=time.perf_counter() - start, samples=sum(slices), slices=[min(slices), max(slices)],
         peak=float(max(np.abs(s).max() for s in heard[first:])), facts=facts())

    if SECOND:
        for _ in range(600):  # does the window handle come at all?
            yield
        note("later", facts=facts())
    else:
        yield from window_steps()
        home.store("clap_state", host.saveState())
        project.save(f"{FOLDER}/ClapProbeSaved.toe")
        note("saved")


def frame(script):
    try:
        next(script)
        if host.numChans:
            heard.append(host.numpyArray().copy())  # asking for it makes it cook
        run(frame, script, delayFrames=1, delayRef=op("/"))
        return
    except StopIteration:
        note("finished")
    except Exception:
        note("failed", error=traceback.format_exc())

    if heard:
        audio = np.concatenate([s[:2] for s in heard if s.shape[0] >= 2], axis=1)
        with wave.open(f"{FOLDER}/{NAME}.wav", "wb") as w:
            w.setnchannels(2)
            w.setsampwidth(2)
            w.setframerate(48000)
            w.writeframes((np.clip(audio.T, -1, 1) * 32767).astype("<i2").tobytes())

    run("project.quit(force=True)", delayFrames=10, delayRef=op("/"))


began = time.perf_counter()
host = None
note("started")
frame(steps())
