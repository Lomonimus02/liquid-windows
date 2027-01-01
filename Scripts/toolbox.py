"""Fetches everything quickbuild.py needs into the "toolbox" folder: about 215 MB to download, 800 MB unpacked.

    python Scripts/toolbox.py

Official packages only: Microsoft's from nuget.org (checked against known fingerprints), KNSoft's from GitHub
at a fixed commit, the Python ones from PyPI at the versions in requirements.txt. Nothing is installed.
"""
import hashlib, os, re, shutil, subprocess, sys, urllib.request, zipfile
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BOX = os.environ.get("LIQUID_TOOLBOX", os.path.join(ROOT, "toolbox"))
SDK = "10.0.28000.0"
NUGET = [
    ("microsoft.windows.sdk.cpp", "10.0.28000.3231", "bd4d044d4ebde9841fcb89572f803ecf617f13740c433a87a5c1bab6e275fece"),
    ("microsoft.windows.sdk.cpp.x64", "10.0.28000.3231", "283f33573d4a2208247400dec0a62b287d7f35777b4cd039ac09500ffc12b020"),
    ("microsoft.windows.implementationlibrary", "1.0.260126.7", "7d67bc71dd0edc342db44ea0334ac9b6a1776514f81694b0b5b3c7ac9d608e42"),
]
GITHUB = [
    ("ndk", "KNSoft.NDK", "28323bec24116c3aadbebc1c8424acb29c4de559"),
    ("slimdetours", "KNSoft.SlimDetours", "0255fac24b12781e0f0c35e0ae71bd7fc45411ee"),
]
UNPACK = [
    ("microsoft.windows.sdk.cpp", f"c/Include/{SDK}/", "sdk/include/", lambda n: not n.lower().endswith((".idl", ".acf"))),
    ("microsoft.windows.sdk.cpp", f"c/bin/{SDK}/x64/", "sdk/bin/", lambda n: re.search(r"(^|/)(rc|rcdll|fxc|mt|midlrtmd|d3dcompiler_47)\.(exe|dll)$", n, re.I)),
    ("microsoft.windows.sdk.cpp.x64", "c/um/x64/", "sdk/lib/um/", lambda n: True),
    ("microsoft.windows.sdk.cpp.x64", "c/ucrt/x64/", "sdk/lib/ucrt/", lambda n: n.lower().split("/")[-1] in ("libucrt.lib", "ucrt.lib")),
    ("microsoft.windows.implementationlibrary", "include/", "include/", lambda n: True),
    *((name, f"{repo}-{commit}/", f"src/{name}/", lambda n: True) for name, repo, commit in GITHUB),
]


def fetch(item):
    name, url, fingerprint = item
    path = os.path.join(BOX, "dl", name + ".zip")
    if not os.path.exists(path):
        with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "toolbox"})) as source, open(path + ".part", "wb") as target:
            shutil.copyfileobj(source, target, 1 << 20)
        os.replace(path + ".part", path)
    if fingerprint:
        with open(path, "rb") as file:
            if hashlib.file_digest(file, "sha256").hexdigest() != fingerprint:
                os.remove(path)
                sys.exit(f"{name}: this is not the expected file. Please try again.")


def unpack(rule):
    name, prefix, folder, wanted = rule
    top, count = os.path.abspath(BOX), 0
    with zipfile.ZipFile(os.path.join(BOX, "dl", name + ".zip")) as archive:
        for entry in archive.infolist():
            if entry.is_dir() or not entry.filename.startswith(prefix) or not wanted(entry.filename[len(prefix):]):
                continue
            path = os.path.abspath(os.path.join(top, folder, entry.filename[len(prefix):]))
            if not path.startswith(top + os.sep):
                sys.exit(f"{name}: unexpected path {entry.filename}")
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as file:
                file.write(archive.read(entry))
            count += 1
    return f"{folder}: {count} files"


def arrange_headers():
    """Puts KNSoft's headers where their own packages would put them."""
    include = os.path.join(BOX, "include")
    shutil.copytree(os.path.join(BOX, "src", "ndk", "Source", "Include"), include, dirs_exist_ok=True)
    console = os.path.join(include, "KNSoft", "NDK", "3rdParty", "terminal", "dep", "Console")
    for name, old, new in (("ConIoSrv.h", "<ntlpcapi.h>", "<KNSoft/NDK/Stub/ntlpcapi.h>"), ("conmsgl3.h", "<winconp.h>", "<KNSoft/NDK/3rdParty/terminal/dep/Console/winconp.h>")):
        with open(os.path.join(console, name), encoding="utf-8-sig") as file:
            text = file.read()
        with open(os.path.join(console, name), "w", encoding="utf-8") as file:
            file.write(text.replace("#include " + old, "#include " + new))
    source, target = os.path.join(BOX, "src", "slimdetours", "Source", "KNSoft.SlimDetours"), os.path.join(include, "KNSoft", "SlimDetours")
    os.makedirs(target, exist_ok=True)
    for name in os.listdir(source):
        if name.endswith((".h", ".inl")):
            shutil.copy(os.path.join(source, name), target)


if __name__ == "__main__":
    os.makedirs(os.path.join(BOX, "dl"), exist_ok=True)
    wanted = [(n, f"https://api.nuget.org/v3-flatcontainer/{n}/{v}/{n}.{v}.nupkg", h) for n, v, h in NUGET]
    wanted += [(n, f"https://github.com/KNSoft/{r}/archive/{c}.zip", None) for n, r, c in GITHUB]
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(fetch, wanted))
        for line in pool.map(unpack, UNPACK):
            print(line)
    arrange_headers()
    subprocess.run([sys.executable, "-m", "pip", "install", "--quiet", "--disable-pip-version-check", "--upgrade", "--target", os.path.join(BOX, "py"), "-r", os.path.join(ROOT, "requirements.txt")], check=True)
    print("Ready. Next: python Scripts/quickbuild.py")
