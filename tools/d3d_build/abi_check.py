#!/usr/bin/env python3
"""The backends describe a frame the same way.

The engine side fills one description of a draw and hands it to whichever
backend is up, so the Vulkan and Direct3D backends have to agree on what
that description is: the same fields in the draw and the blocks, and the
same programs, formats, filters, wraps, culls and stencil modes, in the
same order, because the engine names them by enumerator.

A field or an enumerator that exists on one side and not the other is a
renderer that silently reads the wrong thing, so this compares the headers
rather than trusting that both were edited.

Prefixes differ on purpose: the Vulkan backend's are vkb_/VKB_ and the
Direct3D ones dx11_/DX11_ and dx12_/DX12_, because D3D11_ and D3D12_ are
Microsoft's.
"""
import re
import sys
import os

HERE = os.path.dirname(os.path.abspath(__file__))
NEO = os.path.join(HERE, "..", "..", "neo")

VK = os.path.join(NEO, "renderer", "vk", "vk_backend.h")
D11 = os.path.join(NEO, "renderer", "d3d11", "d3d11_backend.h")
D12 = os.path.join(NEO, "renderer", "d3d12", "d3d12_backend.h")


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except IOError:
        return None


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return text


def enum_members(text, name):
    """The enumerator suffixes of `enum <name>`, in order."""
    m = re.search(r"enum\s+%s\s*\{(.*?)\}" % re.escape(name), strip_comments(text), re.S)
    if not m:
        return None
    out = []
    for part in m.group(1).split(","):
        part = part.split("=")[0].strip()
        if not part:
            continue
        out.append(re.sub(r"^(VKB|DX11|DX12)_", "", part))
    return out


def struct_fields(text, name):
    """The field names of `typedef struct <name> { ... }`, in order."""
    m = re.search(r"typedef\s+struct\s+%s\s*\{(.*?)\}" % re.escape(name),
                  strip_comments(text), re.S)
    if not m:
        return None
    out = []
    for line in m.group(1).split(";"):
        line = line.strip()
        if not line:
            continue
        # the declarator is the last identifier before any [ or the end
        decl = re.findall(r"([A-Za-z_][A-Za-z_0-9]*)\s*(?:\[[^\]]*\])*\s*$", line)
        if decl:
            out.append(decl[-1])
    return out


def compare(what, a, b, side, failures):
    if a is None:
        failures.append("%s: not found in the Vulkan header" % what)
        return
    if b is None:
        failures.append("%s: not found in the %s header" % (what, side))
        return
    if a == b:
        return
    only_vk = [x for x in a if x not in b]
    only_other = [x for x in b if x not in a]
    msg = ["%s: the %s backend does not match the Vulkan one" % (what, side)]
    if only_vk:
        msg.append("    only in Vulkan: %s" % ", ".join(only_vk))
    if only_other:
        msg.append("    only in %s: %s" % (side, ", ".join(only_other)))
    if not only_vk and not only_other:
        msg.append("    same names, different order")
        msg.append("    Vulkan: %s" % ", ".join(a))
        msg.append("    %s: %s" % (side, ", ".join(b)))
    failures.append("\n".join(msg))


def main():
    vk = read(VK)
    if vk is None:
        print("vk_backend.h not found; nothing to compare against")
        return 0

    failures = []
    checked = 0

    for path, side, prefix in ((D11, "D3D11", "d3d11"), (D12, "D3D12", "d3d12")):
        text = read(path)
        if text is None:
            continue
        checked += 1

        for enum in ("program", "format", "filter", "wrap", "cull", "stencil"):
            compare("enum %s" % enum,
                    enum_members(vk, "vkb_" + enum),
                    enum_members(text, ("dx11_" if side == "D3D11" else "dx12_") + enum),
                    side, failures)

        for struct in ("draw_block", "view_block", "draw"):
            compare("struct %s" % struct,
                    struct_fields(vk, "vkb_" + struct),
                    struct_fields(text, prefix + "_" + struct),
                    side, failures)

    if not checked:
        print("no Direct3D backend headers yet")
        return 0

    if failures:
        print("FAILED: the backends do not describe a frame the same way")
        for f in failures:
            print("  " + f)
        return 1

    print("the Vulkan and Direct3D backends describe a frame the same way")
    return 0


if __name__ == "__main__":
    sys.exit(main())
