#!/usr/bin/env python3
"""gen_air.py: one of the Metal renderer's shaders as AIR.

   OPT=<opt of LLVM 3.5> gen_air.py <name> <source hash> <in.spv> <out.h>

compile.sh runs it. There is no Metal source: the SPIR-V of the GLSL the
Vulkan renderer draws with (neo/renderer/vk/shaders) is translated to AIR,
the Apple Intermediate Representation, which is LLVM IR with functions and
metadata of Apple's, and that is put in the .metallib container Metal
loads. It is the AIR of Metal 1.1, for macOS 10.11, iOS 9 and tvOS 9 and
later; a system takes the AIR of every one before it. The header has the
library twice, for iOS and tvOS and for macOS.

OPT names the opt of LLVM 3.5: Apple's bitcode was of that age then, and
what a later LLVM writes such a system cannot read. From
https://github.com/llvm/llvm-project, tag llvmorg-3.5.2, with a compiler
of today:

   cmake llvm -DCMAKE_BUILD_TYPE=Release -DLLVM_TARGETS_TO_BUILD= \\
      -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \\
      -DCMAKE_CXX_FLAGS="-std=c++11 -w -fpermissive -include cstdint" \\
      -DCMAKE_CXX_FLAGS_RELEASE="-O0 -DNDEBUG"
   make opt

Not optimized: GCC 13 and clang 18 make of that source at -O2 an opt that
no longer folds constants (60.5 - 1280.0 stays an expression), and
main() below refuses one that does not.

The SPIR-V has to be one function (spirv-opt --merge-return
--inline-entry-points-exhaustive). KEEP=<dir> keeps the IR and the
libraries there, to read.

Where the shader's resources go in neo/renderer/metal: a uniform block is
the buffer of its binding and one (the view's is buffer 1 and the draw's
buffer 2, in both stages; buffer 0 is the vertices), and a texture and its
sampler have the number of their binding, 2 to 7. The frame image that the
display transform reads in place is a texture too, at 8, read at the
fragment's own pixel. A function names only what it goes to, so Metal asks
for nothing else to be bound. Varyings are named by their location.

What it calls of Metal's, beyond what libretro-prboom's shaders do (dot,
mix, fast_pow, fast_exp, fast_sqrt, sample_texture_2d, read_texture_2d,
discard_fragment): air.fast_sin, air.fast_cos, air.fast_log,
air.fast_atan2 and air.sample_texture_cube, and a fragment function that
returns a depth beside its colour (air.depth). Everything else GLSL has is
made of those and of LLVM's own instructions.
"""

import hashlib
import math
import os
import re
import struct
import subprocess
import sys

# Name, triple, SDK version and the container's platform. Apple's compiler
# makes tvOS 9 the same as iOS 9.
TARGETS = (
    ("ios",   "air64-apple-ios9.0.0",      (14, 2), 0x0001),
    ("macos", "air64-apple-macosx10.11.0", (11, 1), 0x8001),
)

BUFFER_FIRST = 1             # a block of binding 0 is buffer 1

LAYOUT = ("e-p:64:64:64-i1:8:8-i8:8:8-i16:16:16-i32:32:32-i64:64:64"
          "-f32:32:32-f64:64:64-v16:16:16-v24:32:32-v32:32:32-v48:64:64"
          "-v64:64:64-v96:128:128-v128:128:128-v192:256:256-v256:256:256"
          "-v512:512:512-v1024:1024:1024-n8:16:32")

FUNCTION_ATTRS = (
    '"correctly-rounded-divide-sqrt-fp-math"="false" '
    '"disable-tail-calls"="false" "less-precise-fpmad"="false" '
    '"no-infs-fp-math"="true" "no-jump-tables"="false" '
    '"no-nans-fp-math"="true" "no-signed-zeros-fp-math"="true" '
    '"no-trapping-math"="true" "stack-protector-buffer-size"="8" '
    '"unsafe-fp-math"="true" "use-soft-float"="false"')

TEXTURE = "%struct._texture_2d_t addrspace(1)*"
TEXTURE_CUBE = "%struct._texture_cube_t addrspace(1)*"
SAMPLER = "%struct._sampler_t addrspace(2)*"
# texture, sampler, where, whether an offset follows, the offset, whether
# the last is a level and not a bias, the level or the bias
SAMPLE  = ("<4 x float> @air.sample_texture_2d.v4f32(%s nocapture readonly%s, "
           "%s nocapture readonly%s, <2 x float>%s, i1%s, <2 x i32>%s, i1%s, "
           "float%s)")
# texture, sampler, where, whether the last is a level and not a bias, it
SAMPLE_CUBE = ("<4 x float> @air.sample_texture_cube.v4f32(%s nocapture "
               "readonly%s, %s nocapture readonly%s, <3 x float>%s, i1%s, "
               "float%s)")
READ    = ("<4 x float> @air.read_texture_2d.v4f32(%s nocapture readonly%s, "
           "<2 x i32>%s, i32%s)")


def fail(why):
    sys.exit("gen_air.py: " + why)


def floatstr(value):
    """A float's number as LLVM writes it: the double it is exactly"""
    value = struct.unpack("<f", struct.pack("<f", value))[0]
    return "0x%016X" % struct.unpack("<Q", struct.pack("<d", value))


# ---- SPIR-V, as much of it as the shaders have ---------------------------

class Type:
    def __init__(self, kind, elem=None, count=0, members=(), dim=None):
        self.kind    = kind      # void bool int float vector matrix array struct ...
        self.elem    = elem
        self.count   = count     # a struct's is its id
        self.members = members
        self.dim     = dim       # an image's: 1 2D, 3 cube, 6 the pass's own

    def ir(self):
        if self.kind == "float":
            return "float"
        if self.kind == "int":
            return "i32"
        if self.kind == "bool":
            return "i1"
        if self.kind == "vector":
            return "<%d x %s>" % (self.count, self.elem.ir())
        if self.kind in ("matrix", "array"):
            return "[%d x %s]" % (self.count, self.elem.ir())
        if self.kind == "struct":
            return "%%b%d" % self.count
        fail("no type for " + self.kind)

    def msl(self):
        if self.kind == "vector":
            return self.elem.msl() + str(self.count)
        if self.kind == "matrix":
            return "%s%dx%d" % (self.elem.elem.msl(), self.count,
                                self.elem.count)
        if self.kind == "array":
            return self.elem.msl()
        return self.kind

    def size(self):
        """in a uniform block (std140, as far as the blocks go)"""
        if self.kind == "vector":
            return 16 if self.count > 2 else 4 * self.count
        if self.kind in ("matrix", "array"):
            return self.count * ((self.elem.size() + 15) // 16 * 16)
        return 4

    def align(self):
        if self.kind == "bool":
            return 1
        return 16 if self.kind == "vector" and self.count > 2 else \
            8 if self.kind == "vector" else 4

    def leaf(self):
        return self.kind in ("float", "int", "bool", "vector")

    def children(self):
        if self.kind in ("matrix", "array"):
            return [self.elem] * self.count
        if self.kind == "struct":
            return list(self.members)
        fail("nothing inside " + self.kind)

    def mangled(self):
        return ("Dv%d_f" % self.count) if self.kind == "vector" else "f"


class Shader:
    """One entry point in LLVM IR."""

    INPUT, OUTPUT, UNIFORM, FUNCTION, CONSTANT = 1, 3, 2, 7, 0
    POSITION, VERTEX_INDEX, FRAG_COORD, FRAG_DEPTH = 0, 42, 15, 22
    CUBE, SUBPASS = 3, 6

    def __init__(self, words, name):
        self.entry     = name
        self.names     = {}
        self.members   = {}
        self.decorate  = {}
        self.offsets   = {}
        self.types     = {}
        self.values    = {}      # id: (type, text), a list of texts for what has parts
        self.constants = {}      # id: the number, for an index
        self.pointers  = {}      # id: (kind, type, where)
        self.variables = []
        self.used      = set()   # the variables the function goes to
        self.locals    = []
        self.inits     = []
        self.body      = []
        self.phis      = []      # (line, type, [(id, label)])
        self.declares  = {}
        self.temps     = 0
        self.model     = None
        self.functions = 0
        self.own_coord = False   # a position of the fragment that GLSL did not ask for
        self.parse(words)

    # -- emitting --

    def temp(self):
        self.temps += 1
        return "%%t%d" % self.temps

    def emit(self, text):
        self.body.append("  " + text)

    def value(self, text):
        name = self.temp()
        self.emit("%s = %s" % (name, text))
        return name

    def call(self, function, result, args):
        """args: (type, text)"""
        self.declares[function] = "declare %s @%s(%s) #1" % (
            result, function, ", ".join(a[0] for a in args))
        return self.value("call %s @%s(%s) #1" % (
            result, function, ", ".join("%s %s" % a for a in args)))

    def splat(self, kind, scalar):
        if kind.kind != "vector":
            return scalar
        one = self.value("insertelement %s undef, %s %s, i32 0"
                         % (kind.ir(), kind.elem.ir(), scalar))
        return self.value("shufflevector %s %s, %s undef, <%d x i32> "
                          "zeroinitializer"
                          % (kind.ir(), one, kind.ir(), kind.count))

    def op(self, name, kind, a, b):
        return self.value("%s fast %s %s, %s" % (name, kind.ir(), a, b))

    @staticmethod
    def flags(kind):
        return "<%d x i1>" % kind.count if kind.kind == "vector" else "i1"

    def choose(self, test, kind, a, b, yes, no):
        """yes where a `test` b, else no"""
        which = self.value("fcmp %s %s %s, %s" % (test, kind.ir(), a, b))
        return self.value("select %s %s, %s %s, %s %s"
                          % (self.flags(kind), which, kind.ir(), yes,
                             kind.ir(), no))

    def pick(self, test, kind, a, b):
        """a where a `test` b, else b: what min and max are"""
        return self.choose(test, kind, a, b, a, b)

    def zero(self, kind, value=0.0):
        text = floatstr(value)
        if kind.kind == "vector":
            return "<" + ", ".join(["float " + text] * kind.count) + ">"
        return text

    def dot(self, kind, a, b):
        if kind.kind != "vector":
            return self.op("fmul", kind, a, b)
        return self.call("air.dot.v%df32" % kind.count, "float",
                         ((kind.ir(), a), (kind.ir(), b)))

    def floor(self, kind, x):
        """Through an integer, which is all the shaders ask of it: what
        they floor is a coordinate or an angle, never past 2^31."""
        whole = "<%d x i32>" % kind.count if kind.kind == "vector" else "i32"
        cut   = self.value("fptosi %s %s to %s" % (kind.ir(), x, whole))
        back  = self.value("sitofp %s %s to %s" % (whole, cut, kind.ir()))
        return self.choose("ogt", kind, back, x,
                           self.op("fsub", kind, back, self.zero(kind, 1.0)),
                           back)

    # -- reading --

    def parse(self, words):
        if words[0] != 0x07230203:
            fail("not SPIR-V")
        at = 5
        while at < len(words):
            count = words[at] >> 16
            self.instruction(words[at] & 0xffff, words[at + 1:at + count])
            at += count

    @staticmethod
    def string(words):
        data = struct.pack("<%dI" % len(words), *words)
        return data[:data.index(b"\0")].decode()

    def const(self, ident):
        if ident not in self.constants:
            fail("an index that is not a constant")
        return self.constants[ident]

    def instruction(self, code, w):
        handler = getattr(self, "op_%d" % code, None)
        if handler:
            handler(w)
        # Capability, ExtInstImport, MemoryModel, ExecutionMode, Source,
        # SourceExtension, FunctionEnd, SelectionMerge, LoopMerge
        elif code not in (17, 11, 14, 16, 3, 4, 56, 247, 246):
            fail("SPIR-V instruction %d is not translated" % code)

    def op_15(self, w):          # EntryPoint
        self.model = {0: "vertex", 4: "fragment"}[w[0]]

    def op_5(self, w):           # Name
        self.names[w[0]] = self.string(w[1:])

    def op_6(self, w):           # MemberName
        self.members[w[0], w[1]] = self.string(w[2:])

    def op_71(self, w):          # Decorate
        self.decorate[w[0], w[1]] = w[2] if len(w) > 2 else True

    def op_72(self, w):          # MemberDecorate
        if w[2] == 35:
            self.offsets[w[0], w[1]] = w[3]
        if w[2] == 11 and w[3] == self.POSITION:
            self.decorate[w[0], "position"] = w[1]

    def op_19(self, w):
        self.types[w[0]] = Type("void")

    def op_20(self, w):
        self.types[w[0]] = Type("bool")

    def op_21(self, w):
        self.types[w[0]] = Type("int")

    def op_22(self, w):
        self.types[w[0]] = Type("float")

    def op_23(self, w):
        self.types[w[0]] = Type("vector", self.types[w[1]], w[2])

    def op_24(self, w):
        self.types[w[0]] = Type("matrix", self.types[w[1]], w[2])

    def op_25(self, w):
        if w[2] not in (1, self.CUBE, self.SUBPASS) or w[4] or w[5]:
            fail("an image that is not 2D, a cube or the pass's own")
        self.types[w[0]] = Type("image", dim=w[2])

    def op_27(self, w):
        self.types[w[0]] = Type("sampled", self.types[w[1]],
                                dim=self.types[w[1]].dim)

    def op_28(self, w):
        self.types[w[0]] = Type("array", self.types[w[1]], self.const(w[2]))

    def op_30(self, w):
        self.types[w[0]] = Type("struct", None, w[0],
                                [self.types[t] for t in w[1:]])

    def op_32(self, w):
        self.types[w[0]] = Type("pointer", self.types[w[2]], w[1])

    def op_33(self, w):
        self.types[w[0]] = Type("function")

    def op_41(self, w):          # ConstantTrue
        self.values[w[1]] = (self.types[w[0]], "true")

    def op_42(self, w):          # ConstantFalse
        self.values[w[1]] = (self.types[w[0]], "false")

    def op_43(self, w):          # Constant
        kind = self.types[w[0]]
        if kind.kind == "int":
            number = w[2] - (1 << 32) if w[2] >> 31 else w[2]
            self.constants[w[1]] = number
            text = str(number)
        else:
            text = floatstr(struct.unpack("<f", struct.pack("<I", w[2]))[0])
        self.values[w[1]] = (kind, text)

    def op_44(self, w):          # ConstantComposite
        kind = self.types[w[0]]
        if kind.leaf():
            self.values[w[1]] = (kind, "<" + ", ".join(
                "%s %s" % (kind.elem.ir(), self.values[v][1]) for v in w[2:])
                + ">")
        else:
            self.values[w[1]] = (kind, [self.values[v][1] for v in w[2:]])

    def null(self, kind):
        if kind.leaf():
            return "zeroinitializer" if kind.kind == "vector" else \
                {"float": floatstr(0.0), "int": "0", "bool": "false"}[kind.kind]
        return [self.null(c) for c in kind.children()]

    def op_46(self, w):          # ConstantNull
        self.values[w[1]] = (self.types[w[0]], self.null(self.types[w[0]]))

    def op_1(self, w):           # Undef
        kind = self.types[w[0]]
        self.values[w[1]] = (kind, self.null(kind))

    # -- variables: each is memory, which LLVM then does away with --

    def op_54(self, w):          # Function
        self.functions += 1
        if self.functions > 1:
            fail("more than one function: inline the SPIR-V first")

    def slot(self, kind, name):
        """Memory for a variable: one place for each part of it that is a
        number or a vector"""
        if kind.leaf():
            self.locals.append("  %s = alloca %s, align %d"
                               % (name, kind.ir(), max(kind.align(), 4)))
            return name
        return [self.slot(c, "%s_%d" % (name, i))
                for i, c in enumerate(kind.children())]

    def op_59(self, w):          # Variable
        kind    = self.types[w[0]].elem
        ident   = w[1]
        storage = w[2]
        name    = self.names.get(ident, "v%d" % ident)
        if storage == self.FUNCTION:
            tree = self.slot(kind, "%%v%d" % ident)
            self.pointers[ident] = ("slot", kind, tree)
            if len(w) > 3:
                self.inits.append((kind, tree, self.values[w[3]][1]))
            return
        self.variables.append((ident, storage, kind, name))
        if storage == self.OUTPUT and kind.kind == "struct":
            self.pointers[ident] = ("block", kind, "%%out%d" % ident)
        elif storage == self.OUTPUT:
            self.pointers[ident] = ("slot", kind, "%%out%d" % ident)
        elif storage == self.INPUT:
            self.pointers[ident] = ("slot", kind, "%%in%d" % ident)
        elif storage == self.CONSTANT:
            self.pointers[ident] = ("texture", kind, ident)
        else:
            self.pointers[ident] = ("buffer", kind, "%%arg%d" % ident)

    def index(self, ident):
        kind, text = self.values[ident]
        return "i32 " + text

    def op_65(self, w):          # AccessChain
        kind = self.types[w[0]].elem
        base = self.pointers[w[2]]
        self.used.add(w[2])
        if base[0] == "block":
            if [self.const(i) for i in w[3:]] \
                    != [self.decorate[base[1].count, "position"]]:
                fail("a built-in output other than the position")
            self.pointers[w[1]] = ("slot", kind, base[2])
            return
        if base[0] == "slot":
            at, tree = base[1], base[2]
            for n, i in enumerate(w[3:]):
                if at.leaf():
                    if n != len(w) - 4 or at.kind != "vector":
                        fail("an access chain past a number")
                    self.pointers[w[1]] = ("part", kind,
                                           (at, tree, self.index(i)))
                    return
                tree = tree[self.const(i)]
                at   = at.children()[self.const(i)]
            self.pointers[w[1]] = ("slot", kind, tree)
            return
        if base[0] != "buffer":
            fail("an access chain into " + base[0])
        at, steps, part = base[1], [], None
        for n, i in enumerate(w[3:]):
            if at.leaf():
                if n != len(w) - 4 or at.kind != "vector":
                    fail("an access chain past a number")
                part = self.index(i)
                break
            steps.append(self.index(i))
            at = at.children()[self.const(i) if at.kind == "struct" else 0]
        place = base[2]
        if steps:
            place = self.value(
                "getelementptr inbounds %s addrspace(1)* %s, i32 0, %s"
                % (base[1].ir(), base[2], ", ".join(steps)))
        if part is None:
            self.pointers[w[1]] = ("buffer", kind, place)
        else:
            self.pointers[w[1]] = ("bufpart", kind, (at, place, part))

    def load_slot(self, kind, tree):
        if kind.leaf():
            return self.value("load %s* %s, align %d"
                              % (kind.ir(), tree, kind.align()))
        return [self.load_slot(c, t) for c, t in zip(kind.children(), tree)]

    def store_slot(self, kind, tree, text):
        if kind.leaf():
            self.emit("store %s %s, %s* %s, align %d"
                      % (kind.ir(), text, kind.ir(), tree, kind.align()))
            return
        for c, t, v in zip(kind.children(), tree, text):
            self.store_slot(c, t, v)

    def load_buffer(self, kind, place):
        if kind.leaf():
            return self.value("load %s addrspace(1)* %s, align %d"
                              % (kind.ir(), place, kind.align()))
        return [self.load_buffer(c, self.value(
            "getelementptr inbounds %s addrspace(1)* %s, i32 0, i32 %d"
            % (kind.ir(), place, i))) for i, c in enumerate(kind.children())]

    def op_61(self, w):          # Load
        kind    = self.types[w[0]]
        pointer = self.pointers[w[2]]
        self.used.add(w[2])
        if pointer[0] == "texture":
            self.pointers[w[1]] = pointer
        elif pointer[0] == "slot":
            self.values[w[1]] = (kind, self.load_slot(kind, pointer[2]))
        elif pointer[0] == "buffer":
            self.values[w[1]] = (kind, self.load_buffer(kind, pointer[2]))
        elif pointer[0] in ("part", "bufpart"):
            whole, place, part = pointer[2]
            text = self.load_slot(whole, place) if pointer[0] == "part" \
                else self.load_buffer(whole, place)
            self.values[w[1]] = (kind, self.value(
                "extractelement %s %s, %s" % (whole.ir(), text, part)))
        else:
            fail("a load from " + pointer[0])

    def op_62(self, w):          # Store
        pointer    = self.pointers[w[0]]
        kind, text = self.values[w[1]]
        self.used.add(w[0])
        if pointer[0] == "slot":
            self.store_slot(kind, pointer[2], text)
        elif pointer[0] == "part":
            whole, place, part = pointer[2]
            old = self.load_slot(whole, place)
            self.store_slot(whole, place, self.value(
                "insertelement %s %s, %s %s, %s"
                % (whole.ir(), old, kind.ir(), text, part)))
        else:
            fail("a store to " + pointer[0])

    # -- values --

    def result(self, w, text):
        self.values[w[1]] = (self.types[w[0]], text)

    def text(self, ident):
        return self.values[ident][1]

    def binary(self, w, name):
        self.result(w, self.op(name, self.types[w[0]], self.text(w[2]),
                               self.text(w[3])))

    def whole(self, w, name):
        self.result(w, self.value("%s %s %s, %s" % (
            name, self.types[w[0]].ir(), self.text(w[2]), self.text(w[3]))))

    def compare(self, w, test):
        kind = self.values[w[2]][0]
        self.result(w, self.value("%s %s %s, %s" % (
            test, kind.ir(), self.text(w[2]), self.text(w[3]))))

    def convert(self, w, name):
        self.result(w, self.value("%s %s %s to %s" % (
            name, self.values[w[2]][0].ir(), self.text(w[2]),
            self.types[w[0]].ir())))

    def op_83(self, w):          # CopyObject
        self.values[w[1]] = self.values[w[2]]

    def op_129(self, w):
        self.binary(w, "fadd")

    def op_131(self, w):
        self.binary(w, "fsub")

    def op_133(self, w):
        self.binary(w, "fmul")

    def op_136(self, w):
        self.binary(w, "fdiv")

    def op_141(self, w):         # FMod: with the divisor's sign
        kind = self.types[w[0]]
        a, b = self.text(w[2]), self.text(w[3])
        self.result(w, self.op("fsub", kind, a, self.op("fmul", kind, b,
            self.floor(kind, self.op("fdiv", kind, a, b)))))

    def op_128(self, w):
        self.whole(w, "add")

    def op_130(self, w):
        self.whole(w, "sub")

    def op_132(self, w):
        self.whole(w, "mul")

    def op_194(self, w):
        self.whole(w, "lshr")

    def op_195(self, w):
        self.whole(w, "ashr")

    def op_196(self, w):
        self.whole(w, "shl")

    def op_197(self, w):
        self.whole(w, "or")

    def op_199(self, w):
        self.whole(w, "and")

    def op_166(self, w):         # LogicalOr
        self.whole(w, "or")

    def op_167(self, w):         # LogicalAnd
        self.whole(w, "and")

    def op_164(self, w):         # LogicalEqual
        self.compare(w, "icmp eq")

    def op_165(self, w):         # LogicalNotEqual
        self.whole(w, "xor")

    def op_168(self, w):         # LogicalNot
        kind = self.types[w[0]]
        ones = "true" if kind.kind == "bool" else \
            "<" + ", ".join(["i1 true"] * kind.count) + ">"
        self.result(w, self.value("xor %s %s, %s"
                                  % (kind.ir(), self.text(w[2]), ones)))

    def op_126(self, w):         # SNegate
        kind = self.types[w[0]]
        self.result(w, self.value("sub %s %s, %s" % (
            kind.ir(), "0" if kind.kind == "int" else "zeroinitializer",
            self.text(w[2]))))

    def op_127(self, w):         # FNegate
        kind = self.types[w[0]]
        self.result(w, self.op("fsub", kind, self.zero(kind, -0.0),
                               self.text(w[2])))

    def op_109(self, w):
        self.convert(w, "fptoui")

    def op_110(self, w):
        self.convert(w, "fptosi")

    def op_111(self, w):
        self.convert(w, "sitofp")

    def op_112(self, w):
        self.convert(w, "uitofp")

    def op_142(self, w):         # VectorTimesScalar
        kind = self.types[w[0]]
        self.result(w, self.op("fmul", kind, self.text(w[2]),
                               self.splat(kind, self.text(w[3]))))

    def times(self, kind, columns, vkind, vector):
        """a matrix, by its columns, times a vector"""
        total = None
        for i, column in enumerate(columns):
            scale = self.value("shufflevector %s %s, %s undef, <%d x i32> <%s>"
                % (vkind.ir(), vector, vkind.ir(), kind.count,
                   ", ".join(["i32 %d" % i] * kind.count)))
            part  = self.op("fmul", kind, column, scale)
            total = part if total is None else self.op("fadd", kind, total,
                                                       part)
        return total

    def op_145(self, w):         # MatrixTimesVector
        vkind, vector = self.values[w[3]]
        self.result(w, self.times(self.types[w[0]], self.text(w[2]), vkind,
                                  vector))

    def op_144(self, w):         # VectorTimesMatrix: a dot with each column
        kind          = self.types[w[0]]
        vkind, vector = self.values[w[2]]
        whole         = "undef"
        for i, column in enumerate(self.text(w[3])):
            whole = self.value("insertelement %s %s, float %s, i32 %d" % (
                kind.ir(), whole, self.dot(vkind, vector, column), i))
        self.result(w, whole)

    def op_146(self, w):         # MatrixTimesMatrix
        kind  = self.types[w[0]]
        right = self.values[w[3]][0]
        self.result(w, [self.times(kind.elem, self.text(w[2]), right.elem,
                                   column) for column in self.text(w[3])])

    def op_143(self, w):         # MatrixTimesScalar
        kind = self.types[w[0]]
        self.result(w, [self.op("fmul", kind.elem, column,
                                self.splat(kind.elem, self.text(w[3])))
                        for column in self.text(w[2])])

    def op_84(self, w):          # Transpose
        kind         = self.types[w[0]]
        skind, parts = self.values[w[2]]
        columns      = []
        for i in range(kind.count):
            whole = "undef"
            for j, column in enumerate(parts):
                one   = self.value("extractelement %s %s, i32 %d"
                                   % (skind.elem.ir(), column, i))
                whole = self.value("insertelement %s %s, float %s, i32 %d"
                                   % (kind.elem.ir(), whole, one, j))
            columns.append(whole)
        self.result(w, columns)

    def op_148(self, w):         # Dot
        kind = self.values[w[2]][0]
        self.result(w, self.dot(kind, self.text(w[2]), self.text(w[3])))

    def op_170(self, w):
        self.compare(w, "icmp eq")

    def op_171(self, w):
        self.compare(w, "icmp ne")

    def op_173(self, w):
        self.compare(w, "icmp sgt")

    def op_175(self, w):
        self.compare(w, "icmp sge")

    def op_177(self, w):
        self.compare(w, "icmp slt")

    def op_179(self, w):
        self.compare(w, "icmp sle")

    def op_180(self, w):
        self.compare(w, "fcmp oeq")

    def op_182(self, w):
        self.compare(w, "fcmp one")

    def op_183(self, w):
        self.compare(w, "fcmp une")

    def op_184(self, w):
        self.compare(w, "fcmp olt")

    def op_186(self, w):
        self.compare(w, "fcmp ogt")

    def op_188(self, w):
        self.compare(w, "fcmp ole")

    def op_190(self, w):
        self.compare(w, "fcmp oge")

    def op_169(self, w):         # Select
        kind  = self.types[w[0]]
        ckind = self.values[w[2]][0]
        if not kind.leaf():
            fail("a select of what has parts")
        self.result(w, self.value("select %s %s, %s %s, %s %s" % (
            ckind.ir(), self.text(w[2]), kind.ir(), self.text(w[3]),
            kind.ir(), self.text(w[4]))))

    def op_79(self, w):          # VectorShuffle
        kind = self.values[w[2]][0]
        self.result(w, self.value("shufflevector %s %s, %s %s, <%d x i32> <%s>"
            % (kind.ir(), self.text(w[2]), kind.ir(), self.text(w[3]),
               len(w) - 4, ", ".join("i32 undef" if i == 0xffffffff
                                     else "i32 %d" % i for i in w[4:]))))

    def op_80(self, w):          # CompositeConstruct
        kind  = self.types[w[0]]
        if not kind.leaf():
            self.result(w, [self.text(part) for part in w[2:]])
            return
        whole = "undef"
        at    = 0
        for part in w[2:]:
            pkind, text = self.values[part]
            for i in range(pkind.count or 1):
                scalar = text
                if pkind.kind == "vector":
                    scalar = self.value("extractelement %s %s, i32 %d"
                                        % (pkind.ir(), text, i))
                whole = self.value("insertelement %s %s, %s %s, i32 %d"
                    % (kind.ir(), whole, kind.elem.ir(), scalar, at))
                at   += 1
        self.result(w, whole)

    def op_81(self, w):          # CompositeExtract
        kind, text = self.values[w[2]]
        for i in w[3:]:
            if kind.leaf():
                text = self.value("extractelement %s %s, i32 %d"
                                  % (kind.ir(), text, i))
                kind = kind.elem
            else:
                text = text[i]
                kind = kind.children()[i]
        self.result(w, text)

    def insert(self, kind, text, part, path):
        if not path:
            return part
        if kind.leaf():
            return self.value("insertelement %s %s, %s %s, i32 %d" % (
                kind.ir(), text, kind.elem.ir(), part, path[0]))
        made = list(text)
        made[path[0]] = self.insert(kind.children()[path[0]], text[path[0]],
                                    part, path[1:])
        return made

    def op_82(self, w):          # CompositeInsert
        kind, text = self.values[w[3]]
        self.result(w, self.insert(kind, text, self.text(w[2]), w[4:]))

    # -- textures --

    def sampling(self, w):
        """the image's variable and whether it is a cube"""
        pointer = self.pointers[w[2]]
        return pointer[2], pointer[1].dim == self.CUBE

    def sample(self, w, where, level):
        ident, cube = self.sampling(w)
        how = (" true" if level else " false",
               " " + (level or floatstr(0.0)))
        if cube:
            self.declares["air.sample_texture_cube.v4f32"] = "declare " \
                + SAMPLE_CUBE % (TEXTURE_CUBE, "", SAMPLER, "", "", "", "") \
                + " #2"
            self.result(w, self.value("call " + SAMPLE_CUBE % (
                TEXTURE_CUBE, " %%arg%d" % ident, SAMPLER,
                " %%samp%d" % ident, " " + where, how[0], how[1]) + " #2"))
            return
        self.declares["air.sample_texture_2d.v4f32"] = "declare " \
            + SAMPLE % (TEXTURE, "", SAMPLER, "", "", "", "", "", "") \
            + " #2"
        self.result(w, self.value("call " + SAMPLE % (
            TEXTURE, " %%arg%d" % ident, SAMPLER, " %%samp%d" % ident,
            " " + where, " false", " zeroinitializer", how[0], how[1])
            + " #2"))

    def op_87(self, w):          # ImageSampleImplicitLod
        if len(w) > 4:
            fail("a sample with operands")
        self.sample(w, self.text(w[3]), None)

    def op_88(self, w):          # ImageSampleExplicitLod
        if w[4] != 2 or len(w) != 6:
            fail("an explicit sample with other than a level")
        self.sample(w, self.text(w[3]), self.text(w[5]))

    def op_91(self, w):          # ImageSampleProjImplicitLod
        kind, text = self.values[w[3]]
        if len(w) > 4 or self.sampling(w)[1]:
            fail("a projected sample with operands, or of a cube")
        last  = self.value("extractelement %s %s, i32 %d"
                           % (kind.ir(), text, kind.count - 1))
        two   = Type("vector", kind.elem, 2)
        where = self.value("shufflevector %s %s, %s undef, <2 x i32> "
                           "<i32 0, i32 1>" % (kind.ir(), text, kind.ir()))
        self.sample(w, self.op("fdiv", two, where, self.splat(two, last)),
                    None)

    def op_100(self, w):         # Image: of a sampled one
        self.pointers[w[1]] = self.pointers[w[2]]

    def read(self, w, ident, where, level):
        self.declares["air.read_texture_2d.v4f32"] = "declare " \
            + READ % (TEXTURE, "", "", "") + " #2"
        self.result(w, self.value("call " + READ % (
            TEXTURE, " %%arg%d" % ident, " " + where, " " + level) + " #2"))

    def op_95(self, w):          # ImageFetch
        if w[4] != 2 or len(w) != 6:
            fail("a fetch with other than a level")
        self.read(w, self.pointers[w[2]][2], self.text(w[3]), self.text(w[5]))

    def op_98(self, w):          # ImageRead: the pass's own, at this pixel
        pointer = self.pointers[w[2]]
        if pointer[1].dim != self.SUBPASS or len(w) > 4:
            fail("a read of other than the pass's own image")
        coord = "%fragcoord"
        for ident, storage, kind, name in self.variables:
            if storage == self.INPUT and self.builtin(ident) == self.FRAG_COORD:
                self.used.add(ident)
                coord = self.load_slot(kind, "%%in%d" % ident)
                break
        else:
            self.own_coord = True
        xy = self.value("shufflevector <4 x float> %s, <4 x float> undef, "
                        "<2 x i32> <i32 0, i32 1>" % coord)
        self.read(w, pointer[2], self.value(
            "fptosi <2 x float> %s to <2 x i32>" % xy), "0")

    # -- GLSL's functions --

    def op_12(self, w):          # ExtInst
        kind  = self.types[w[0]]
        ir    = kind.ir()
        code  = w[3]
        args  = [self.text(v) for v in w[4:]]
        first = self.values[w[4]][0]
        tail  = ("v%d" % kind.count if kind.kind == "vector" else "") + "f32"

        def fast(name, *values):
            return self.call("air.fast_%s.%s" % (name, tail), ir,
                             tuple((ir, v) for v in values))

        def scaled(value, by):
            return self.op("fmul", kind, value, self.zero(kind, by))

        if code == 4:            # FAbs
            text = self.choose("olt", kind, args[0], self.zero(kind),
                               self.op("fsub", kind, self.zero(kind, -0.0),
                                       args[0]), args[0])
        elif code == 8:          # Floor
            text = self.floor(kind, args[0])
        elif code == 10:         # Fract
            text = self.op("fsub", kind, args[0], self.floor(kind, args[0]))
        elif code == 11:         # Radians
            text = scaled(args[0], math.pi / 180.0)
        elif code == 12:         # Degrees
            text = scaled(args[0], 180.0 / math.pi)
        elif code == 13:         # Sin
            text = fast("sin", args[0])
        elif code == 14:         # Cos
            text = fast("cos", args[0])
        elif code == 25:         # Atan2
            text = fast("atan2", args[0], args[1])
        elif code == 26:         # Pow
            text = fast("pow", args[0], args[1])
        elif code == 27:         # Exp
            text = fast("exp", args[0])
        elif code == 28:         # Log
            text = fast("log", args[0])
        elif code == 29:         # Exp2
            text = fast("exp", scaled(args[0], math.log(2.0)))
        elif code == 30:         # Log2
            text = scaled(fast("log", args[0]), 1.0 / math.log(2.0))
        elif code == 31:         # Sqrt
            text = fast("sqrt", args[0])
        elif code == 37:         # FMin
            text = self.pick("olt", kind, args[0], args[1])
        elif code == 40:         # FMax
            text = self.pick("ogt", kind, args[0], args[1])
        elif code == 43:         # FClamp
            text = self.pick("olt", kind, self.pick("ogt", kind, args[0],
                                                    args[1]), args[2])
        elif code == 46:         # FMix
            text = self.call("air.mix." + tail, ir,
                             tuple((ir, a) for a in args))
        elif code == 48:         # Step: 0 below the edge, else 1
            text = self.choose("olt", kind, args[1], args[0],
                               self.zero(kind), self.zero(kind, 1.0))
        elif code == 66:         # Length
            text = self.call("air.fast_sqrt.f32", "float",
                (("float", self.dot(first, args[0], args[0])),))
        elif code == 69:         # Normalize
            long = self.call("air.fast_sqrt.f32", "float",
                (("float", self.dot(kind, args[0], args[0])),))
            text = self.op("fdiv", kind, args[0], self.splat(kind, long))
        elif code == 71:         # Reflect: I - 2 dot(N, I) N
            twice = self.op("fmul", Type("float"), floatstr(2.0),
                            self.dot(kind, args[1], args[0]))
            text  = self.op("fsub", kind, args[0], self.op(
                "fmul", kind, args[1], self.splat(kind, twice)))
        else:
            fail("extended instruction %d is not translated" % code)
        self.result(w, text)

    # -- flow --

    def op_248(self, w):         # Label
        self.body.append("b%d:" % w[0])

    def op_249(self, w):         # Branch
        self.emit("br label %%b%d" % w[0])

    def op_250(self, w):         # BranchConditional
        self.emit("br i1 %s, label %%b%d, label %%b%d"
                  % (self.text(w[0]), w[1], w[2]))

    def op_251(self, w):         # Switch
        self.emit("switch i32 %s, label %%b%d [ %s ]" % (
            self.text(w[0]), w[1], " ".join(
                "i32 %d, label %%b%d" % (w[i], w[i + 1])
                for i in range(2, len(w), 2))))

    def op_245(self, w):         # Phi: what it takes may come later
        kind = self.types[w[0]]
        if not kind.leaf():
            fail("a phi of what has parts")
        name = self.temp()
        self.phis.append((len(self.body), name, kind,
                          [(w[i], w[i + 1]) for i in range(2, len(w), 2)]))
        self.body.append(None)
        self.result(w, name)

    def op_252(self, w):         # Kill
        self.declares["air.discard_fragment"] = \
            "declare void @air.discard_fragment() #3"
        self.emit("call void @air.discard_fragment() #3")
        self.emit("br label %leave")

    def op_253(self, w):         # Return
        self.emit("br label %leave")

    def op_255(self, w):         # Unreachable
        self.emit("unreachable")

    # -- the module --

    def builtin(self, ident):
        return self.decorate.get((ident, 11))

    def location(self, ident):
        return self.decorate.get((ident, 30), 0)

    @staticmethod
    def varying(location, kind):
        """A varying's name is its location's: the two stages are made
        apart, and agree on nothing else"""
        name = "loc%d" % location
        return "generated(%d%s%s)" % (len(name), name, kind.mangled())

    def arguments(self):
        """(IR type, name, metadata) in the order Metal's compiler has them:
        inputs, buffers, textures, samplers.  Only what the function goes
        to: Metal asks for nothing else to be bound."""
        inputs, buffers, textures, samplers, structs = [], [], [], [], []
        for v in sorted(self.variables, key=lambda v: self.location(v[0])):
            ident, storage, kind, name = v
            if storage != self.INPUT or ident not in self.used:
                continue
            if self.builtin(ident) == self.VERTEX_INDEX:
                info, tname = '!"air.vertex_id"', "uint"
            elif self.builtin(ident) == self.FRAG_COORD:
                info  = '!"air.position", !"air.center", !"air.no_perspective"'
                tname = kind.msl()
            elif self.builtin(ident) is not None:
                fail("built-in input %d" % self.builtin(ident))
            elif self.model == "vertex":
                info  = ('!"air.vertex_input", !"air.location_index", i32 %d, '
                         'i32 1' % self.location(ident))
                tname = kind.msl()
            else:
                info  = ('!"air.fragment_input", !"%s", '
                         '!"air.center", !"air.perspective"'
                         % self.varying(self.location(ident), kind))
                tname = kind.msl()
            inputs.append((kind.ir(), "%%arg%d" % ident, info
                + ', !"air.arg_type_name", !"%s", !"air.arg_name", !"%s"'
                % (tname, name)))
        if self.own_coord:
            inputs.append(("<4 x float>", "%fragcoord",
                '!"air.position", !"air.center", !"air.no_perspective", '
                '!"air.arg_type_name", !"float4", !"air.arg_name", '
                '!"fragCoord"'))

        def binding(v):
            return self.decorate.get((v[0], 33), 0)
        for ident, storage, kind, name in sorted(self.variables, key=binding):
            if ident not in self.used:
                continue
            bound = self.decorate.get((ident, 33))
            if storage == self.UNIFORM:
                fields = []
                size   = 0
                for i, member in enumerate(kind.members):
                    offset = self.offsets[kind.count, i]
                    if offset != size or member.size() % 16:
                        fail("a gap in " + name)
                    size  += member.size()
                    count  = member.count if member.kind == "array" else 0
                    fields.append('i32 %d, i32 %d, i32 %d, !"%s", !"%s"'
                        % (offset, member.size() // (count or 1), count,
                           member.msl(), self.members[kind.count, i]))
                structs.append("%%b%d = type { %s }" % (kind.count, ", ".join(
                    m.ir() for m in kind.members)))
                buffers.append((
                    "%%b%d addrspace(1)* nocapture readonly" % kind.count,
                    "%%arg%d" % ident,
                    '!"air.buffer", !"air.buffer_size", i32 %d, '
                    '!"air.location_index", i32 %d, i32 1, !"air.read", '
                    '!"air.struct_type_info", !{%s}, !"air.arg_type_size", '
                    'i32 %d, !"air.arg_type_align_size", i32 16, '
                    '!"air.arg_type_name", !"%s", !"air.arg_name", !"%s"'
                    % (size, BUFFER_FIRST + bound, ", ".join(fields),
                       size, self.names[kind.count], name)))
            elif storage == self.CONSTANT:
                cube = kind.dim == self.CUBE
                textures.append((
                    (TEXTURE_CUBE if cube else TEXTURE) + " nocapture readonly",
                    "%%arg%d" % ident,
                    '!"air.texture", !"air.location_index", i32 %d, i32 1, '
                    '!"air.sample", !"air.arg_type_name", '
                    '!"texture%s<float, sample>", !"air.arg_name", !"%s"'
                    % (bound, "cube" if cube else "2d", name)))
                if kind.dim == self.SUBPASS:
                    continue     # read, and never sampled
                samplers.append((SAMPLER + " nocapture readonly",
                    "%%samp%d" % ident,
                    '!"air.sampler", !"air.location_index", i32 %d, i32 1, '
                    '!"air.arg_type_name", !"sampler", !"air.arg_name", '
                    '!"%sSampler"' % (bound, name)))
        return inputs + buffers + textures + samplers, structs

    def outputs(self):
        """(type, id, metadata): the position first, the depth last"""
        out = []
        for ident, storage, kind, name in self.variables:
            if storage != self.OUTPUT:
                continue
            if kind.kind == "struct":
                kind = kind.members[self.decorate[kind.count, "position"]]
                out.append((-1, kind, ident, '!"air.position", '
                    '!"air.arg_type_name", !"float4", !"air.arg_name", '
                    '!"position"'))
                continue
            if self.builtin(ident) == self.FRAG_DEPTH:
                out.append((1 << 30, kind, ident, '!"air.depth", !"air.any", '
                    '!"air.arg_type_name", !"float", !"air.arg_name", '
                    '!"depth"'))
                continue
            if self.builtin(ident) is not None:
                fail("built-in output %d" % self.builtin(ident))
            location = self.decorate[ident, 30]
            if self.model == "vertex":
                info = '!"air.vertex_output", !"%s"' % self.varying(location,
                                                                     kind)
                info += (', !"air.arg_type_name", !"%s", !"air.arg_name", '
                         '!"%s"' % (kind.msl(), name))
            else:
                info = ('!"air.render_target", i32 %d, '
                        '!"air.arg_type_name", !"%s"' % (location, kind.msl()))
            out.append((location, kind, ident, info))
        return [o[1:] for o in sorted(out, key=lambda o: o[0])]

    def attributes(self):
        """The vertex attributes: (name, location, type), for the container"""
        kinds = {"float": 3, "float2": 4, "float3": 5, "float4": 6}
        if self.model != "vertex":
            return []
        return [(v[3], self.decorate[v[0], 30], kinds[v[2].msl()])
                for v in sorted(self.variables,
                                key=lambda v: self.location(v[0]))
                if v[1] == self.INPUT and self.builtin(v[0]) is None
                and v[0] in self.used]

    def interface(self):
        """What the other stage has to agree with: the varyings, by location"""
        want = self.OUTPUT if self.model == "vertex" else self.INPUT
        return dict((self.location(v[0]), v[2].msl()) for v in self.variables
                    if v[1] == want and self.builtin(v[0]) is None
                    and v[2].kind != "struct"
                    and (want == self.OUTPUT or v[0] in self.used))

    def module(self, triple, sdk):
        args, structs = self.arguments()
        outs          = self.outputs()
        first         = self.body.index(next(b for b in self.body
                                             if b and not b.startswith(" ")))
        for at, name, kind, incoming in self.phis:
            self.body[at] = "  %s = phi %s %s" % (name, kind.ir(), ", ".join(
                "[ %s, %%b%d ]" % (self.text(v), b) for v, b in incoming))
        self.phis = []
        if self.model == "fragment" and len(outs) > 2:
            fail("a fragment function with more than a colour and a depth")
        one           = self.model == "fragment" and len(outs) == 1
        result        = outs[0][0].ir() if one \
            else "<{ " + ", ".join(o[0].ir() for o in outs) + " }>"
        text  = ['target datalayout = "%s"' % LAYOUT,
                 'target triple = "%s"' % triple, ""]
        text += structs
        text += ["%struct._texture_2d_t = type opaque",
                 "%struct._texture_cube_t = type opaque",
                 "%struct._sampler_t = type opaque", "",
                 "define %s @%s(%s) #0 {" % (
                     result, self.entry,
                     ", ".join("%s %s" % a[:2] for a in args))]
        text += [self.body[first]]
        text += self.locals
        text += ["  %%out%d = alloca %s, align 16" % (o[1], o[0].ir())
                 for o in outs]
        for ident, storage, kind, name in self.variables:
            if storage == self.INPUT and ident in self.used:
                text += ["  %%in%d = alloca %s, align 16" % (ident, kind.ir()),
                         "  store %s %%arg%d, %s* %%in%d, align %d" % (
                             kind.ir(), ident, kind.ir(), ident,
                             kind.align())]
        keep, self.body = self.body, []
        for kind, tree, value in self.inits:
            self.store_slot(kind, tree, value)
        text += self.body
        self.body = keep
        text += self.body[first + 1:]
        text += ["leave:"]
        value = "undef"
        for i, o in enumerate(outs):
            text.append("  %%r%d = load %s* %%out%d, align %d"
                        % (i, o[0].ir(), o[1], o[0].align()))
            if not one:
                text.append("  %%s%d = insertvalue %s %s, %s %%r%d, %d" % (
                    i, result, value, o[0].ir(), i, i))
                value = "%%s%d" % i
        text += ["  ret %s %s" % (result, "%r0" if one else value), "}", ""]
        text += sorted(self.declares.values())
        text += ["",
            "attributes #0 = { %snounwind %s }" % (
                "noduplicate " if self.model == "fragment" else "",
                FUNCTION_ATTRS),
            "attributes #1 = { nounwind readnone }",
            "attributes #2 = { noduplicate nounwind readonly }",
            "attributes #3 = { noduplicate nounwind }", "",
            "!llvm.module.flags = !{!0, !1}",
            "!llvm.ident = !{!2}",
            "!air.version = !{!3}",
            "!air.language_version = !{!4}",
            "!air.compile_options = !{!5, !6, !7}",
            "!air.%s = !{!8}" % self.model,
            '!0 = !{i32 2, !"SDK Version", [2 x i32] [i32 %d, i32 %d]}' % sdk,
            '!1 = !{i32 1, !"wchar_size", i32 4}',
            '!2 = !{!"libretro boom3 gen_air.py"}',
            "!3 = !{i32 1, i32 8, i32 0}",
            '!4 = !{!"Metal", i32 1, i32 1, i32 0}',
            '!5 = !{!"air.compile.denorms_disable"}',
            '!6 = !{!"air.compile.fast_math_enable"}',
            '!7 = !{!"air.compile.framebuffer_fetch_disable"}',
            "!8 = !{%s (%s)* @%s, !9, !10}" % (result, ", ".join(
                a[0].split("*")[0] + "*" if "*" in a[0] else a[0]
                for a in args), self.entry),
            "!9 = !{%s}" % ", ".join("!{%s}" % o[2] for o in outs),
            "!10 = !{%s}" % ", ".join("!{i32 %d, %s}" % (i, a[2])
                                      for i, a in enumerate(args)), ""]
        # Metadata had a type then: each string and node is marked, but not
        # what the numbered and the named ones themselves are
        for i, line in enumerate(text):
            if not line.startswith("!"):
                continue
            name, value = line.split(" = ", 1)
            if name[1:].isdigit():
                value = re.sub(r'!(?=["{0-9])', "metadata !", value)
            text[i] = name + " = " + value
        return "\n".join(text)


# ---- LLVM ----------------------------------------------------------------

PASSES = ("-sroa", "-instcombine", "-simplifycfg", "-gvn", "-instcombine",
          "-simplifycfg", "-dce")


def compile_module(text):
    """Bitcode and the text of what is in it"""
    def opt(*options):
        done = subprocess.run((os.environ["OPT"],) + PASSES + options,
                              input=text.encode(), stdout=subprocess.PIPE)
        if done.returncode:
            fail("LLVM does not take\n" + text)
        return done.stdout
    printed = opt("-S").decode()
    code    = opt()
    if "@llvm." in printed or "alloca" in printed:
        fail("something LLVM's own is left\n" + printed)
    # For Apple's systems LLVM puts it in a wrapper of 16 byte units
    if code[:4] != b"\xde\xc0\x17\x0b" or len(code) % 16:
        fail("not wrapped bitcode")
    return code, printed


# ---- .metallib -----------------------------------------------------------

def tag(name, data):
    return name + struct.pack("<H", len(data)) + data


def sized(data, itself=0):
    return struct.pack("<I", len(data) + itself) + data


def metallib(functions, platform):
    """functions: (name, 0 for vertex or 1 for fragment, vertex attributes,
    bitcode). An entry has the tags Apple's metallib writes, in its order:
    MDSZ is the size of the function's bitcode."""
    entries = public = private = code = b""
    for name, stage, attributes, blob in functions:
        infos = b""
        if attributes:
            infos += tag(b"VATT", struct.pack("<H", len(attributes))
                + b"".join(a[0].encode() + b"\0"
                           + struct.pack("<H", a[1] | 0x8000)
                           for a in attributes))
            infos += tag(b"VATY", struct.pack("<H", len(attributes))
                + bytes(a[2] for a in attributes))
        entries += sized(tag(b"NAME", name.encode() + b"\0")
            + tag(b"TYPE", bytes([stage]))
            + tag(b"HASH", hashlib.sha256(blob).digest())
            + tag(b"MDSZ", struct.pack("<Q", len(blob)))
            + tag(b"OFFT", struct.pack("<3Q", len(public), len(private),
                                       len(code)))
            + tag(b"VERS", struct.pack("<4H", 1, 8, 1, 1)) + b"ENDT", 4)
        public  += sized(infos + b"ENDT")
        private += sized(b"ENDT")
        code    += blob
    start    = 88
    at       = start + 4 + len(entries)
    private += bytes(-(at + len(public) + len(private)) % 16)
    places   = (start, len(entries), at, len(public), at + len(public),
                len(private), at + len(public) + len(private), len(code))
    size     = places[6] + places[7]
    return b"MTLB" + struct.pack("<3H2B2H", platform, 2, 2, 0, 0, 0, 0) \
        + struct.pack("<9Q", size, *places) \
        + struct.pack("<I", len(functions)) + entries + public + private + code


# ---- the header ----------------------------------------------------------

def array(name, data):
    lines = ["static const unsigned char %s[] = {" % name]
    for i in range(0, len(data), 16):
        lines.append(" " + " ".join("0x%02x," % b for b in data[i:i + 16]))
    return "\n".join(lines + ["};"])


def main():
    if len(sys.argv) != 5:
        fail("usage: gen_air.py <name> <source hash> <in.spv> <out.h>")
    name, digest, spv, out = sys.argv[1:]
    if not os.environ.get("OPT"):
        fail("OPT has to name the opt of LLVM 3.5")
    probe = subprocess.run(
        (os.environ["OPT"], "-instcombine", "-S"), stdout=subprocess.PIPE,
        input=b"define float @f() {\n  %a = fsub float 60.5, 1280.0\n"
              b"  ret float %a\n}\n").stdout
    if b"ret float -1.219500e+03" not in probe:
        fail("this opt does not fold constants: build it without "
             "optimization, as said above")
    with open(spv, "rb") as f:
        data = f.read()
    shader = Shader(struct.unpack("<%dI" % (len(data) // 4), data), name)
    by     = subprocess.run((os.environ["OPT"], "--version"),
                            stdout=subprocess.PIPE).stdout.decode()
    by     = re.search(r"LLVM version [0-9.]+", by)
    keep   = os.environ.get("KEEP")
    text   = ["/* %s - made by tools/metal_shaders/compile.sh, do not edit"
              % name,
              " * built by: tools/metal_shaders/gen_air.py, opt of %s"
              % (by.group(0) if by else "LLVM"),
              " * source-sha256: " + digest,
              " * varyings:%s" % "".join(" %d:%s" % v for v in sorted(
                  shader.interface().items())),
              " */"]
    for target, triple, sdk, platform in TARGETS:
        code, printed = compile_module(shader.module(triple, sdk))
        blob = metallib([(name, 0 if shader.model == "vertex" else 1,
                          shader.attributes(), code)], platform)
        # TARGET_OS_IPHONE is tvOS as well
        text += [{"ios": "#if TARGET_OS_IPHONE", "macos": "#else"}[target],
                 array("air_" + name, blob)]
        if keep:
            with open(os.path.join(keep, "%s.%s.ll" % (name, target)),
                      "w") as f:
                f.write(printed)
            with open(os.path.join(keep, "%s.%s.metallib" % (name, target)),
                      "wb") as f:
                f.write(blob)
    text += ["#endif", ""]
    with open(out, "w") as f:
        f.write("\n".join(text))


main()
