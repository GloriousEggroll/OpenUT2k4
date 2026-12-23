"""Inspect serialized UE2.5 UnrealScript bytecode in a package."""

import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(__file__)))
from ut2k4.archive import Reader
from ut2k4.package import Package

TOKENS = {
    0x00: "LocalVariable", 0x01: "InstanceVariable", 0x02: "DefaultVariable", 0x04: "Return",
    0x05: "Switch", 0x06: "Jump", 0x07: "JumpIfNot", 0x08: "Stop", 0x09: "Assert",
    0x0A: "Case", 0x0B: "Nothing", 0x0C: "LabelTable", 0x0D: "GotoLabel", 0x0E: "EatString",
    0x0F: "Let", 0x10: "DynArrayElement", 0x11: "New", 0x12: "ClassContext", 0x13: "MetaCast",
    0x14: "LetBool", 0x16: "EndFunctionParms", 0x17: "Self", 0x18: "Skip", 0x19: "Context",
    0x1A: "ArrayElement", 0x1B: "VirtualFunction", 0x1C: "FinalFunction", 0x1D: "IntConst",
    0x1E: "FloatConst", 0x1F: "StringConst", 0x20: "ObjectConst", 0x21: "NameConst",
    0x22: "RotationConst", 0x23: "VectorConst", 0x24: "ByteConst", 0x25: "IntZero", 0x26: "IntOne",
    0x27: "True", 0x28: "False", 0x29: "NativeParm", 0x2A: "NoObject", 0x2C: "IntConstByte",
    0x2D: "BoolVariable", 0x2E: "DynamicCast", 0x2F: "Iterator", 0x30: "IteratorPop",
    0x31: "IteratorNext", 0x32: "StructCmpEq", 0x33: "StructCmpNe", 0x34: "UnicodeStringConst",
    0x36: "StructMember", 0x37: "DynArrayLength", 0x38: "GlobalFunction", 0x39: "PrimitiveCast",
    0x40: "DynArrayInsert", 0x41: "DynArrayRemove", 0x43: "DelegateFunction", 0x44: "DelegateProperty",
    0x45: "LetDelegate", 0x47: "EndOfScript",
}


class Decoder:
    def __init__(self, pkg, code):
        self.pkg, self.r, self.count = pkg, Reader(code), 0

    def obj(self):
        return self.pkg.ref_path(self.r.index())

    def name(self):
        return self.pkg.name_at(self.r.index())

    def expr(self, depth=0):
        if depth > 80 or self.count > 100000:
            raise ValueError("expression limit")
        self.count += 1
        at = self.r.pos
        op = self.r.u8()
        label = TOKENS.get(op, "Native[%02X]" % op if op >= 0x70 else "Extended[%02X]" % op if op >= 0x60 else "UNKNOWN[%02X]" % op)
        args = []
        def e(): args.append(self.expr(depth + 1))
        def parms():
            while self.r.pos < self.r.end and self.r.buf[self.r.pos] != 0x16:
                e()
            if self.r.u8() != 0x16: raise ValueError("missing end parms")
        if op in (0x00,0x01,0x02,0x20,0x29): args.append(self.obj())
        elif op in (0x04,0x0D,0x0E,0x2D,0x37): e()
        elif op in (0x05,): args.append(self.r.u8()); e()
        elif op in (0x06,0x07,0x09,0x18): args.append(self.r.u16()); e() if op != 0x06 else None
        elif op in (0x08,0x0B,0x16,0x17,0x25,0x26,0x27,0x28,0x2A,0x30,0x31,0x47): pass
        elif op == 0x0A:
            off=self.r.u16(); args.append(off)
            if off != 0xffff: e()
        elif op in (0x0F,0x14,0x10,0x1A,0x45): e(); e()
        elif op == 0x11: e(); e(); e(); e()
        elif op in (0x12,0x19): e(); args.extend((self.r.u16(),self.r.u8())); e()
        elif op in (0x13,0x2E,0x36): args.append(self.obj()); e()
        elif op in (0x1B,0x38): args.append(self.name()); parms()
        elif op == 0x1C: args.append(self.obj()); parms()
        elif op in (0x1D,0x1E): args.append(self.r.u32())
        elif op == 0x1F: args.append(self.r.cstring())
        elif op == 0x21: args.append(self.name())
        elif op in (0x22,0x23): args.append(tuple(self.r.i32() for _ in range(3)))
        elif op in (0x24,0x2C,0x39): args.append(self.r.u8()); e() if op == 0x39 else None
        elif op == 0x2F: e(); args.append(self.r.u16())
        elif op in (0x32,0x33): args.append(self.obj()); e(); e()
        elif op == 0x34: args.append(self.r.fstring())
        elif op in (0x40,0x41): e(); e(); e()
        elif op == 0x43: args.extend((self.obj(),self.name())); parms()
        elif 0x60 <= op < 0x70: args.append(self.r.u8()); parms()
        elif op >= 0x70: parms()
        else: raise ValueError("unknown opcode %02X at %X" % (op, at))
        return "%04X %-20s %s" % (at, label, " ".join(map(str,args)))


def main():
    ap=argparse.ArgumentParser(description=__doc__); ap.add_argument("package"); ap.add_argument("--match",default="AntiTCC"); a=ap.parse_args()
    p=Package(a.package)
    for i,x in enumerate(p.exports):
        if p.export_class_name(i).lower() != "function" or a.match.lower() not in p.export_path(i).lower(): continue
        try:
            obj=p.get_object(i)
            obj.props
            r=obj.native_reader()
            r.index(); r.index(); r.index(); r.index(); r.index(); r.u32(); r.i32(); r.i32()
            n=r.i32()
            if n <= 0 or n > r.remaining(): continue
            raw=r.bytes(n)
            print("\n###",p.export_path(i),"bytes",n)
            d=Decoder(p,raw)
            while d.r.pos < d.r.end:
                print(d.expr())
        except Exception as Error:
            print("\n###",p.export_path(i),"decode error:",Error,file=sys.stderr)

if __name__ == "__main__": main()
