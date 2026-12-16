"""Make build/probe/ClapProbe.toe: an empty project that runs test/probe.py when it opens, with ClapCHOP.dll in
the Plugins folder beside it (TouchDesigner looks there too, so no other project sees the operator), and Swarm.clap.

usage: python test/make_probe.py [TouchDesigner folder]     (after building Release)
"""
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
BUILD = HERE.parent / "build"
TD = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else "C:/Program Files/Derivative/TouchDesigner.2025.33070")

BOOT = """def onStart():
	run("exec(compile(open(project.folder + '/probe.py', encoding='utf-8').read(), 'probe.py', 'exec'), {**globals(), '__name__': 'probe'})", delayFrames=60)
	return
"""


def dat_text(text: str) -> bytes:
    """A text DAT's content as toeexpand writes it: a version line, five numbers, a type byte, the length."""
    data = text.encode("utf-8")
    return b"2\n" + struct.pack("<5i", 42, 1, 1, 1, 1) + b"\x02" + struct.pack(">i", len(data)) + data


def main() -> None:
    work = pathlib.Path(tempfile.mkdtemp(prefix="clapprobe_"))
    toe = work / "ClapProbe.toe"
    shutil.copy2(TD / "Samples/Setup/Base/NewProject.toe", toe)
    subprocess.run([str(TD / "bin/toeexpand.exe"), toe.name], cwd=work, capture_output=True)  # exits 1 even when it works
    root = work / "ClapProbe.toe.dir"
    (root / "project1").mkdir()
    (root / "project1/boot.n").write_bytes(b"DAT:execute\ntile 0 0 130 90\nflags =  parlanguage 0\nend\n")
    (root / "project1/boot.parm").write_bytes(b"?\nstart 0 on\n?\n")
    (root / "project1/boot.text").write_bytes(dat_text(BOOT))
    toc = work / "ClapProbe.toe.toc"
    toc.write_text(toc.read_text().replace("project1.panel\n", "project1.panel\nproject1/boot.n\nproject1/boot.parm\nproject1/boot.text\n"), newline="\n")
    toe.unlink()
    subprocess.run([str(TD / "bin/toecollapse.exe"), root.name], cwd=work, capture_output=True)

    if not toe.exists():
        sys.exit("toecollapse made nothing in " + str(work))

    out = BUILD / "probe"
    shutil.rmtree(out, ignore_errors=True)
    (out / "Plugins").mkdir(parents=True)
    shutil.copy2(toe, out)
    shutil.copy2(HERE / "probe.py", out)
    shutil.copy2(BUILD / "Release/ClapCHOP.dll", out / "Plugins")
    shutil.copy2(BUILD / "Release/Swarm.clap", out)
    shutil.rmtree(work)
    print(out / "ClapProbe.toe")


main()
