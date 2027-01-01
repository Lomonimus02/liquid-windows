"""Small direct build of the two files the app needs (OpenGlass.dll and OpenGlassHost.exe).

It needs the C++ compiler from the Visual Studio Build Tools, plus a "toolbox" folder with the
Windows SDK, WIL, KNSoft.NDK and KNSoft.SlimDetours (see Scripts/toolbox.py). It installs nothing,
starts nothing, and only rebuilds what has changed.
"""
import ctypes, glob, json, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BOX = os.environ.get("LIQUID_TOOLBOX", os.path.join(ROOT, "toolbox"))
OUT = os.path.join(BOX, "out")
GEN = os.path.join(OUT, "gen")


def jobs():
    """As many compilers as the free memory can carry; each one may want about 1 GB."""
    class Memory(ctypes.Structure):
        _fields_ = [("size", ctypes.c_ulong), ("load", ctypes.c_ulong)] + [(n, ctypes.c_ulonglong) for n in ("total", "free", "total_page", "free_page", "a", "b", "c")]
    m = Memory(size=ctypes.sizeof(Memory))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m))
    return max(1, min(8, (os.cpu_count() or 4) // 2, int(min(m.free_page, m.free) / 2**30 / 1.1)))


JOBS = jobs()


def newest_msvc():
    pats = [r"C:\Program Files*\Microsoft Visual Studio\*\*\VC\Tools\MSVC\*"]
    found = [d for p in pats for d in glob.glob(p) if os.path.exists(d + r"\bin\Hostx64\x64\cl.exe")]
    if not found:
        sys.exit("No C++ compiler found.")
    return max(found, key=lambda d: [int(x) for x in os.path.basename(d).split(".")])


VC = newest_msvc()
BIN = VC + r"\bin\Hostx64\x64"
SDK = os.path.join(BOX, "sdk")
ENV = dict(os.environ)
ENV["INCLUDE"] = ";".join([VC + r"\include"] + [os.path.join(SDK, "include", d) for d in ("ucrt", "shared", "um", "winrt", "cppwinrt")])
ENV["LIB"] = ";".join([VC + r"\lib\x64"] + [os.path.join(SDK, "lib", d) for d in ("ucrt", "um")])
ENV["PATH"] = BIN + ";" + os.path.join(SDK, "bin") + ";" + ENV["PATH"]
ENV["VSLANG"] = "1033"
ENV["PYTHONPATH"] = os.path.join(BOX, "py")


def run(args, what, cwd=ROOT):
    p = subprocess.run(args, cwd=cwd, env=ENV, capture_output=True, text=True, encoding="oem", errors="replace")
    text = (p.stdout + p.stderr).strip()
    if p.returncode:
        raise SystemExit(f"FAILED: {what}\n{text[-6000:]}")
    notes = [l for l in text.splitlines() if "warning" in l]
    return notes


def stamp(path):
    return os.path.getmtime(path) if os.path.exists(path) else 0


def stale(out, deps):
    t = stamp(out)
    return not t or any(stamp(d) > t or not os.path.exists(d) for d in deps)


def seen(obj):
    """Every file the compiler read last time for this object."""
    j = obj + ".json"
    if not os.path.exists(j):
        return None
    d = json.load(open(j, encoding="utf-8"))["Data"]
    return [d["Source"]] + [i for i in d.get("Includes", []) if not i.lower().startswith((VC.lower(), SDK.lower()))]


def compile_one(job):
    src, obj, flags = job
    deps = seen(obj)
    sig = obj + ".flags"
    line = " ".join(flags)
    if deps and not stale(obj, deps) and os.path.exists(sig) and open(sig).read() == line:
        return []
    os.makedirs(os.path.dirname(obj), exist_ok=True)
    if os.path.exists(sig):
        os.remove(sig)  # a build that is cut off half-way leaves no trace of being finished
    notes = run([BIN + r"\cl.exe", "/nologo", "/c", *flags, "/sourceDependencies", obj + ".json", "/Fo" + obj, src], os.path.basename(src))
    open(sig, "w").write(line)
    return [os.path.basename(src) + ": " + n.strip() for n in notes]


def compile_all(jobs):
    notes = []
    with ThreadPoolExecutor(JOBS) as pool:
        for n in pool.map(compile_one, jobs):
            notes += n
    return notes


TRIM = "/d1trimfile:" + ROOT + "\\"  # source paths inside the files start at the project, not at somebody's home folder
COMMON = [TRIM, "/O2", "/Oi", "/Gy", "/GF", "/MT", "/EHsc", "/utf-8", "/Brepro", "/DNDEBUG", "/DUNICODE", "/D_UNICODE", "/Zc:wchar_t", "/Zc:inline"]


def hooking_library():
    src = os.path.join(BOX, "src", "slimdetours", "Source", "KNSoft.SlimDetours")
    objs, jobs = [], []
    for c in sorted(glob.glob(src + r"\*.c")):
        o = os.path.join(OUT, "detours", os.path.basename(c)[:-2] + ".obj")
        objs.append(o)
        jobs.append((c, o, COMMON + ["/std:clatest", "/W3", "/D_USE_KNSOFT_NDK", "/I" + os.path.join(BOX, "include")]))
    notes = compile_all(jobs)
    lib = os.path.join(BOX, "lib", "KNSoft.SlimDetours.lib")
    if stale(lib, objs):
        os.makedirs(os.path.dirname(lib), exist_ok=True)
        run([BIN + r"\lib.exe", "/nologo", "/OUT:" + lib, *objs], "hooking library")
    return notes


SHADERS = [("Blur.VS", "vs_5_0", "main"), ("Blur.PS_BlurH", "ps_5_0", "main"), ("Blur.PS_BlurV", "ps_5_0", "main"),
           ("Blur.PS_BlurV_Vista", "ps_5_0", "main"), ("Liquid.VS", "vs_5_0", "main"), ("Liquid.PS_Small", "ps_5_0", "main"),
           ("Liquid.PS_Blur", "ps_5_0", "main"), ("Liquid.PS_Glass", "ps_5_0", "main")]


def shaders(folder=os.path.join(ROOT, "OpenGlass")):
    fxc = os.path.join(SDK, "bin", "fxc.exe")
    inc = os.path.join(SDK, "include", "um")
    headers = glob.glob(folder + r"\*.hlsli")
    for name, profile, entry in SHADERS:
        src, cso = os.path.join(folder, name + ".hlsl"), os.path.join(folder, name + ".cso")
        if os.path.exists(src) and stale(cso, [src, *headers]):
            run([fxc, "/nologo", "/O3", "/T", profile, "/E", entry, "/DMINP_PREFIX=min16", "/I", inc, "/Fo", cso, src], name)
    name = "AeroColorizationEffect"
    src, cso = os.path.join(folder, name + ".hlsl"), os.path.join(folder, name + ".cso")
    if stale(cso, [src, *headers]):
        lib = os.path.join(OUT, name + ".fxlib")
        d2d = [fxc, "/nologo", "/O3", "/DMINP_PREFIX=min16", "/I", inc]
        run([*d2d, "/T", "lib_5_0", "/D", "D2D_FUNCTION", "/D", "D2D_ENTRY=" + name, "/Fl", lib, src], name)
        run([*d2d, "/E", name, "/T", "ps_5_0", "/D", "D2D_FULL_SHADER", "/D", "D2D_ENTRY=" + name, "/setprivate", lib, "/Fo", cso, src], name)


def projection():
    here = os.path.join(ROOT, "OpenGlass")
    inputs = glob.glob(here + r"\ProjectionSchemas\legacy\**\*.json", recursive=True) + glob.glob(here + r"\SymbolCatalogs\**\*.json", recursive=True)
    inputs += glob.glob(ROOT + r"\tools\*.py") + glob.glob(here + r"\Architecture\Legacy\*.?pp") + glob.glob(here + r"\*.?pp")
    done = os.path.join(GEN, "done")
    if stale(done, inputs):
        os.makedirs(GEN, exist_ok=True)
        run([sys.executable, "-m", "tools.projection_codegen", "--repo", ROOT, "--architecture", "legacy", "--platform", "x64", "--output", GEN], "projection headers")
        open(done, "w").close()


def version_header():
    text = open(ROOT + r"\Common\Version.props", encoding="utf-8-sig").read()
    v = re.search(r"<OpenGlassProductVersion[^>]*>([\d.]+)<", text).group(1)
    out = os.path.join(GEN, "OpenGlassVersion.h")
    new = f'#pragma once\n#define OPENGLASS_PRODUCT_VERSION {v.replace(".", ",")}\n#define OPENGLASS_PRODUCT_VERSION_STRING "{v}"\n#define OPENGLASS_DWM_ARCHITECTURE "Legacy"\n'
    if not os.path.exists(out) or open(out).read() != new:
        os.makedirs(GEN, exist_ok=True)
        open(out, "w").write(new)


def resources(src, res, *defs):
    version_header()
    deps = [src] + glob.glob(os.path.dirname(src) + r"\*.cso") + glob.glob(os.path.dirname(src) + r"\*.h") + glob.glob(os.path.dirname(src) + r"\*.png") + glob.glob(ROOT + r"\Common\*.h")
    if stale(res, deps):
        os.makedirs(os.path.dirname(res), exist_ok=True)
        run([os.path.join(SDK, "bin", "rc.exe"), "/nologo", "/n", *defs, "/I", GEN, "/I", os.path.join(ROOT, "Common"), "/fo", res, src], os.path.basename(src))
    return res


def glass_dll():
    here = os.path.join(ROOT, "OpenGlass")
    obj = os.path.join(OUT, "glass")
    text = open(here + r"\OpenGlass.Shared.vcxitems", encoding="utf-8-sig").read()
    srcs, plain = [], set()
    for tag, path, rest in re.findall(r'<(_ExternalClCompile|ClCompile) Include="([^"]+)"(.*?)</\1>', text):
        p = os.path.normpath(path.replace("$(MSBuildThisFileDirectory)", here + "\\"))
        srcs.append(p)
        if "NotUsing" in rest:
            plain.add(p)
    srcs += sorted(glob.glob(here + r"\Architecture\Legacy\*.cpp"))
    flags = COMMON + ["/std:c++latest", "/permissive-", "/W4", "/GR-", "/DOPENGLASS_EXPORTS", "/DOPENGLASS_DWM_LEGACY=1", "/D_WINDOWS", "/D_USRDLL",
                      "/DWIL_LOCK_EXCEPTION_MODE", "/DWIL_USE_STL=1", "/D_WINDLL",
                      *["/I" + d for d in (GEN, here + r"\Architecture\Legacy", here, ROOT + r"\Common", os.path.join(BOX, "include"))]]
    pch = os.path.join(obj, "pch.pch")
    os.makedirs(obj, exist_ok=True)
    first = here + r"\pch.cpp"
    notes = compile_one((first, obj + r"\pch.obj", flags + ["/Ycpch.h", "/Fp" + pch]))
    jobs = []
    for s in srcs:
        if s == first:
            continue
        o = os.path.join(obj, os.path.splitext(os.path.basename(s))[0] + ".obj")
        jobs.append((s, o, flags if s in plain else flags + ["/Yupch.h", "/Fp" + pch]))
    notes += compile_all(jobs)
    shim = os.path.join(obj, "GlassFrameDemodernizer.Shims.obj")
    asm = here + r"\Architecture\Legacy\GlassFrameDemodernizer.Shims.asm"
    if stale(shim, [asm]):
        run([BIN + r"\ml64.exe", "/nologo", "/c", "/Fo" + shim, asm], "shims")
    res = resources(here + r"\OpenGlass.rc", obj + r"\OpenGlass.res", "/DOPENGLASS_DWM_LEGACY=1")
    objs = [obj + r"\pch.obj", shim, res] + [j[1] for j in jobs]
    dll = os.path.join(OUT, "app", "OpenGlass.dll")
    hook = os.path.join(BOX, "lib", "KNSoft.SlimDetours.lib")
    if stale(dll, objs + [hook, here + r"\module.def"]):
        os.makedirs(os.path.dirname(dll), exist_ok=True)
        rsp = os.path.join(obj, "link.rsp")
        libs = "kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib ntdll.lib".split()
        open(rsp, "w", encoding="utf-8").write("\n".join(f'"{x}"' for x in objs + [hook] + libs))
        notes += run([BIN + r"\link.exe", "/nologo", "/DLL", "/SUBSYSTEM:WINDOWS", "/MACHINE:X64", "/OPT:REF", "/OPT:ICF", "/Brepro", "/DEBUG:FULL", "/PDBALTPATH:%_PDB%",
                      "/DEF:" + here + r"\module.def", "/OUT:" + dll, "/IMPLIB:" + obj + r"\OpenGlass.lib", "/PDB:" + os.path.join(OUT, "OpenGlass.pdb"), "@" + rsp], "OpenGlass.dll")
    return notes


def host():
    here, obj = os.path.join(ROOT, "OpenGlassHost"), os.path.join(OUT, "host")
    flags = [TRIM, "/O1", "/GS-", "/MT", "/utf-8", "/Brepro", "/std:clatest", "/W4", "/DNDEBUG", "/DUNICODE", "/D_UNICODE", "/D_CONSOLE", "/I" + ROOT + r"\Common", "/I" + os.path.join(BOX, "include")]
    notes = compile_one((here + r"\main.c", obj + r"\main.obj", flags))
    res = resources(here + r"\OpenGlassHost.rc", obj + r"\host.res")
    exe = os.path.join(OUT, "app", "OpenGlassHost.exe")
    if stale(exe, [obj + r"\main.obj", res]):
        os.makedirs(os.path.dirname(exe), exist_ok=True)
        notes += run([BIN + r"\link.exe", "/nologo", "/SUBSYSTEM:CONSOLE", "/MACHINE:X64", "/NODEFAULTLIB", "/ENTRY:main", "/OPT:REF", "/OPT:ICF", "/Brepro", "/OUT:" + exe, obj + r"\main.obj", res,
                      *"kernel32.lib user32.lib advapi32.lib shell32.lib ole32.lib ntdll.lib crypt32.lib wintrust.lib pathcch.lib vcruntime.lib libvcruntime.lib".split()], "OpenGlassHost.exe")
    return notes


XAML = ["/std:c++20", "/permissive-", "/W4", "/bigobj", "/I" + os.path.join(SDK, "include", "um")]


def taskbar():
    here, obj = os.path.join(ROOT, "LiquidTaskbar"), os.path.join(OUT, "taskbar")
    notes = compile_one((here + r"\LiquidTaskbar.cpp", obj + r"\LiquidTaskbar.obj", COMMON + XAML))
    dll = os.path.join(OUT, "app", "LiquidTaskbar.dll")
    if stale(dll, [obj + r"\LiquidTaskbar.obj", here + r"\LiquidTaskbar.def"]):
        os.makedirs(os.path.dirname(dll), exist_ok=True)
        notes += run([BIN + r"\link.exe", "/nologo", "/DLL", "/SUBSYSTEM:WINDOWS", "/MACHINE:X64", "/OPT:REF", "/OPT:ICF", "/Brepro", "/DEF:" + here + r"\LiquidTaskbar.def", "/OUT:" + dll, "/IMPLIB:" + obj + r"\LiquidTaskbar.lib",
                      obj + r"\LiquidTaskbar.obj", *"kernel32.lib user32.lib comctl32.lib ole32.lib oleaut32.lib uuid.lib runtimeobject.lib".split()], "LiquidTaskbar.dll")
    return notes


def taskbar_test():
    """TaskbarTest.exe: tries the taskbar part on a made-up taskbar in a hidden desktop of its own."""
    here, obj, glass = os.path.join(ROOT, "LiquidTest"), os.path.join(OUT, "serve"), os.path.join(ROOT, "OpenGlass")
    os.makedirs(obj, exist_ok=True)
    flags = COMMON + ["/std:c++latest", "/permissive-", "/W4", "/DWIL_LOCK_EXCEPTION_MODE", "/DWIL_USE_STL=1", "/D_CONSOLE", *["/I" + d for d in (glass, ROOT + r"\Common", os.path.join(BOX, "include"))]]
    use = ["/Yupch.h", "/Fp" + obj + r"\pch.pch"]
    notes = compile_one((glass + r"\pch.cpp", obj + r"\pch.obj", flags + ["/Ycpch.h", use[1]]))
    jobs = [(here + r"\TaskbarTest.cpp", obj + r"\TaskbarTest.obj", COMMON + XAML), (here + r"\ServeTest.cpp", obj + r"\ServeTest.obj", flags + use), (ROOT + r"\Common\HookHelper.cpp", obj + r"\HookHelper.obj", flags)]
    notes += compile_all(jobs)
    return notes + run([BIN + r"\link.exe", "/nologo", "/SUBSYSTEM:CONSOLE", "/MACHINE:X64", "/OPT:REF", "/OUT:" + os.path.join(OUT, "TaskbarTest.exe"), "/MANIFEST:EMBED", "/MANIFESTINPUT:" + here + r"\TaskbarTest.manifest",
                        obj + r"\pch.obj", *[j[1] for j in jobs], os.path.join(BOX, "lib", "KNSoft.SlimDetours.lib"), *"kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib ntdll.lib runtimeobject.lib".split()], "TaskbarTest.exe")


def drawing_test():
    """LiquidTest.exe: draws pictures with the same renderer. It never goes into the app folder."""
    here, obj = os.path.join(ROOT, "LiquidTest"), os.path.join(OUT, "test")
    glass = os.path.join(ROOT, "OpenGlass")
    flags = [f for f in COMMON] + ["/std:c++latest", "/permissive-", "/W4", "/GR-", "/DWIL_LOCK_EXCEPTION_MODE", "/DWIL_USE_STL=1", "/D_CONSOLE",
                                   *["/I" + d for d in (glass, ROOT + r"\Common", os.path.join(BOX, "include"))]]
    pch = os.path.join(obj, "pch.pch")
    os.makedirs(obj, exist_ok=True)
    notes = compile_one((glass + r"\pch.cpp", obj + r"\pch.obj", flags + ["/Ycpch.h", "/Fp" + pch]))
    jobs = [(s, os.path.join(obj, os.path.splitext(os.path.basename(s))[0] + ".obj"), flags + ["/Yupch.h", "/Fp" + pch])
            for s in (here + r"\LiquidTest.cpp", glass + r"\LiquidRealizer.cpp", glass + r"\BackdropCopy.cpp")]
    notes += compile_all(jobs)
    run([os.path.join(SDK, "bin", "rc.exe"), "/nologo", "/fo", obj + r"\test.res", here + r"\LiquidTest.rc"], "LiquidTest.rc")
    exe = os.path.join(OUT, "LiquidTest.exe")
    notes += run([BIN + r"\link.exe", "/nologo", "/SUBSYSTEM:CONSOLE", "/MACHINE:X64", "/OUT:" + exe, obj + r"\pch.obj", obj + r"\test.res", *[j[1] for j in jobs],
                  *"kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib ntdll.lib windowscodecs.lib runtimeobject.lib".split()], "LiquidTest.exe")
    return notes


def app():
    """LiquidWindows.exe: the one file people download. It carries the other three inside."""
    here, obj, glass, parts = os.path.join(ROOT, "LiquidWindows"), os.path.join(OUT, "window"), os.path.join(ROOT, "OpenGlass"), os.path.join(OUT, "app")
    flags = COMMON + ["/std:c++latest", "/permissive-", "/W4", "/GR-", "/DWIL_LOCK_EXCEPTION_MODE", "/DWIL_USE_STL=1", "/D_WINDOWS", *["/I" + d for d in (glass, ROOT + r"\Common", os.path.join(BOX, "include"))]]
    pch = os.path.join(obj, "pch.pch")
    os.makedirs(obj, exist_ok=True)
    notes = compile_one((glass + r"\pch.cpp", obj + r"\pch.obj", flags + ["/Ycpch.h", "/Fp" + pch]))
    jobs = [(s, os.path.join(obj, os.path.splitext(os.path.basename(s))[0] + ".obj"), flags + use)
            for s, use in ((here + r"\LiquidWindows.cpp", ["/Yupch.h", "/Fp" + pch]), (here + r"\Setup.cpp", []), (glass + r"\LiquidRealizer.cpp", ["/Yupch.h", "/Fp" + pch]), (glass + r"\BackdropCopy.cpp", ["/Yupch.h", "/Fp" + pch]))]
    notes += compile_all(jobs)
    res, rc = obj + r"\LiquidWindows.res", here + r"\LiquidWindows.rc"
    inside = [parts + "\\" + n for n in ("OpenGlass.dll", "OpenGlassHost.exe", "LiquidTaskbar.dll")]
    if stale(res, [rc, here + r"\resource.h", here + r"\LiquidWindows.ico", *inside, *glob.glob(glass + r"\Liquid.*.cso")]):
        run([os.path.join(SDK, "bin", "rc.exe"), "/nologo", "/I", parts, "/fo", res, rc], "LiquidWindows.rc")
    exe = os.path.join(OUT, "LiquidWindows.exe")
    if stale(exe, [res, here + r"\LiquidWindows.manifest", *[j[1] for j in jobs]]):
        notes += run([BIN + r"\link.exe", "/nologo", "/SUBSYSTEM:WINDOWS", "/MACHINE:X64", "/OPT:REF", "/OPT:ICF", "/Brepro", "/DEPENDENTLOADFLAG:0x800", "/OUT:" + exe, "/MANIFEST:EMBED", "/MANIFESTINPUT:" + here + r"\LiquidWindows.manifest",
                      obj + r"\pch.obj", res, *[j[1] for j in jobs], *"kernel32.lib user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib ntdll.lib windowscodecs.lib runtimeobject.lib".split()], "LiquidWindows.exe")
    return notes


def together(*parts):
    with ThreadPoolExecutor(min(len(parts), JOBS)) as pool:
        return [n for p in [pool.submit(f) for f in parts] for n in (p.result() or [])]


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    what = sys.argv[1:] or ["app"]
    notes = []
    if "app" in what:
        notes += together(hooking_library, shaders, projection) + glass_dll() + together(host, taskbar) + app()
    if "window" in what:
        notes += app()
    if "test" in what:
        shaders()
        notes += together(taskbar, taskbar_test, drawing_test)
    if "taskbar" in what:
        notes += together(taskbar, taskbar_test)
    print("\n".join(notes[:40]))
    for f in sorted(glob.glob(os.path.join(OUT, "app", "*")) + glob.glob(os.path.join(OUT, "LiquidWindows.exe"))):
        print(f"{os.path.getsize(f) / 1024:8.0f} KB  {os.path.basename(f)}")
