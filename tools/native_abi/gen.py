#!/usr/bin/env python3
"""Generates, and checks, the two files the native-renderer dispatcher is
built from, out of the one place the ABI is declared:
neo/renderer/vk/vk_backend.h.

  neo/renderer/native_abi.inc      one line per function: its return type,
                                   name, parameter list and argument list,
                                   for the dispatcher's forwarders
  neo/renderer/vk/vk_impl_names.h  vkb_x -> vk_impl_x, which is how the
                                   Vulkan backend's definitions step aside
                                   for the dispatcher without one line of
                                   it being edited

Run with no arguments to rewrite both; with --check to fail when either
is not what the header generates, which is what CI runs.
"""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
NEO = os.path.join(HERE, "..", "..", "neo")
HDR = os.path.join(NEO, "renderer", "vk", "vk_backend.h")
INC = os.path.join(NEO, "renderer", "native_abi.inc")
NAMES = os.path.join(NEO, "renderer", "vk", "vk_impl_names.h")

def protos():
    text = re.sub(r"/\*.*?\*/", " ", open(HDR).read(), flags=re.S)
    out = []
    for m in re.finditer(r"^([A-Za-z_][A-Za-z_0-9 \t\*]*?)\bvkb_([a-z_0-9]+)\s*\(([^;{]*)\)\s*;",
                         text, re.M | re.S):
        ret = " ".join(m.group(1).split())
        if ret.startswith("typedef"):
            continue
        name = m.group(2)
        params = " ".join(m.group(3).split())
        args = []
        if params not in ("", "void"):
            for p in params.split(","):
                p = p.strip()
                a = re.search(r"([A-Za-z_][A-Za-z_0-9]*)\s*(\[[^\]]*\])*\s*$", p)
                args.append(a.group(1))
        out.append((ret, name, params or "void", ", ".join(args)))
    return out

def render():
    ps = protos()
    inc = ["/* made by tools/native_abi/gen.py from vk/vk_backend.h, do not edit */",
           "/* NATIVE_FN(ret, name, params, args) returns a value; NATIVE_VOID does not */"]
    for ret, name, params, args in ps:
        macro = "NATIVE_VOID" if ret == "void" else "NATIVE_FN"
        if macro == "NATIVE_VOID":
            inc.append("NATIVE_VOID(%s, (%s), (%s))" % (name, params, args))
        else:
            inc.append("NATIVE_FN(%s, %s, (%s), (%s))" % (ret, name, params, args))
    names = ["/* made by tools/native_abi/gen.py from vk_backend.h, do not edit */",
             "#ifndef VK_IMPL_NAMES_H", "#define VK_IMPL_NAMES_H"]
    for ret, name, params, args in ps:
        names.append("#define vkb_%s vk_impl_%s" % (name, name))
    names.append("#endif")
    return "\n".join(inc) + "\n", "\n".join(names) + "\n"

def main():
    inc, names = render()
    if "--check" in sys.argv:
        bad = 0
        for path, want in ((INC, inc), (NAMES, names)):
            try:
                have = open(path).read()
            except IOError:
                have = None
            if have != want:
                print("FAILED: %s is not what vk_backend.h generates; run tools/native_abi/gen.py"
                      % os.path.relpath(path, NEO))
                bad = 1
        if not bad:
            print("native_abi.inc and vk_impl_names.h match vk_backend.h (%d functions)"
                  % len(protos()))
        return bad
    open(INC, "w").write(inc)
    open(NAMES, "w").write(names)
    print("wrote %d functions" % len(protos()))
    return 0

if __name__ == "__main__":
    sys.exit(main())
