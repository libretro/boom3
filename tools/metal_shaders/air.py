#!/usr/bin/env python3
"""air.py: the AIR the Metal renderer carries, as a table and as a check.

  air.py index     write neo/renderer/metal/air/air_index.h
  air.py check     the headers are whole, current with the GLSL, and fit
                   one another

The index is made from the Vulkan backend's program table (vk_pipeline.c,
sources[]) in its order, as the Direct3D ones are, so a program number
means the same shaders under every backend.

The check takes each library apart as Metal does: the container's sizes,
the one function in it by its name and stage, and the hash of its bitcode.
A fragment function's varyings have to be ones its vertex function writes,
of the same type: Metal refuses a pipeline state otherwise, and that is
not seen before a Mac makes one.  Whether Apple's Metal takes the AIR
itself only a Mac shows (.github/workflows/metal.yml).
"""

import hashlib
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "d3d_shaders"))
import dxbc  # noqa: E402  the variants, the program table and the source hash

OUT = os.path.join(dxbc.ROOT, "neo", "renderer", "metal", "air")
INDEX = os.path.join(OUT, "air_index.h")
# the fullscreen programs take their triangle from the vertex index
FULLSCREEN = ("blit_vert", "screen_vert")
PLATFORMS = (("iOS and tvOS", 0x0001), ("macOS", 0x8001))


def used():
    out = []
    for vs, fs in dxbc.programs():
        for n in (vs, fs):
            if n not in out:
                out.append(n)
    return out


def cmd_index():
    progs = dxbc.programs()
    names = dxbc.program_names()
    with open(INDEX, "w") as f:
        f.write("""/*
 * air_index: the shaders the Metal renderer draws with, as AIR.
 *
 * Made by tools/metal_shaders/compile.sh (air.py index), do not edit.  The
 * table is the Vulkan backend's program table (vk_pipeline.c, sources[])
 * read in its order, so a program number means the same shaders under
 * either backend.  Each header has its library twice: for iOS and tvOS,
 * and for macOS.
 */
#ifndef MTL_AIR_INDEX_H
#define MTL_AIR_INDEX_H

#define MTL_AIR_PRESENT 1

typedef struct mtl_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const char          *vsName;       /* the function in its library */
   const unsigned char *fs;
   unsigned             fsBytes;
   const char          *fsName;
   unsigned char        layout;       /* enum vkb_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} mtl_program_source_t;

""")
        for n in used():
            f.write('#include "%s.h"\n' % n)
        f.write("\n#define MTL_AIR(name) air_##name, (unsigned)sizeof(air_##name), #name\n\n")
        f.write("static const mtl_program_source_t mtl_program_sources[VKB_PROGRAM_COUNT] =\n{\n")
        for i, (vs, fs) in enumerate(progs):
            f.write("   { MTL_AIR(%s), MTL_AIR(%s), %s, %d }%s /* %s */\n" % (
                vs, fs, "VKB_VERTEX_SHADOW" if vs == "shadow_vert" else "VKB_VERTEX_DRAWVERT",
                1 if vs in FULLSCREEN else 0, "," if i + 1 < len(progs) else " ", names[i]))
        f.write("};\n\n#undef MTL_AIR\n\n#endif\n")
    print("air_index.h: %d programs, %d shaders" % (len(progs), len(used())))


def read_header(name):
    """(source hash, {location: type}, [library of each platform])"""
    text = open(os.path.join(OUT, name + ".h")).read()
    src = re.search(r"source-sha256: (\w+)", text)
    var = re.search(r"varyings:(.*)", text)
    if "#else" not in text or "#endif" not in text or not src or not var:
        raise ValueError("not a header of gen_air.py's")
    parts = (text[:text.index("#else")], text[text.index("#else"):])
    libs = [bytes(int(b, 16) for b in re.findall(r"0x([0-9a-f]{2}),", p)) for p in parts]
    varyings = dict((int(a), b) for a, b in re.findall(r"(\d+):(\w+)", var.group(1)))
    return src.group(1), varyings, libs


def tags(data):
    at, out = 0, {}
    while data[at:at + 4] != b"ENDT":
        size = struct.unpack_from("<H", data, at + 4)[0]
        out[data[at:at + 4]] = data[at + 6:at + 6 + size]
        at += 6 + size
        if at >= len(data):
            raise ValueError("a tag list with no end")
    return out


def check_library(lib, name, stage, platform):
    """What is wrong with a library, or nothing"""
    if lib[:4] != b"MTLB":
        return "not a Metal library"
    if struct.unpack_from("<H", lib, 4)[0] != platform:
        return "for another platform"
    size, entries, entries_size, public, public_size, private, private_size, \
        code, code_size = struct.unpack_from("<9Q", lib, 16)
    if size != len(lib) or code + code_size != size:
        return "the container's sizes do not add up"
    if struct.unpack_from("<I", lib, entries)[0] != 1:
        return "more than one function"
    length = struct.unpack_from("<I", lib, entries + 4)[0]
    entry = tags(lib[entries + 8:entries + 4 + length])
    if entry[b"NAME"].rstrip(b"\0").decode() != name:
        return "its function is not " + name
    if entry[b"TYPE"][0] != stage:
        return "its function is of the other stage"
    offsets = struct.unpack("<3Q", entry[b"OFFT"])
    length = struct.unpack("<Q", entry[b"MDSZ"])[0]
    bitcode = lib[code + offsets[2]:code + offsets[2] + length]
    if code + offsets[2] + length > size:
        return "the bitcode runs past the library"
    if hashlib.sha256(bitcode).digest() != entry[b"HASH"]:
        return "the bitcode is not what its hash says: Metal would refuse it"
    if bitcode[:4] != b"\xde\xc0\x17\x0b":
        return "no wrapped bitcode"
    return None


def cmd_check():
    if not os.path.exists(INDEX):
        print("FAILED: no air_index.h; run tools/metal_shaders/compile.sh")
        return 1
    var = dxbc.variants()
    bad = 0
    progs = dxbc.programs()
    text = open(INDEX).read()
    expect = "".join("MTL_AIR(%s), MTL_AIR(%s)," % p for p in progs)
    got = "".join(re.findall(r"MTL_AIR\(\w+\), MTL_AIR\(\w+\),", text))
    if expect != got:
        print("FAILED: air_index.h is not vk_pipeline.c's program table; run compile.sh")
        bad += 1
    headers = {}
    for n in used():
        file, profile, defines = var[n]
        try:
            src, varyings, libs = read_header(n)
        except (OSError, ValueError) as e:
            print("FAILED: %s: %s" % (n, e))
            bad += 1
            continue
        headers[n] = varyings
        for lib, (what, platform) in zip(libs, PLATFORMS):
            try:
                why = check_library(lib, n, {"vs": 0, "ps": 1}[profile], platform)
            except (KeyError, ValueError, struct.error) as e:
                why = "cannot be taken apart (%s)" % e
            if why:
                print("FAILED: %s, %s: %s" % (n, what, why))
                bad += 1
        if src != dxbc.srchash(file, defines):
            print("FAILED: %s: %s or what it includes changed since the AIR was built; run compile.sh" % (n, file))
            bad += 1
    seen = []
    for vs, fs in progs:
        if (vs, fs) in seen or vs not in headers or fs not in headers:
            continue
        seen.append((vs, fs))
        for location, kind in sorted(headers[fs].items()):
            if headers[vs].get(location) != kind:
                print("FAILED: %s reads a %s at location %d, %s writes %s there" % (
                    fs, kind, location, vs, headers[vs].get(location, "nothing")))
                bad += 1
    stray = []
    for top in (HERE, os.path.join(dxbc.ROOT, "neo", "renderer", "metal")):
        for path, _dirs, files in os.walk(top):
            stray += [os.path.join(path, f) for f in files
                      if f.endswith((".metal", ".metallib", ".air", ".ll", ".hlsl"))]
    for path in stray:
        print("FAILED: %s: the tree carries the AIR as headers and no shader source" % path)
        bad += 1
    if not bad:
        print("%d AIR shaders: containers whole, hashes good, current with the GLSL, "
              "%d programs' stages agree" % (len(headers), len(seen)))
    return bad


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "index":
        cmd_index()
    elif cmd == "check":
        sys.exit(1 if cmd_check() else 0)
    else:
        sys.exit(__doc__)
