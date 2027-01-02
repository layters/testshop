"""Finish macdeployqt's work in the build directory, before signing."""
import shutil
import subprocess
from pathlib import Path

app = Path("neroshop.app").resolve(strict=True)
macos = app / "Contents/MacOS"
frameworks = app / "Contents/Frameworks"
brew = Path(subprocess.check_output(["brew", "--prefix"], text=True).strip())
system = ("/usr/lib/", "/System/")


def binaries():
    for path in app.rglob("*"):
        if path.is_file() and not path.is_symlink():
            with path.open("rb") as f:
                if f.read(4) in (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
                    yield path


def commands(path):
    deps, rpaths = set(), set()
    cmd = ""
    for line in subprocess.check_output(["otool", "-arch", "arm64", "-l", path], text=True).splitlines():
        line = line.strip()
        if line.startswith("cmd "):
            cmd = line[4:]
        elif line.startswith("name ") and cmd in ("LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB"):
            deps.add(line[5:].rsplit(" (offset", 1)[0])
        elif line.startswith("path ") and cmd == "LC_RPATH":
            rpaths.add(line[5:].rsplit(" (offset", 1)[0])
    return deps, rpaths


def bundled(path, dep, rpaths):
    # Tor has its own executable directory and does not inherit the GUI's rpaths.
    exe = macos / "tor" if path.parent == macos / "tor" else macos
    if exe == macos:
        rpaths = rpaths | {"@executable_path/../Frameworks"}
    candidates = [r + dep[6:] for r in rpaths] if dep.startswith("@rpath/") else [dep]
    for name in candidates:
        full = Path(name.replace("@loader_path", str(path.parent)).replace("@executable_path", str(exe))).resolve()
        if app in full.parents and full.is_file():
            return True
    return False


def edit(path, *args):
    subprocess.check_call(["install_name_tool", *args, path])


# Homebrew libraries can have further dependencies that macdeployqt never saw.
pending = list(binaries())
while pending:
    path = pending.pop()
    deps, rpaths = commands(path)
    for rpath in list(rpaths):
        if not rpath.startswith(("@", "/usr/lib")):
            edit(path, "-delete_rpath", rpath)
            rpaths.remove(rpath)
    if path in (macos / "neroshop", macos / "neroshopd") and "@executable_path/../Frameworks" not in rpaths:
        edit(path, "-add_rpath", "@executable_path/../Frameworks")
    for dep in sorted(deps):
        if dep.startswith(system) or bundled(path, dep, rpaths):
            continue
        name = Path(dep).name
        target = frameworks / name
        if not target.exists() and (brew / "lib" / name).is_file():
            print("Adding", name)
            shutil.copy(brew / "lib" / name, target)
            target.chmod(0o755)
            edit(target, "-id", "@rpath/" + name)
            pending.append(target)
        if target.is_file() and dep.startswith("/"):
            edit(path, "-change", dep, "@rpath/" + name)

for path in binaries():
    deps, rpaths = commands(path)
    for dep in deps:
        if not dep.startswith(system) and not bundled(path, dep, rpaths):
            raise SystemExit(f"Missing dependency: {path.relative_to(app)} -> {dep}")
