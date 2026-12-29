"""Builds dist/LEGOStarWarsVR-<version>.zip: python tools/make_package.py [game folder]
With a game folder given, it refuses unless the mod files are the same as the ones installed there (= the build that was played)."""
import hashlib, os, subprocess, sys, zipfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VERSION = "0.1.0"
ZIP = os.path.join(ROOT, "dist", f"LEGOStarWarsVR-{VERSION}.zip")
B = "build64/RelWithDebInfo/"
FILES = {
    "Install-LEGOStarWarsVR.bat": "install/Install-LEGOStarWarsVR.bat", "Install-LEGOStarWarsVR.ps1": "install/Install-LEGOStarWarsVR.ps1",
    "Uninstall-LEGOStarWarsVR.bat": "install/Uninstall-LEGOStarWarsVR.bat", "Uninstall-LEGOStarWarsVR.ps1": "install/Uninstall-LEGOStarWarsVR.ps1",
    "README.md": "README.md", "LICENSE": "LICENSE", "THIRD-PARTY-NOTICES.md": "THIRD-PARTY-NOTICES.md",
    "files/dinput8.dll": B + "dinput8.dll", "files/legoswvr.dll": B + "legoswvr.dll",
    "files/LEGO Star Wars VR.bat": "install/LEGO Star Wars VR.bat", "files/LEGO Star Wars VR (SteamVR).bat": "install/LEGO Star Wars VR (SteamVR).bat",
    "files/legoswvr/nvngx_dlss.dll": "third_party/ngx/bin/nvngx_dlss.dll", "files/legoswvr/ofxr_osr.dll": "third_party/osr/ofxr_osr.dll",
    "files/legoswvr/launch.ini": "install/files/launch.ini", "files/legoswvr/legoswvr.ini": "install/files/legoswvr.ini",
}
FILES.update({"licenses/" + n: "licenses/" + n for n in sorted(os.listdir(os.path.join(ROOT, "licenses")))})
sha = lambda b: hashlib.sha256(b).hexdigest()
def read(p):
    with open(p, "rb") as f: return f.read()
def main():
    data = {}
    for arc, src in FILES.items():
        d = read(os.path.join(ROOT, src))
        if arc.endswith((".bat", ".ini", ".ps1")): d = d.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")
        data[arc] = d
    if b"DataDir=\r\n" not in data["files/legoswvr/launch.ini"]: sys.exit("launch.ini names a data folder")
    if len(sys.argv) > 1:
        for arc in data:
            if arc.endswith(".dll") and sha(data[arc]) != sha(read(os.path.join(sys.argv[1], arc[6:]))): sys.exit(f"{arc} is not the installed one")
        print("mod files are the same as in the game folder")
    os.makedirs(os.path.dirname(ZIP), exist_ok=True)
    with zipfile.ZipFile(ZIP, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for arc, d in data.items(): z.writestr(zipfile.ZipInfo(arc, (2026, 12, 29, 12, 0, 0)), d, zipfile.ZIP_DEFLATED)
    with zipfile.ZipFile(ZIP) as z:
        if z.testzip() or sorted(z.namelist()) != sorted(data): sys.exit("bad zip")
    if b"\\legoswvr" in b"".join(n.encode() for n in data): sys.exit("backslash in a name")
    r = subprocess.run([os.path.join(os.environ["SystemRoot"], "System32", "tar.exe"), "-tf", ZIP], capture_output=True, text=True)
    if r.returncode: sys.exit("Windows cannot read the zip: " + r.stderr)
    print(r.stdout + f"{ZIP}\n{os.path.getsize(ZIP):,} bytes, sha256 {sha(read(ZIP))}")
main()
