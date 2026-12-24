#!/usr/bin/env python3
"""dxbc.py: the bookkeeping around the Direct3D renderers' shader bytecode.

  dxbc.py srchash <shader> [defines...]   the hash a generated header records
  dxbc.py index [d3d11|d3d12]             write that renderer's index header
  dxbc.py check [d3d11|d3d12]             the committed bytecode is whole and current
  dxbc.py sign <container>                write a container's hash in place

The bytecode is built by compile.sh and committed; nothing here compiles a
shader.  What this does is the part that can be checked anywhere:

  - every program of the Vulkan backend's table (vk_pipeline.c, sources[])
    has its two shaders, so the two backends cannot drift apart in what a
    program number means: the index is generated from that table rather
    than written beside it;
  - each blob is a DXBC container the Direct3D runtime will take: the
    magic, the size it declares, and the checksum, which the runtime
    verifies and refuses a shader over;
  - each blob was made from the GLSL as it is now: a header records the
    hash of its source, its includes and its defines, and a change to any
    of them without a rebuild fails here.
"""
import hashlib
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SHADERS = os.path.join(ROOT, "neo", "renderer", "vk", "shaders")
PIPELINE = os.path.join(ROOT, "neo", "renderer", "vk", "vk_pipeline.c")
BACKEND = os.path.join(ROOT, "neo", "renderer", "vk", "vk_backend.h")
COMPILE = os.path.join(HERE, "compile.sh")


def srchash(shader, defines):
    """The source of a variant: the file, what it includes, its defines."""
    h = hashlib.sha256()
    h.update((" ".join(defines) + "\n").encode())
    seen = []

    def add(name):
        if name in seen:
            return
        seen.append(name)
        with open(os.path.join(SHADERS, name), "rb") as f:
            data = f.read()
        h.update(name.encode() + b"\n" + data)
        for inc in re.findall(rb'^\s*#include\s+"([^"]+)"', data, re.M):
            add(inc.decode())

    add(shader)
    return h.hexdigest()


def variants():
    """compile.sh's table: name -> (file, profile, defines)."""
    text = open(COMPILE).read()
    body = re.search(r'^variants="\n(.*?)\n"$', text, re.S | re.M).group(1)
    out = {}
    for line in body.splitlines():
        f = line.split()
        if f:
            out[f[0]] = (f[1], f[2], f[3:])
    return out


def programs():
    """The Vulkan backend's program table, in its order."""
    text = open(PIPELINE).read()
    body = re.search(r"sources\[VKB_PROGRAM_COUNT\]\s*=\s*\{(.*?)\n\};", text, re.S).group(1)
    return re.findall(r"\{\s*SPV\((\w+)\),\s*SPV\((\w+)\)\s*\}", body)


def program_names():
    text = open(BACKEND).read()
    body = re.search(r"enum vkb_program\s*\{(.*?)VKB_PROGRAM_COUNT", text, re.S).group(1)
    return re.findall(r"^\s*(VKB_PROGRAM_\w+)", body, re.M)


# --- the DXBC container checksum ------------------------------------------
# MD5's transform with its own padding: the bit count goes at the front of
# the last block and (bits >> 2) | 1 at its end.

_S = [7, 12, 17, 22] * 4 + [5, 9, 14, 20] * 4 + [4, 11, 16, 23] * 4 + [6, 10, 15, 21] * 4
_K = [int(abs(__import__("math").sin(i + 1)) * 2 ** 32) & 0xFFFFFFFF for i in range(64)]


def _transform(state, block):
    a, b, c, d = state
    m = struct.unpack("<16I", block)
    for i in range(64):
        if i < 16:
            f, g = (b & c) | (~b & d), i
        elif i < 32:
            f, g = (d & b) | (~d & c), (5 * i + 1) % 16
        elif i < 48:
            f, g = b ^ c ^ d, (3 * i + 5) % 16
        else:
            f, g = c ^ (b | ~d), (7 * i) % 16
        f = (f + a + _K[i] + m[g]) & 0xFFFFFFFF
        a, d, c = d, c, b
        b = (b + ((f << _S[i]) | (f >> (32 - _S[i])))) & 0xFFFFFFFF
    return [(x + y) & 0xFFFFFFFF for x, y in zip(state, (a, b, c, d))]


def dxbc_checksum(blob):
    data = blob[20:]
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    bits = (len(data) * 8) & 0xFFFFFFFF
    full = len(data) // 64
    for i in range(full):
        state = _transform(state, data[i * 64:i * 64 + 64])
    last = data[full * 64:]
    if len(last) >= 56:
        state = _transform(state, last + b"\x80" + b"\0" * (63 - len(last)))
        state = _transform(state, struct.pack("<I", bits) + b"\0" * 56
                           + struct.pack("<I", (bits >> 2) | 1))
    else:
        pad = b"\x80" + b"\0" * (55 - len(last))
        state = _transform(state, struct.pack("<I", bits) + last + pad
                           + struct.pack("<I", (bits >> 2) | 1))
    return struct.pack("<4I", *state)


# --- the generated headers --------------------------------------------------

# What differs between the two renderers' bytecode: where it lives, what its
# symbols are called, and which chunk holds the code.  The DXIL container is
# the DXBC container with other chunks in it, hashed the same way; what
# dxil.dll does when it "signs" one is write that hash.
KINDS = {
    "d3d11": {
        "dir": os.path.join(ROOT, "neo", "renderer", "d3d11", "dxbc"),
        "index": "dxbc_index.h", "sym": "dxbc", "px": "DX11", "tpx": "dx11",
        "present": "DX11_DXBC_PRESENT", "guard": "DX11_DXBC_INDEX_H",
        "code": ("SHEX", "SHDR"), "what": "D3D11 renderer", "compute": False,
    },
    "d3d12": {
        "dir": os.path.join(ROOT, "neo", "renderer", "d3d12", "dxil"),
        "index": "dxil_index.h", "sym": "dxil", "px": "DX12", "tpx": "dx12",
        "present": "DX12_DXIL_PRESENT", "guard": "DX12_DXIL_INDEX_H",
        "code": ("DXIL",), "what": "D3D12 renderer", "compute": True,
    },
    # deko3d's own container, not DXBC: checked by its own header below
    "deko3d": {
        "dir": os.path.join(ROOT, "neo", "renderer", "deko3d", "dksh"),
        "index": "dksh_index.h", "sym": "dksh", "px": "DKO", "tpx": "dko",
        "present": "DKO_DKSH_PRESENT", "guard": "DKO_DKSH_INDEX_H",
        "code": (), "what": "deko3d renderer", "compute": True,
    },
    # and the Switch 2's, for another GPU, under the same names
    "drako3d": {
        "dir": os.path.join(ROOT, "neo", "renderer", "deko3d", "dksh2"),
        "index": "dksh_index.h", "sym": "dksh", "px": "DKO", "tpx": "dko",
        "present": "DKO_DKSH_PRESENT", "guard": "DKO_DKSH_INDEX_H",
        "code": (), "what": "drako3d renderer", "compute": True,
    },
}
OUT = KINDS["d3d11"]["dir"]


def read_header(name, kind="d3d11"):
    path = os.path.join(KINDS[kind]["dir"], name + ".h")
    text = open(path).read()
    src = re.search(r"source-sha256: ([0-9a-f]{64})", text)
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", text.split("{", 1)[1]))
    return (src.group(1) if src else None), data


def chunks(blob):
    n = struct.unpack_from("<I", blob, 28)[0]
    out = {}
    for off in struct.unpack_from("<%dI" % n, blob, 32):
        tag = blob[off:off + 4].decode("latin1")
        size = struct.unpack_from("<I", blob, off + 4)[0]
        out[tag] = blob[off + 8:off + 8 + size]
    return out


def input_semantics(blob):
    """(name, index) of each element of a shader's input signature."""
    c = chunks(blob)
    if "ISG1" in c:
        sig, size, at = c["ISG1"], 32, 4      # a stream number leads each element
    else:
        sig, size, at = c["ISGN"], 24, 0
    count = struct.unpack_from("<I", sig, 0)[0]
    out = []
    for i in range(count):
        name_off, index = struct.unpack_from("<II", sig, 8 + i * size + at)
        end = sig.index(b"\0", name_off)
        out.append((sig[name_off:end].decode(), index))
    return out


def signature(blob, which):
    """(name, index, register, mask) of each element of a shader's input
    ("I") or output ("O") signature."""
    c = chunks(blob)
    if which + "SG1" in c:
        sig, size, at = c[which + "SG1"], 32, 4   # a stream number leads each element
    else:
        sig, size, at = c[which + "SGN"], 24, 0
    count = struct.unpack_from("<I", sig, 0)[0]
    out = []
    for i in range(count):
        name_off, index, _sv, _ct, reg, mask = struct.unpack_from("<5IB", sig, 8 + i * size + at)
        end = sig.index(b"\0", name_off)
        out.append((sig[name_off:end].decode(), index, reg, mask))
    return out


def used_shaders(kind):
    used = []
    for vs, ps in programs():
        for n in (vs, ps):
            if n not in used:
                used.append(n)
    if KINDS[kind]["compute"]:
        used += [n for n, v in variants().items() if v[1] == "cs"
                 and not (kind in ("deko3d", "drako3d") and n.endswith(("_ftz_comp", "_preserve_comp")))]
    return used


def cmd_index(kind):
    k = KINDS[kind]
    progs = programs()
    names = program_names()
    if len(progs) != len(names):
        sys.exit("vk_pipeline.c has %d programs, vk_backend.h names %d" % (len(progs), len(names)))
    used = used_shaders(kind)
    px, tpx, sym = k["px"], k["tpx"], k["sym"]
    with open(os.path.join(k["dir"], k["index"]), "w") as f:
        f.write("""/*
 * %s: the shader bytecode the %s draws with.
 *
 * Made by tools/d3d_shaders/compile.sh (dxbc.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.
 */
#ifndef %s
#define %s

#define %s 1

typedef struct %s_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const unsigned char *ps;
   unsigned             psBytes;
   unsigned char        layout;       /* enum vkb_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} %s_program_source_t;

""" % (k["index"][:-2], k["what"], k["guard"], k["guard"], k["present"], tpx, tpx))
        for n in used:
            f.write('#include "%s.h"\n' % n)
        f.write("\n#define %s_BC(name) %s_##name, (unsigned)sizeof(%s_##name)\n\n" % (px, sym, sym))
        f.write("static const %s_program_source_t %s_program_sources[VKB_PROGRAM_COUNT] =\n{\n" % (tpx, tpx))
        for i, (vs, ps) in enumerate(progs):
            layout = "VKB_VERTEX_SHADOW" if vs == "shadow_vert" else "VKB_VERTEX_DRAWVERT"
            f.write("   { %s_BC(%s), %s_BC(%s), %s, %d }%s /* %s */\n" % (
                px, vs, px, ps, layout, 1 if vs in ("blit_vert", "screen_vert") else 0,
                "," if i + 1 < len(progs) else " ", names[i]))
        f.write("};\n\n#undef %s_BC\n\n#endif\n" % px)
    print("%s: %d programs, %d shaders" % (k["index"], len(progs), len(used)))


def check_dksh(n, blob, profile):
    """A DKSH module: a control section and a code section, each a multiple
    of 256 bytes, the control section a header and one program header."""
    if blob[:4] != b"DKSH" or len(blob) < 24:
        print("FAILED: %s: not a DKSH module" % n)
        return 1
    bad = 0
    header_sz, control_sz, code_sz, programs_off, num_programs = struct.unpack_from("<5I", blob, 4)
    if header_sz != 24 or control_sz % 256 or code_sz % 256 or not code_sz:
        print("FAILED: %s: DKSH header is not one deko3d reads" % n)
        bad += 1
    if control_sz + code_sz != len(blob):
        print("FAILED: %s: module says %d bytes, array has %d" % (n, control_sz + code_sz, len(blob)))
        bad += 1
    if num_programs != 1 or programs_off + 24 > control_sz:
        print("FAILED: %s: %d programs in the module, the renderer loads one" % (n, num_programs))
        bad += 1
    else:
        ptype, entry = struct.unpack_from("<2I", blob, programs_off)
        if ptype != {"vs": 0, "ps": 1, "cs": 5}[profile]:
            print("FAILED: %s: is not a %s" % (n, profile))
            bad += 1
        if entry >= code_sz:
            print("FAILED: %s: entry point outside the code" % n)
            bad += 1
    return bad


def cmd_check(kind):
    k = KINDS[kind]
    index = os.path.join(k["dir"], k["index"])
    if not os.path.exists(index) or ("#define %s 1" % k["present"]) not in open(index).read():
        print("%s bytecode not built yet; nothing to check" % k["what"])
        return 0
    var = variants()
    bad = 0
    used = used_shaders(kind)
    index_text = open(index).read()
    expect = "".join("%s_BC(%s), %s_BC(%s)," % (k["px"], p[0], k["px"], p[1]) for p in programs())
    got = "".join(re.findall(r"%s_BC\(\w+\), %s_BC\(\w+\)," % (k["px"], k["px"]), index_text))
    if expect != got:
        print("FAILED: %s is not vk_pipeline.c's program table; run compile.sh" % k["index"])
        bad += 1
    for n in used:
        try:
            src, blob = read_header(n, kind)
        except OSError:
            print("FAILED: %s: no bytecode" % n)
            bad += 1
            continue
        file, profile, defines = var[n]
        if kind in ("deko3d", "drako3d"):
            bad += check_dksh(n, blob, profile)
            if src != srchash(file, defines):
                print("FAILED: %s: %s or what it includes changed since the bytecode was built; run compile.sh" % (n, file))
                bad += 1
            continue
        if blob[:4] != b"DXBC" or len(blob) < 32:
            print("FAILED: %s: not a DXBC container" % n)
            bad += 1
            continue
        if struct.unpack_from("<I", blob, 24)[0] != len(blob):
            print("FAILED: %s: container says %d bytes, array has %d" % (
                n, struct.unpack_from("<I", blob, 24)[0], len(blob)))
            bad += 1
        if dxbc_checksum(blob) != blob[4:20]:
            print("FAILED: %s: hash does not match; the runtime would refuse it" % n)
            bad += 1
        c = chunks(blob)
        code = None
        for tag in k["code"]:
            code = code or c.get(tag)
        if not code:
            print("FAILED: %s: no %s chunk" % (n, "/".join(k["code"])))
            bad += 1
        else:
            # both begin with the program version: the stage in its top half
            stage = struct.unpack_from("<I", code, 0)[0] >> 16
            if stage != {"ps": 0, "vs": 1, "cs": 5}[profile]:
                print("FAILED: %s: is not a %s" % (n, profile))
                bad += 1
        if profile == "vs":
            # what the input layouts in the draw module declare
            have = 1 if n == "shadow_vert" else 6
            for name, idx in input_semantics(blob):
                if name == "SV_VertexID":
                    continue
                if name != "TEXCOORD" or idx >= have:
                    print("FAILED: %s: reads %s%d, which its input layout does not carry" % (n, name, idx))
                    bad += 1
        if src != srchash(file, defines):
            print("FAILED: %s: %s or what it includes changed since the bytecode was built; run compile.sh" % (n, file))
            bad += 1
    # A pixel shader's inputs are the vertex shader's outputs by register as
    # well as by name.  The runtime refuses a pipeline whose two signatures
    # disagree, or draws with it reading the wrong register, and neither is
    # seen until the program is first drawn with on real Direct3D.  It
    # happens when a pixel shader leaves a varying of its vertex shader
    # unread and reads gl_FragCoord: the position moves up a register.
    if kind not in ("deko3d", "drako3d"):
        seen = []
        for vs, ps in programs():
            if (vs, ps) in seen:
                continue
            seen.append((vs, ps))
            try:
                outs = dict(((nm, ix), (reg, mask)) for nm, ix, reg, mask in signature(read_header(vs, kind)[1], "O"))
                ins = signature(read_header(ps, kind)[1], "I")
            except (OSError, KeyError, struct.error):
                continue
            for nm, ix, reg, mask in ins:
                if (nm, ix) not in outs:
                    if nm.startswith("SV_") and nm != "SV_Position":
                        continue      # made by the rasterizer, not handed over
                    print("FAILED: %s reads %s%d, which %s does not write" % (ps, nm, ix, vs))
                    bad += 1
                elif outs[(nm, ix)][0] != reg or (mask & ~outs[(nm, ix)][1]):
                    print("FAILED: %s reads %s%d in register %d, %s writes it in register %d" % (
                        ps, nm, ix, reg, vs, outs[(nm, ix)][0]))
                    bad += 1
    if not bad:
        print("%d %s shaders: containers whole, %scurrent with the GLSL" % (
            len(used), k["what"].split()[0], "" if kind in ("deko3d", "drako3d") else "hashes good, "))
    return bad


def cmd_sign(path):
    """Write a container's hash in place, as dxil.dll's validator does."""
    blob = bytearray(open(path, "rb").read())
    if blob[:4] != b"DXBC" or struct.unpack_from("<I", blob, 24)[0] != len(blob):
        sys.exit("%s: not a DXBC container" % path)
    blob[4:20] = dxbc_checksum(bytes(blob))
    open(path, "wb").write(blob)


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "srchash":
        print(srchash(sys.argv[2], sys.argv[3:]))
    elif cmd == "index":
        cmd_index(sys.argv[2] if len(sys.argv) > 2 else "d3d11")
    elif cmd == "check":
        kinds = sys.argv[2:] or sorted(KINDS)
        if sum(cmd_check(kind) for kind in kinds):
            sys.exit(1)
    elif cmd == "sign":
        cmd_sign(sys.argv[2])
    else:
        sys.exit(__doc__)
