"""Builds release/Open Papyrus Profiler <version>.zip (a FOMOD: new + older DLL) from the two built DLLs and package/."""
import os, sys, zipfile, hashlib, json

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VERSION = sys.argv[1] if len(sys.argv) > 1 else "1.0.0"
NEW = "E:/WorkSpace/ng-build/build/release/out/OpenPapyrusProfiler/OpenPapyrusProfiler.dll"
OLD = os.path.join(ROOT, "plugin/build/release/OpenPapyrusProfiler.dll")
CONFIG = os.path.join(ROOT, "package/OpenPapyrusProfiler.json")
FILES = [  # (source, path inside the zip)
    (os.path.join(ROOT, "package/fomod/info.xml"), "fomod/info.xml"),
    (os.path.join(ROOT, "package/fomod/ModuleConfig.xml"), "fomod/ModuleConfig.xml"),
    (os.path.join(ROOT, "package/README.txt"), "README.txt"),
    (os.path.join(ROOT, "LICENSE"), "LICENSE.txt"),
    (os.path.join(ROOT, "LICENSE"), "core/SKSE/Plugins/OpenPapyrusProfiler-LICENSE.txt"),
    (os.path.join(ROOT, "package/OpenPapyrusProfiler-THIRD-PARTY.txt"), "core/SKSE/Plugins/OpenPapyrusProfiler-THIRD-PARTY.txt"),
    (os.path.join(ROOT, "third-party/SKSEMenuFramework-API-LICENSE.txt"), "core/SKSE/Plugins/OpenPapyrusProfiler-SKSEMenuFramework-API-LICENSE.txt"),
    (CONFIG, "core/SKSE/Plugins/OpenPapyrusProfiler.json"),
    (NEW, "new/SKSE/Plugins/OpenPapyrusProfiler.dll"),
    (OLD, "older/SKSE/Plugins/OpenPapyrusProfiler.dll"),
]
out_dir = os.path.join(ROOT, "release")
os.makedirs(out_dir, exist_ok=True)
zp = os.path.join(out_dir, f"Open Papyrus Profiler {VERSION}.zip")
manifest = {}
with zipfile.ZipFile(zp, "w", zipfile.ZIP_DEFLATED) as z:
    for src, dst in FILES:
        data = open(src, "rb").read()
        manifest[dst] = {"sha256": hashlib.sha256(data).hexdigest(), "size": len(data), "status": "shipped"}
        z.writestr(zipfile.ZipInfo(dst, (2026, 12, 15, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
json.dump({"version": VERSION, "files": manifest}, open(os.path.join(out_dir, f"SHIPPED-MANIFEST-{VERSION}.json"), "w"), indent=1)
print(zp, os.path.getsize(zp))
for k, v in manifest.items():
    print(f"  {v['size']:>9}  {k}")
