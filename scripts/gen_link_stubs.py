#!/usr/bin/env python3
"""
Generates minimal link-time-only ELF stub libraries (libminecraftpe.so, libfmod.so)
from the undefined symbols referenced by BlockLauncher's own compiled object files.

These stubs contain ZERO game code and are NEVER packaged into the APK.
They only allow ld to emit DT_NEEDED entries and dynamic relocations for
libmcpelauncher.so so Android's dynamic linker resolves them at runtime
against the user's own imported MCPE 1.1.5 libraries.
"""

import glob
import os
import subprocess
import sys


def get_symbols(nm_bin, path, flags):
    out = subprocess.check_output([nm_bin] + flags + [path], text=True, stderr=subprocess.DEVNULL)
    syms = set()
    for line in out.splitlines():
        parts = line.strip().split()
        if not parts:
            continue
        sym = parts[-1]
        # Strip symbol version suffix if present
        if "@" in sym:
            sym = sym.split("@")[0]
        if sym:
            syms.add(sym)
    return syms


def get_defined_symbols_from_so(nm_bin, so_path):
    if not os.path.exists(so_path):
        return set()
    return get_symbols(nm_bin, so_path, ["-D", "--defined-only"])


def get_defined_symbols_from_o(nm_bin, o_path):
    return get_symbols(nm_bin, o_path, ["--defined-only"])


def get_undefined_symbols_from_o(nm_bin, o_path):
    return get_symbols(nm_bin, o_path, ["-u"])


def write_asm_stub(asm_path, symbols):
    with open(asm_path, "w") as f:
        f.write(".syntax unified\n.text\n")
        for sym in sorted(symbols):
            f.write(f".globl {sym}\n")
            f.write(f".type {sym}, %function\n")
            f.write(f"{sym}:\n")
            f.write("    bx lr\n")


def main():
    if len(sys.argv) != 5:
        print("Usage: gen_link_stubs.py <ndk_dir> <obj_dir> <out_dir> <prebuilt_substrate_so>")
        sys.exit(1)

    ndk_dir, obj_dir, out_dir, substrate_so = sys.argv[1:5]

    toolchain_bin = glob.glob(
        os.path.join(ndk_dir, "toolchains/arm-linux-androideabi-4.9/prebuilt/linux-*/bin")
    )[0]
    nm_bin = os.path.join(toolchain_bin, "arm-linux-androideabi-nm")
    gcc_bin = os.path.join(toolchain_bin, "arm-linux-androideabi-gcc")

    # Collect all .o files for mcpelauncher and mcpelauncher_lite
    obj_files = []
    for target in ("mcpelauncher", "mcpelauncher_lite"):
        tdir = os.path.join(obj_dir, "objs", target)
        if os.path.isdir(tdir):
            for root, _, files in os.walk(tdir):
                for fn in files:
                    if fn.endswith(".o"):
                        obj_files.append(os.path.join(root, fn))

    if not obj_files:
        print("ERROR: No compiled .o files found in", obj_dir)
        sys.exit(1)

    undef = set()
    defined = set()
    for o in obj_files:
        undef |= get_undefined_symbols_from_o(nm_bin, o)
        defined |= get_defined_symbols_from_o(nm_bin, o)

    # Subtract symbols provided by NDK system libs, gnustl_shared, and tinysubstrate
    sysroot_lib = os.path.join(ndk_dir, "platforms/android-14/arch-arm/usr/lib")
    gnustl_so = os.path.join(ndk_dir, "sources/cxx-stl/gnu-libstdc++/4.9/libs/armeabi-v7a/libgnustl_shared.so")
    known_sos = [
        os.path.join(sysroot_lib, "libc.so"),
        os.path.join(sysroot_lib, "libm.so"),
        os.path.join(sysroot_lib, "libdl.so"),
        os.path.join(sysroot_lib, "liblog.so"),
        os.path.join(sysroot_lib, "libandroid.so"),
        gnustl_so,
        substrate_so,
    ]
    for so in known_sos:
        defined |= get_defined_symbols_from_so(nm_bin, so)

    # Subtract libgcc builtins and linker-provided symbols
    remaining = set()
    for sym in undef - defined:
        if sym.startswith("__aeabi_") or sym.startswith("__gnu_") or sym.startswith("__cxa_") or sym.startswith("__stack_chk"):
            continue
        if sym in ("_Unwind_Resume", "__dso_handle", "__exidx_start", "__exidx_end", "__bss_start", "_end", "_edata"):
            continue
        remaining.add(sym)

    fmod_syms = {s for s in remaining if "FMOD" in s or "fmod" in s}
    mcpe_syms = remaining - fmod_syms

    print(f"Generating link-time stubs: {len(mcpe_syms)} libminecraftpe.so symbols, {len(fmod_syms)} libfmod.so symbols")

    os.makedirs(out_dir, exist_ok=True)

    for lib_name, syms in (("libfmod.so", fmod_syms), ("libminecraftpe.so", mcpe_syms)):
        asm_path = os.path.join(out_dir, lib_name + ".s")
        so_path = os.path.join(out_dir, lib_name)
        write_asm_stub(asm_path, syms)
        subprocess.check_call([
            gcc_bin,
            "-shared",
            "-nostdlib",
            f"-Wl,-soname,{lib_name}",
            "-o", so_path,
            asm_path,
        ])
        os.remove(asm_path)

    print("Link-time stubs generated successfully.")


if __name__ == "__main__":
    main()
