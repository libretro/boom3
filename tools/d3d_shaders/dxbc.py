#!/usr/bin/env python3
"""dxbc.py: the bookkeeping around the D3D11 renderer's shader bytecode.

  dxbc.py srchash <shader> [defines...]   the hash a generated header records
  dxbc.py index                           write neo/renderer/d3d11/dxbc/dxbc_index.h
  dxbc.py check                           the committed bytecode is whole and current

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
OUT = os.path.join(ROOT, "neo", "renderer", "d3d11", "dxbc")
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

def read_header(name):
    path = os.path.join(OUT, name + ".h")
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
    sig = c.get("ISGN") or c.get("ISG1")
    count = struct.unpack_from("<I", sig, 0)[0]
    out = []
    for i in range(count):
        name_off, index = struct.unpack_from("<II", sig, 8 + i * 24)
        end = sig.index(b"\0", name_off)
        out.append((sig[name_off:end].decode(), index))
    return out


def cmd_index():
    progs = programs()
    names = program_names()
    if len(progs) != len(names):
        sys.exit("vk_pipeline.c has %d programs, vk_backend.h names %d" % (len(progs), len(names)))
    used = []
    for vs, ps in progs:
        for n in (vs, ps):
            if n not in used:
                used.append(n)
    with open(os.path.join(OUT, "dxbc_index.h"), "w") as f:
        f.write("""/*
 * dxbc_index: the shader bytecode the D3D11 renderer draws with.
 *
 * Made by tools/d3d_shaders/compile.sh (dxbc.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.
 */
#ifndef DX11_DXBC_INDEX_H
#define DX11_DXBC_INDEX_H

#define DX11_DXBC_PRESENT 1

typedef struct dx11_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const unsigned char *ps;
   unsigned             psBytes;
   unsigned char        layout;       /* enum vkb_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} dx11_program_source_t;

""")
        for n in used:
            f.write('#include "%s.h"\n' % n)
        f.write("\n#define DX11_BC(name) dxbc_##name, (unsigned)sizeof(dxbc_##name)\n\n")
        f.write("static const dx11_program_source_t dx11_program_sources[VKB_PROGRAM_COUNT] =\n{\n")
        for i, (vs, ps) in enumerate(progs):
            layout = "VKB_VERTEX_SHADOW" if vs == "shadow_vert" else "VKB_VERTEX_DRAWVERT"
            f.write("   { DX11_BC(%s), DX11_BC(%s), %s, %d }%s /* %s */\n" % (
                vs, ps, layout, 1 if vs == "blit_vert" else 0,
                "," if i + 1 < len(progs) else " ", names[i]))
        f.write("};\n\n#undef DX11_BC\n\n#endif\n")
    print("dxbc_index.h: %d programs, %d shaders" % (len(progs), len(used)))


def cmd_check():
    index = os.path.join(OUT, "dxbc_index.h")
    if "#define DX11_DXBC_PRESENT 1" not in open(index).read():
        print("D3D11 bytecode not built yet (placeholder index); nothing to check")
        return
    var = variants()
    bad = 0
    used = []
    for vs, ps in programs():
        for n in (vs, ps):
            if n not in used:
                used.append(n)
    index_text = open(index).read()
    expect = "".join("DX11_BC(%s), DX11_BC(%s)," % p for p in programs())
    got = "".join(re.findall(r"DX11_BC\(\w+\), DX11_BC\(\w+\),", index_text))
    if expect != got:
        print("FAILED: dxbc_index.h is not vk_pipeline.c's program table; run compile.sh")
        bad += 1
    for n in used:
        try:
            src, blob = read_header(n)
        except OSError:
            print("FAILED: %s: no bytecode" % n)
            bad += 1
            continue
        file, profile, defines = var[n]
        if blob[:4] != b"DXBC" or len(blob) < 32:
            print("FAILED: %s: not a DXBC container" % n)
            bad += 1
            continue
        if struct.unpack_from("<I", blob, 24)[0] != len(blob):
            print("FAILED: %s: container says %d bytes, array has %d" % (
                n, struct.unpack_from("<I", blob, 24)[0], len(blob)))
            bad += 1
        if dxbc_checksum(blob) != blob[4:20]:
            print("FAILED: %s: checksum does not match; the runtime would refuse it" % n)
            bad += 1
        c = chunks(blob)
        if not ("SHEX" in c or "SHDR" in c):
            print("FAILED: %s: no shader code chunk" % n)
            bad += 1
        else:
            code = c.get("SHEX") or c.get("SHDR")
            kind = struct.unpack_from("<I", code, 0)[0] >> 16
            if kind != {"ps": 0, "vs": 1}[profile]:
                print("FAILED: %s: is not a %s" % (n, profile))
                bad += 1
        if profile == "vs":
            # what the input layouts in d3d11_draw.c declare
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
    if bad:
        sys.exit(1)
    print("%d D3D11 shaders: containers whole, checksums good, current with the GLSL" % len(used))


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "srchash":
        print(srchash(sys.argv[2], sys.argv[3:]))
    elif cmd == "index":
        cmd_index()
    elif cmd == "check":
        cmd_check()
    else:
        sys.exit(__doc__)
