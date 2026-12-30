#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make a runtime kit with PSSR from a released one: its own files, with the Vulkan driver, the title's program and the
FidelityFX libraries (tools/kit-pssr/fsr/build.sh) of this change, and the capability fsr-pssr."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil

LIBRARIES = ("amd_fidelityfx_dx12.dll", "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def put(source, target, mode=0o644):
    if target.exists():
        mode = target.stat().st_mode & 0o7777
    shutil.copyfile(source, target)
    os.chmod(target, mode)


def dump(path, value):
    path.write_text(json.dumps(value, indent=2, sort_keys=True) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path, help="the released kit's folder (playden-kit)")
    parser.add_argument("title", type=Path, help="prospero-win's dist/FAKE78000, from a clean checkout")
    parser.add_argument("driver", type=Path, help="libvulkan.prx")
    parser.add_argument("imports", type=Path, help="pw_psml.prx (prospero-win's tools/build_psml_prx.sh)")
    parser.add_argument("libraries", type=Path, help="the folder with the FidelityFX libraries")
    parser.add_argument("driver_revision", help="the driver's Mesa commit")
    parser.add_argument("output", type=Path, help="the new kit's folder; must not exist")
    args = parser.parse_args()

    build = json.loads((args.title / "native-title-build.json").read_text())
    if build["source_dirty"] or build["eboot_sha256"] != digest(args.title / "eboot.bin"):
        raise SystemExit("the title was built from changed files; commit them and build it again")
    shutil.copytree(args.base, args.output)
    manifest_path = args.output / "manifest.json"
    manifest = json.loads(manifest_path.read_text())
    if len(manifest["variants"]) != 1:
        raise SystemExit("the kit has more than its any-title shell")
    variant = manifest["variants"][0]
    title = args.output / variant["path"]
    # Everything else in the shell must be what this title build has too, or the program would meet other files.
    for name in ("bdj.elf", "lapy.elf", "sce_sys/param.json", "sce_module/libc.prx"):
        if digest(title / name) != digest(args.title / name):
            raise SystemExit("the title build and the kit differ in " + name)
    put(args.title / "eboot.bin", title / "eboot.bin")
    put(args.title / "native-title-build.json", title / "native-title-build.json")
    # In the title, not the runtime: it is loaded before the title can see /data.
    put(args.imports, title / "sce_module/pw_psml.prx", 0o755)
    variant["wrapper_revision"] = build["source_revision"]
    manifest["sources"]["wrapper"]["revision"] = build["source_revision"]
    manifest["sources"]["vulkan_pssr"] = {"revision": args.driver_revision, "source": "tools/kit-pssr"}

    runtime = args.output / manifest["runtime"]["path"]
    put(args.driver, runtime / "lib/wine/x86_64-unix/libvulkan.prx")
    for name in LIBRARIES:
        put(args.libraries / name, runtime / "lib/wine/x86_64-windows" / name)
    for side in ("x86_64-unix", "x86_64-windows"):
        manifest["runtime"]["module_counts"][side] = sum(
            1 for path in (runtime / "lib/wine" / side).iterdir() if path.is_file())
    inventory = {path.relative_to(runtime).as_posix(): digest(path) for path in runtime.rglob("*")
                 if path.is_file() and path.name != "runtime-inventory.json"}
    dump(runtime / "runtime-inventory.json", inventory)

    # The console refuses to load a module it may not execute (0x8002000d).
    for path in args.output.rglob("*.prx"):
        if not path.stat().st_mode & 0o100:
            raise SystemExit("not executable: " + str(path))

    manifest["capabilities"] = sorted(set(manifest["capabilities"]) | {"fsr-pssr"})
    files = []
    canonical = ""
    for path in sorted((p for p in args.output.rglob("*") if p.is_file() and p != manifest_path),
                       key=lambda p: p.relative_to(args.output).as_posix().encode()):
        entry = {"mode": format(path.stat().st_mode & 0o7777, "04o"), "path": path.relative_to(args.output).as_posix(),
                 "sha256": digest(path), "size": path.stat().st_size}
        files.append(entry)
        canonical += "{path}\t{size}\t{sha256}\t{mode}\n".format(**entry)
    manifest["files"] = files
    manifest["files_sha256"] = hashlib.sha256(canonical.encode()).hexdigest()
    dump(manifest_path, manifest)
    print("manifest sha256:", digest(manifest_path))


if __name__ == "__main__":
    main()
