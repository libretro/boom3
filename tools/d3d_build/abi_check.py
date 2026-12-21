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

# Asymmetries that are not drift.  Each is here because the concept exists
# on one side and genuinely not on the other, and each has to say why: an
# empty reason is not allowed, so adding an exemption costs an explanation.
VULKAN_ONLY = {
    "negotiation":
        "the Vulkan context negotiation interface; Direct3D and deko3d are "
        "handed a device and negotiate nothing",
    "owner_violations":
        "counts a thread that touched what the other side owned, which is the "
        "Vulkan backend's two-sided render thread and nothing else's",
    "upload_spills":
        "counts render-side uploads the reserved staging could not take, "
        "which is the same two-sided arrangement",
}

# A per-backend diagnostic counter, reported at unload.  These are not
# called by the engine side at all, so they cannot drift it; each still has
# to say what it counts.
BACKEND_COUNTERS = {
    "depth_bounds_dropped":
        "D3D11 has no depth bounds test outside vendor extensions, so a draw "
        "that asked for one was drawn without it",
    "gpu_shadows_dropped":
        "this backend does not build shadow volumes on the GPU, so a draw "
        "that asked for one was made from the indexes it already had",
    "inplace_copies":
        "D3D11 has no input attachment, so the pass that reads and writes "
        "the frame image takes a copy of it; this counts them, because the "
        "Vulkan path makes none",
}

VK = os.path.join(NEO, "renderer", "vk", "vk_backend.h")
D11 = os.path.join(NEO, "renderer", "d3d11", "d3d11_backend.h")
D12 = os.path.join(NEO, "renderer", "d3d12", "d3d12_backend.h")


def backend_enabled(prefix):
    """Whether any build switches this backend on.

    While it is off in every build the engine side cannot reach it, so a
    function it has not grown yet is work outstanding rather than drift, and
    is reported instead of failing.  The day the Makefile can build it, the
    same gap is a renderer that will not link, and this fails.
    """
    makefile = os.path.join(NEO, "Makefile")
    try:
        with open(makefile) as f:
            text = f.read()
    except IOError:
        return True
    var = "HAVE_%s_RENDERER" % prefix.upper().replace("D3D", "D3D")
    m = re.search(r"^%s\s*\?=\s*(\S+)" % re.escape(var), text, re.M)
    return not (m and m.group(1) == "0")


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


def functions(text, prefix):
    """The function names a header declares, with the prefix stripped."""
    return set(signatures(text, prefix))


def signatures(text, prefix):
    """name -> parameter count, for every function the header declares.

    The arity matters as much as the name: a backend whose begin_frame takes
    two parameters where the engine side passes four is a renderer the
    shared engine side cannot call, and comparing names alone says nothing
    about it.
    """
    out = {}
    body = strip_comments(text)
    for m in re.finditer(
            r"^[A-Za-z_][A-Za-z_0-9 \t*]*?\b%s_([A-Za-z_0-9]+)\s*\(([^;{]*)\)" % re.escape(prefix),
            body, re.M | re.S):
        params = m.group(2).strip()
        if params in ("", "void"):
            n = 0
        else:
            depth = 0
            n = 1
            for ch in params:
                if ch in "([":
                    depth += 1
                elif ch in ")]":
                    depth -= 1
                elif ch == "," and depth == 0:
                    n += 1
        out[m.group(1)] = n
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
    outstanding = {}
    checked = 0

    for path, side, prefix in ((D11, "D3D11", "d3d11"), (D12, "D3D12", "d3d12")):
        text = read(path)
        if text is None:
            continue
        checked += 1

        for enum in ("program", "format", "filter", "wrap", "cull", "stencil",
                     "pass", "vertex_layout", "target"):
            compare("enum %s" % enum,
                    enum_members(vk, "vkb_" + enum),
                    enum_members(text, ("dx11_" if side == "D3D11" else "dx12_") + enum),
                    side, failures)

        for struct in ("draw_block", "view_block", "draw"):
            compare("struct %s" % struct,
                    struct_fields(vk, "vkb_" + struct),
                    struct_fields(text, prefix + "_" + struct),
                    side, failures)

        # The functions themselves.  The engine side calls these by name, so
        # one the Vulkan backend has and this one does not is a renderer
        # that cannot be driven; one this backend has alone is a capability
        # the engine side has no way to ask about.
        vk_sig = signatures(vk, "vkb")
        other_sig = signatures(text, prefix)
        vk_fns = set(vk_sig)
        other = set(other_sig)

        # where both have a function, they have to take the same number of
        # parameters: the engine side passes one argument list
        arity = []
        for name in sorted(vk_fns & other):
            if vk_sig[name] != other_sig[name]:
                arity.append("    %s: Vulkan takes %d, %s takes %d"
                             % (name, vk_sig[name], side, other_sig[name]))
        if arity:
            failures.append("\n".join(
                ["signatures: the %s backend does not take what the engine side passes" % side]
                + arity))
        only_vk = sorted(vk_fns - other - set(VULKAN_ONLY))
        only_other = sorted(other - vk_fns - set(BACKEND_COUNTERS))

        for name, why in list(VULKAN_ONLY.items()) + list(BACKEND_COUNTERS.items()):
            if not why.strip():
                failures.append("exemption %s has no reason given" % name)
        if only_vk and not backend_enabled(prefix):
            # still being written, and nothing builds it: say so, do not fail
            outstanding[side] = only_vk
            only_vk = []
        if only_vk or only_other:
            msg = ["functions: the %s backend does not match the Vulkan one" % side]
            if only_vk:
                msg.append("    the engine side calls these and %s has none: %s"
                           % (side, ", ".join(only_vk)))
            if only_other:
                msg.append("    only in %s, so the engine side cannot reach them: %s"
                           % (side, ", ".join(only_other)))
            failures.append("\n".join(msg))

    if not checked:
        print("no Direct3D backend headers yet")
        return 0

    if failures:
        print("FAILED: the backends do not describe a frame the same way")
        for f in failures:
            print("  " + f)
        return 1

    if outstanding:
        for side, names in sorted(outstanding.items()):
            print("%s is not built in any configuration yet and still owes "
                  "the engine side %d functions:" % (side, len(names)))
            print("  " + ", ".join(names))
        print("the rest of the description matches; this fails once the "
              "backend is switched on in neo/Makefile")
        return 0

    print("the Vulkan and Direct3D backends describe a frame the same way")
    return 0


if __name__ == "__main__":
    sys.exit(main())
