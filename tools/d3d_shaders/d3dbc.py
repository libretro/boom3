#!/usr/bin/env python3
"""
d3dbc.py: the bookkeeping around the Direct3D 9 renderer's shader bytecode.

  d3dbc.py emit <name> <profile> <code> <hlsl> <reflect.json> <provenance> <built by> <hash>
                                  write one shader's header (compile.sh)
  d3dbc.py index                  write the program table
  d3dbc.py check                  the committed bytecode is whole and current

Direct3D 9 takes shader model 3 bytecode and has no constant buffers: a
shader reads its uniforms from numbered registers, and which register a
uniform landed in is the compiler's choice, recorded in the constant table
(CTAB) it leaves in the bytecode.  The engine fills the same two blocks it
fills for every other backend (vk_backend.h's view and draw blocks), so
what the renderer needs beside each shader is where in those blocks each
register's value lies.  emit reads that out of the CTAB and out of the HLSL
the bytecode was made from - which exists only while compile.sh runs - and
writes it into the shader's header as a table; the texture unit each
sampler register reads is written the same way.

check holds the committed headers to that: the bytecode is a shader of the
model and stage it should be, one Windows takes, made from the GLSL as it is now, every
register its constant table names has a row in the table beside it, and
each program's pixel shader reads only what its vertex shader writes.
"""
import json
import os
import re
import struct
import sys

import dxbc

OUT = os.path.join(dxbc.ROOT, "neo", "renderer", "d3d9", "d3dbc")
INDEX = "d3dbc_index.h"
# what compile.sh adds to a variant's defines for this renderer
DEFINE = "-DD3D9=1"
# The in-place composite reads the frame image as an input attachment,
# which Direct3D 9 has nothing like: its variant is not built, and the
# program is drawn with the plain composite's shader reading a copy of
# the frame image on its first unit.
SKIP = ("hdr_composite_inplace_frag",)
INSTEAD = {"hdr_composite_inplace_frag": "hdr_composite_frag"}
# vk_backend.h: the first texture's binding, after the two blocks
TEX_BINDING = 2

BLOCK_VIEW, BLOCK_DRAW, BLOCK_HALF_PIXEL = 0, 1, 2
BLOCK_NAMES = ("DX9_BLOCK_VIEW", "DX9_BLOCK_DRAW", "DX9_BLOCK_HALF_PIXEL")

VERSION = {"vs": 0xFFFE0300, "ps": 0xFFFF0300}


def tokens(blob):
    return struct.unpack("<%dI" % (len(blob) // 4), blob[:len(blob) // 4 * 4])


def walk(blob):
    """(opcode, operand tokens) of each instruction; a comment comes as
    (0xFFFE, its tokens)."""
    t = tokens(blob)
    i = 1
    while i < len(t):
        op = t[i] & 0xFFFF
        if op == 0xFFFF:
            return
        if op == 0xFFFE:
            n = (t[i] >> 16) & 0x7FFF
        else:
            n = (t[i] >> 24) & 0xF
        yield op, t[i + 1:i + 1 + n]
        i += 1 + n


def ctab(blob):
    """The constant table: (name, register set, register, count)."""
    for op, body in walk(blob):
        if op != 0xFFFE or not body or body[0] != 0x42415443:   # 'CTAB'
            continue
        data = struct.pack("<%dI" % (len(body) - 1), *body[1:])
        _size, _creator, _version, count, info = struct.unpack_from("<5I", data, 0)
        out = []
        for c in range(count):
            name, rset, reg, n = struct.unpack_from("<I3H", data, info + c * 20)
            end = data.index(b"\0", name)
            out.append((data[name:end].decode(), rset, reg, n))
        return out
    return []


def declarations(blob):
    """(register type, register, usage, usage index) of each dcl."""
    out = []
    for op, body in walk(blob):
        if op != 31 or len(body) < 2:
            continue
        usage, dest = body[0], body[1]
        rtype = ((dest >> 28) & 7) | ((dest >> 8) & 0x18)
        out.append((rtype, dest & 0x7FF, usage & 0x1F, (usage >> 16) & 0xF))
    return out


def refused(blob):
    """What Windows refuses the shader for, or None: rules DXVK and Wine
    do not hold it to."""
    for op, body in walk(blob):
        if op == 0xFFFE or op == 81 or op == 48 or op == 47:   # comment, def, defi, defb
            continue
        if op == 31:
            dest = body[1]
            rtype = ((dest >> 28) & 7) | ((dest >> 8) & 0x18)
            if rtype == 17 and dest & 0x7FF == 0 and dest & 0xC0000:
                return "vPos has x and y alone"
            continue
        reads, relative = {2: set(), 1: set()}, False
        for i, t in enumerate(body):
            if relative:                      # the address of the one before
                relative = False
                continue
            relative = bool(t & 0x2000)
            rtype = ((t >> 28) & 7) | ((t >> 8) & 0x18)
            if i and rtype in reads:
                reads[rtype].add(t & 0x7FF)
        if len(reads[2]) > 1:
            return "one instruction reads constants %s" % ", ".join("c%d" % r for r in sorted(reads[2]))
        if len(reads[1]) > 1:
            return "one instruction reads inputs %s" % ", ".join("v%d" % r for r in sorted(reads[1]))
    return None


def hlsl_members(text):
    """cbuffer members of spirv-cross's HLSL: name -> (block, first vec4)."""
    out = {}
    for m in re.finditer(r"cbuffer\s+\w+\s*:\s*register\(b(\d+)\)\s*\{(.*?)\};", text, re.S):
        block = int(m.group(1))
        for name, c in re.findall(r"(\w+)(?:\[\d+\])?\s*:\s*packoffset\(c(\d+)\)", m.group(2)):
            out[name] = (block, int(c))
    return out


def cmd_emit(name, profile, code_path, hlsl_path, reflect_path, provenance, built_by, srchash):
    blob = open(code_path, "rb").read()
    members = hlsl_members(open(hlsl_path).read())
    reflect = json.load(open(reflect_path))
    units = dict((t["name"], t["binding"] - TEX_BINDING) for t in reflect.get("textures", []))

    constants, samplers = [], {}
    for cname, rset, reg, count in ctab(blob):
        if rset == 3:
            if cname not in units:
                sys.exit("%s: sampler %s is in no binding of the SPIR-V" % (name, cname))
            samplers[reg] = units[cname]
        elif rset == 2:
            if cname == "gl_HalfPixel":
                constants.append((reg, BLOCK_HALF_PIXEL, 0, 1))
            elif cname in members:
                block, first = members[cname]
                if block not in (BLOCK_VIEW, BLOCK_DRAW):
                    sys.exit("%s: %s is in block %d, the renderer fills two" % (name, cname, block))
                constants.append((reg, block, first, count))
            else:
                sys.exit("%s: constant %s is in neither block" % (name, cname))
        else:
            sys.exit("%s: %s is a bool or integer constant, the renderer sets floats" % (name, cname))
    constants.sort()

    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, name + ".h"), "w") as f:
        f.write("/* %s - made by tools/d3d_shaders/compile.sh, do not edit\n" % provenance)
        f.write(" * built by: %s\n * source-sha256: %s\n */\n" % (built_by, srchash))
        f.write("static const unsigned char d3dbc_%s[] = {\n" % name)
        for i in range(0, len(blob), 16):
            f.write(" " + " ".join("0x%02x," % b for b in blob[i:i + 16]) + "\n")
        f.write("};\n")
        # register, block, first float4 in the block, float4s
        f.write("static const dx9_shader_constant_t d3dbc_%s_constants[] = {\n" % name)
        for reg, block, first, count in constants:
            f.write("   { %d, %s, %d, %d },\n" % (reg, BLOCK_NAMES[block], first, count))
        f.write("   { 0, 0, 0, 0 }\n};\n")
        # the texture unit each sampler register reads, 255 for none
        n = max(samplers) + 1 if samplers else 0
        f.write("static const unsigned char d3dbc_%s_units[] = { %s };\n" % (
            name, ", ".join(str(samplers.get(i, 255)) for i in range(n)) or "255"))
        f.write("static const dx9_shader_source_t d3dbc_%s_source = {\n" % name)
        f.write("   d3dbc_%s, (unsigned)sizeof(d3dbc_%s), d3dbc_%s_constants, %d, d3dbc_%s_units, %d\n};\n" % (
            name, name, name, len(constants), name, n))


def used_shaders():
    used = []
    for vs, ps in dxbc.programs():
        for n in (vs, ps):
            if n not in used and n not in SKIP:
                used.append(n)
    return used


def cmd_index():
    progs = dxbc.programs()
    names = dxbc.program_names()
    if len(progs) != len(names):
        sys.exit("vk_pipeline.c has %d programs, vk_backend.h names %d" % (len(progs), len(names)))
    used = used_shaders()
    with open(os.path.join(OUT, INDEX), "w") as f:
        f.write("""/*
 * d3dbc_index: the shader bytecode the Direct3D 9 renderer draws with.
 *
 * Made by tools/d3d_shaders/compile.sh (d3dbc.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.
 *
 * Shader model 3 has no constant buffers.  Beside each shader is where the
 * value of each constant register it reads lies in the blocks the engine
 * fills (vk_backend.h), and the texture unit each sampler register reads.
 */
#ifndef DX9_D3DBC_INDEX_H
#define DX9_D3DBC_INDEX_H

#define DX9_D3DBC_PRESENT 1

enum
{
   DX9_BLOCK_VIEW = 0,     /* the view's block */
   DX9_BLOCK_DRAW,         /* the draw's block: vkb_draw_block_t, or the display transform's */
   DX9_BLOCK_HALF_PIXEL    /* 1 / the target's size: Direct3D 9's pixel centres */
};

typedef struct dx9_shader_constant
{
   unsigned short reg;      /* the first constant register */
   unsigned char  block;
   unsigned char  first;    /* the first float4 of the block that goes there */
   unsigned char  count;    /* float4s */
} dx9_shader_constant_t;

typedef struct dx9_shader_source
{
   const unsigned char         *code;
   unsigned                     bytes;
   const dx9_shader_constant_t *constants;
   unsigned char                numConstants;
   const unsigned char         *units;       /* by sampler register; 255 reads nothing */
   unsigned char                numSamplers;
} dx9_shader_source_t;

typedef struct dx9_program_source
{
   const dx9_shader_source_t *vs;
   const dx9_shader_source_t *ps;
   unsigned char              layout;       /* enum vkb_vertex_layout */
   unsigned char              fullscreen;   /* a triangle of three corners, no geometry */
   unsigned char              inplace;      /* unit 0 is the copy of the frame image */
} dx9_program_source_t;

""")
        for n in used:
            f.write('#include "%s.h"\n' % n)
        f.write("\nstatic const dx9_program_source_t dx9_program_sources[VKB_PROGRAM_COUNT] =\n{\n")
        for i, (vs, ps) in enumerate(progs):
            layout = "VKB_VERTEX_SHADOW" if vs == "shadow_vert" else "VKB_VERTEX_DRAWVERT"
            row = "{ &d3dbc_%s_source, &d3dbc_%s_source, %s, %d, %d }" % (
                vs, INSTEAD.get(ps, ps), layout,
                1 if vs in ("blit_vert", "screen_vert") else 0, 1 if ps in INSTEAD else 0)
            f.write("   %s%s /* %s */\n" % (row, "," if i + 1 < len(progs) else " ", names[i]))
        f.write("};\n\n#endif\n")
    print("%s: %d programs, %d shaders" % (INDEX, len(progs), len(used)))


def read_header(name):
    text = open(os.path.join(OUT, name + ".h")).read()
    src = re.search(r"source-sha256: ([0-9a-f]{64})", text)
    body = text.split("{", 1)[1].split("};", 1)[0]
    data = bytes(int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", body))
    rows = re.findall(r"\{ (\d+), (DX9_BLOCK_\w+), (\d+), (\d+) \}", text)
    table = [(int(r), BLOCK_NAMES.index(b), int(f), int(c)) for r, b, f, c in rows]
    units = re.search(r"_units\[\] = \{ ([^}]*) \}", text).group(1)
    return (src.group(1) if src else None), data, table, [int(u) for u in units.split(",")]


def cmd_check():
    index = os.path.join(OUT, INDEX)
    if not os.path.exists(index):
        print("Direct3D 9 renderer bytecode not built yet; nothing to check")
        return 0
    var = dxbc.variants()
    bad = 0
    blobs = {}
    used = used_shaders()
    for n in used:
        path = os.path.join(OUT, n + ".h")
        if not os.path.exists(path):
            print("FAILED: %s.h is missing (run tools/d3d_shaders/compile.sh)" % n)
            bad += 1
            continue
        srchash, blob, table, units = read_header(n)
        blobs[n] = blob
        shader, profile, defines = var[n]
        t = tokens(blob)
        if len(blob) % 4 or len(t) < 2 or t[0] != VERSION[profile] or t[-1] != 0x0000FFFF:
            print("FAILED: %s is not a whole %s_3_0 shader" % (n, profile))
            bad += 1
            continue
        why = refused(blob)
        if why:
            print("FAILED: Windows makes no shader of %s: %s" % (n, why))
            bad += 1
        if srchash != dxbc.srchash(shader, defines + [DEFINE]):
            print("FAILED: %s was built from an older %s (run tools/d3d_shaders/compile.sh)" % (n, shader))
            bad += 1
        # every register the bytecode's own table names is filled or bound
        rows = dict((r, c) for r, _b, _f, c in table)
        for cname, rset, reg, count in ctab(blob):
            if rset == 2 and rows.get(reg) != count:
                print("FAILED: %s: nothing fills c%d (%s)" % (n, reg, cname))
                bad += 1
            elif rset == 3 and (reg >= len(units) or units[reg] == 255):
                print("FAILED: %s: no texture unit for s%d (%s)" % (n, reg, cname))
                bad += 1
            elif rset not in (2, 3):
                print("FAILED: %s: %s is a bool or integer constant" % (n, cname))
                bad += 1
    # A pixel shader input is matched to a vertex shader output by its
    # semantic: one the vertex shader does not write reads nothing defined.
    for (vs, ps), pname in zip(dxbc.programs(), dxbc.program_names()):
        ps = INSTEAD.get(ps, ps)
        if vs not in blobs or ps not in blobs:
            continue
        outs = set((u, i) for rt, _r, u, i in declarations(blobs[vs]) if rt == 6)
        for rt, _r, u, i in declarations(blobs[ps]):
            if rt == 1 and (u, i) not in outs:
                print("FAILED: %s: %s reads usage %d index %d, which %s does not write" % (pname, ps, u, i, vs))
                bad += 1
    stale = [f for f in sorted(os.listdir(OUT))
             if f.endswith(".h") and f != INDEX and f[:-2] not in used]
    for f in stale:
        print("FAILED: %s is not a shader of any program" % f)
        bad += 1
    if not bad:
        print("Direct3D 9 renderer: %d shaders, each a whole shader model 3 module made from the "
              "current GLSL, its registers all filled" % len(used))
    return bad


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "emit" and len(sys.argv) == 10:
        cmd_emit(*sys.argv[2:])
    elif cmd == "index":
        cmd_index()
    elif cmd == "check":
        sys.exit(1 if cmd_check() else 0)
    else:
        sys.exit(__doc__)
