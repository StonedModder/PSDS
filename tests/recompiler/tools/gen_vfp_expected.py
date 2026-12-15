#!/usr/bin/env python3
"""Generate tests/recompiler/vfp_expected.inc from Python float arithmetic.

The VFP test suite pins IEEE-correct results against Python floats: every
operand is an exact hex float, Python computes the expected result with
IEEE-754 double arithmetic (single-precision results are rounded to float32
via struct, exact for add/sub/mul of float32 operands and used with pinned
value choices for div/sqrt), and the generated table is compiled into the
C++ harness. NaN results are emitted as a sentinel and checked with isnan().

Usage:  python3 tests/recompiler/tools/gen_vfp_expected.py [output.inc]
"""
import math
import struct
import sys

NAN64 = 0xFFFFFFFFFFFFFFFF
NAN32 = 0xFFFFFFFF


def d(x):
    """Exact double from a hex float literal string (or inf/-inf/nan)."""
    if x in ("inf", "-inf", "nan"):
        return float(x)
    try:
        return float.fromhex(x)
    except OverflowError:
        return float("inf") if not x.startswith("-") else float("-inf")


def f32(x):
    """Round a Python float to float32 and back (value float32 would hold)."""
    if math.isnan(x):
        return float("nan")
    mid = 3.4028235677973366e38  # round-to-nearest overflow threshold
    if x >= mid:
        return float("inf")
    if x <= -mid:
        return float("-inf")
    return struct.unpack("f", struct.pack("f", x))[0]


def bits64(x):
    if isinstance(x, float) and math.isnan(x):
        return NAN64
    return struct.unpack(">Q", struct.pack(">d", x))[0]


def bits32(x):
    if isinstance(x, float) and math.isnan(x):
        return NAN32
    return struct.unpack(">I", struct.pack(">f", x))[0]


def f32_op(op, a, b):
    """float32 arithmetic: exact for add/sub/mul; div/sqrt pinned choices."""
    a32, b32 = f32(a), f32(b)
    if op == "add":
        return f32(a32 + b32)
    if op == "sub":
        return f32(a32 - b32)
    if op == "mul":
        return f32(a32 * b32)
    if op == "div":
        return f32(safe_div(a32, b32))
    if op == "sqrt":
        return f32(math.sqrt(a32) if a32 >= 0 else float("nan"))
    raise AssertionError(op)


def safe_div(a, b):
    """IEEE division: Python raises on 0/0 and x/0; map to the IEEE result."""
    if b == 0:
        if a == 0 or math.isnan(a):
            return float("nan")
        return float("-inf") if math.copysign(1, a) != math.copysign(1, b) else float("inf")
    return a / b


def d_op(op, a, b):
    if op == "add":
        return a + b
    if op == "sub":
        return a - b
    if op == "mul":
        return a * b
    if op == "div":
        return safe_div(a, b)
    if op == "sqrt":
        if math.isnan(a) or a < 0:
            return float("nan")
        return math.sqrt(a)
    raise AssertionError(op)


# (op, a_hex, b_hex) - b ignored for sqrt; hex floats are exact values.
CASES = [
    ("add", "0x1p0", "0x1p1"),            # 1 + 2
    ("add", "0x1.8p0", "0x1.2p1"),        # 1.5 + 2.25
    ("add", "0x1.999999999999ap-4", "0x1.999999999999ap-4"),  # 0.1 + 0.2
    ("add", "-0x1p0", "0x1p0"),           # cancellation -> +0
    ("add", "-0x0p0", "-0x0p0"),          # -0 + -0 = -0
    ("add", "0x0p0", "-0x0p0"),           # +0 + -0 = +0
    ("add", "0x1p53", "0x1p0"),           # round to even -> 2^53
    ("add", "0x1p53", "0x1.8p1"),         # 2^53 + 3 -> 2^53+4
    ("add", "0x1p1000", "0x1p1000"),      # finite
    ("add", "0x1p1023", "0x1p1023"),      # overflow -> inf
    ("add", "0x1p-1074", "0x1p-1074"),    # subnormal + subnormal
    ("add", "0x1p0", "0x1p-1074"),        # inexact absorption
    ("add", "-0x1p0", "-0x1p0"),
    ("add", "inf", "-inf"),     # inf + -inf -> NaN
    ("sub", "0x1.2p1", "0x1p0"),          # 2.25 - 1
    ("sub", "0x1p53", "0x1p0"),           # round to even
    ("sub", "0x1p53", "0x1.8p1"),
    ("sub", "0x1p1", "0x1p1"),            # -> +0
    ("sub", "-0x0p0", "0x0p0"),           # -0 - +0 = -0
    ("sub", "0x1p0", "inf"),         # -> -inf
    ("sub", "inf", "inf"),      # inf - inf -> NaN
    ("sub", "0x1p-1074", "0x1p-1074"),    # -> +0
    ("sub", "-0x1p0", "0x1p-1074"),
    ("mul", "0x1p1", "0x1.8p1"),          # 2 * 3
    ("mul", "0x1.8p0", "0x1.8p0"),        # 1.5^2
    ("mul", "-0x1p1", "0x1.8p1"),
    ("mul", "0x1p-1", "0x1p-1"),
    ("mul", "0x1p900", "0x1p200"),        # overflow -> inf
    ("mul", "0x0p0", "inf"),         # 0 * inf -> NaN
    ("mul", "-0x1p0", "0x0p0"),           # -1 * +0 = -0
    ("mul", "0x1p-1074", "0x1p-1"),       # half of min subnormal -> ties to 0? 5e-324*0.5 = 2.47e-324 -> 0
    ("mul", "0x1p-1000", "0x1p-100"),     # underflow -> subnormal/0
    ("div", "0x1p0", "0x1.8p2"),          # 1 / 3
    ("div", "0x1.4p3", "0x1p2"),          # 10 / 4
    ("div", "-0x1p0", "0x0p0"),           # -1 / 0 = -inf
    ("div", "0x1p0", "0x0p0"),            # 1 / 0 = inf
    ("div", "0x0p0", "0x0p0"),            # NaN
    ("div", "inf", "inf"),      # inf / inf -> NaN
    ("div", "0x1p-1073", "0x1p1"),        # subnormal result
    ("div", "-0x1p0", "-0x0p0"),          # inf (same signs)
    ("sqrt", "0x1p1", "0x0p0"),           # sqrt 2
    ("sqrt", "0x1.2p2", "0x0p0"),         # sqrt 4.5
    ("sqrt", "0x0p0", "0x0p0"),
    ("sqrt", "-0x0p0", "0x0p0"),          # sqrt -0 = -0
    ("sqrt", "-0x1p0", "0x0p0"),          # NaN
    ("sqrt", "inf", "0x0p0"),
    ("sqrt", "0x1.8p1", "0x0p0"),         # sqrt 3
    ("sqrt", "0x1p-1074", "0x0p0"),       # sqrt of min subnormal
]

CASES32 = [
    ("add", "0x1p0", "0x1p1"),
    ("add", "0x1.99999ap-4", "0x1.99999ap-4"),
    ("add", "0x1p24", "0x1p0"),           # 2^24 + 1 -> ties to even (stays)
    ("add", "0x1p24", "0x1.8p1"),         # 2^24 + 3 -> 2^24+4
    ("add", "-0x0p0", "-0x0p0"),
    ("add", "0x1p-149", "0x1p-149"),      # min subnormal + min subnormal
    ("add", "0x1.fffffep127", "0x1.fffffep127"),  # -> inf
    ("add", "0x1p127", "-0x1p127"),
    ("add", "-0x1p0", "-0x1p1"),
    ("sub", "0x1.2p1", "0x1p0"),
    ("sub", "0x1p24", "0x1p0"),
    ("sub", "0x1p1", "0x1p1"),
    ("sub", "0x1p0", "inf"),          # -> -inf
    ("sub", "0x1p-149", "0x1p-149"),      # -> +0
    ("sub", "-0x0p0", "0x0p0"),
    ("mul", "0x1p1", "0x1.8p1"),
    ("mul", "0x1.8p0", "0x1.8p0"),
    ("mul", "0x1p70", "0x1p70"),          # -> inf
    ("mul", "0x0p0", "inf"),          # -> NaN
    ("mul", "0x1p-149", "0x1p-1"),        # -> 0 (ties to even)
    ("mul", "-0x1p0", "0x1p-149"),        # -> -min subnormal
    ("div", "0x1p0", "0x1.8p2"),
    ("div", "0x1.4p3", "0x1p2"),
    ("div", "-0x1p0", "0x0p0"),
    ("div", "0x0p0", "0x0p0"),
    ("div", "0x1p-148", "0x1p1"),         # subnormal
    ("div", "inf", "inf"),        # -> NaN
    ("sqrt", "0x1p1", "0x0p0"),
    ("sqrt", "-0x0p0", "0x0p0"),
    ("sqrt", "-0x1p0", "0x0p0"),
    ("sqrt", "0x1.2p2", "0x0p0"),
    ("sqrt", "0x1p-149", "0x0p0"),        # sqrt of min subnormal -> subnormal
]

# VCMP: (a_hex, b_hex, kind) kind: 'cmp' or 'cmpe'; NaN expectations for flags.
CMP_CASES = [
    ("0x1p0", "0x1p1"),                   # a < b
    ("0x1p1", "0x1p0"),                   # a > b
    ("0x1p0", "0x1p0"),                   # equal
    ("-0x0p0", "0x0p0"),                  # equal (+0 == -0)
    ("-0x1p0", "0x0p0"),                  # a < b
    ("0x1.999999999999ap-4", "0x1.999999999999ap-4"),
    ("nan", "0x1p0"),                     # unordered
    ("0x1p0", "nan"),
    ("inf", "0x1p1024"),                  # equal (inf == inf)
]

# VCVT f64 -> f32: (a_hex, want f32 bits or NAN32)
CVT_F64_F32 = [
    ("0x1p0", None),
    ("0x1.999999999999ap-4", None),       # 0.1 double -> float32 rounds
    ("0x1p-149", None),                   # min subnormal f32 exact? 2^-149 yes
    ("0x1p-150", None),                   # below f32 subnormal -> rounds
    ("0x1.fffffep127", None),             # FLT_MAX exact
    ("0x1.ffffffp127", None),             # rounds to inf
    ("-0x1.ffffffp127", None),
    ("0x1p-1074", None),                  # double subnormal -> 0
    ("0x1.0000000000001p0", None),        # rounds back to 1.0
    ("nan", None),
]

# VCVT to int (truncate toward zero, saturate): a_hex only; expected
# results are computed from Python's trunc() + saturation below.
CVT_TO_INT = [
    "0x1.e6p1",                   # 3.875 -> 3
    "-0x1.e6p1",                  # -3.875 -> -3 (u32 saturates to 0)
    "0x1p0",
    "0x0p0",
    "-0x0p0",
    "0x1.fffffffcp30",            # just below 2^31
    "0x1p31",                     # 2^31: s32 saturates
    "0x1p32",                     # 2^32: u32 saturates
    "-0x1p31",                    # -2^31 exact
    "-0x1.0000000000001p31",      # below -2^31: s32 saturates
    "0x1.8p0",                    # 1.5 -> 1 (toward zero)
    "-0x1.8p0",
    "0x1.fffffep30",              # near 2^31-1
    "nan",
]

# VCVT int -> float: (int value as uint32 bit pattern, signed interpretation)
CVT_FROM_INT = [
    (0x00000000, True),
    (0x00000001, True),
    (0xFFFFFFFF, True),                   # -1
    (0x7FFFFFFF, True),                   # 2147483647 -> f32 rounds to 2^31
    (0x80000000, True),                   # -2147483648
    (0x12345678, True),
    (0x00000000, False),
    (0xFFFFFFFF, False),                  # u32 max -> f32 rounds to 2^32
    (0x80000000, False),
    (0x00FFFFFF, False),                  # 2^24-1 exact
]


def emit():
    out = []
    w = out.append
    w("// Generated by tools/gen_vfp_expected.py - do not edit.")
    w("// IEEE-754 expected results computed with Python floats; NaN results")
    w("// are the sentinel below and are checked with isnan() in the harness.")
    w("#ifndef PSDS_TEST_VFP_EXPECTED_INC")
    w("#define PSDS_TEST_VFP_EXPECTED_INC")
    w("")
    w("struct VfpCase64 { unsigned long long a, b, want; };")
    w("struct VfpCase32 { unsigned int a, b, want; };")
    w("static const unsigned long long kNaN64 = 0xFFFFFFFFFFFFFFFFull;")
    w("static const unsigned int kNaN32 = 0xFFFFFFFFu;")
    w("")

    names = ["add", "sub", "mul", "div", "sqrt"]
    for op in names:
        rows = [(a, b) for (o, a, b) in CASES if o == op]
        w(f"static const VfpCase64 k{op.capitalize()}64[] = {{")
        for a, b in rows:
            av, bv = d(a), d(b)
            want = d_op(op, av, bv)
            w(f"    {{0x{bits64(av):016X}ull, 0x{bits64(bv):016X}ull, 0x{bits64(want):016X}ull}},"
              f" // {a} {op} {b if op != 'sqrt' else ''}")
        w("};")
        w("")

    for op in names:
        rows = [(a, b) for (o, a, b) in CASES32 if o == op]
        w(f"static const VfpCase32 k{op.capitalize()}32[] = {{")
        for a, b in rows:
            av, bv = f32(d(a)), f32(d(b))
            want = f32_op(op, av, bv)
            w(f"    {{0x{bits32(av):08X}u, 0x{bits32(bv):08X}u, 0x{bits32(want):08X}u}},"
              f" // {a} {op} {b if op != 'sqrt' else ''}")
        w("};")
        w("")

    # VCMP flags: N | Z | C | V in FPSCR bit positions 31..28.
    w("// VCMP expected FPSCR NZCV (bit31=N, 30=Z, 29=C, 28=V), then IOC bit 0.")
    w("struct VfpCmpCase { unsigned long long a, b; unsigned int nzcv; unsigned int ioc; };")
    w("static const VfpCmpCase kCmp64[] = {")
    for a, b in CMP_CASES:
        av = float("nan") if a == "nan" else (float("inf") if a == "inf" else d(a))
        bv = float("nan") if b == "nan" else (float("inf") if b == "inf" else d(b))
        un = math.isnan(av) or math.isnan(bv)
        if un:
            n, z, c, v = 0, 0, 1, 1
        else:
            n, z, c, v = int(av < bv), int(av == bv), int(av >= bv), 0
        nzcv = (n << 31) | (z << 30) | (c << 29) | (v << 28)
        w(f"    {{0x{bits64(av):016X}ull, 0x{bits64(bv):016X}ull, 0x{nzcv:08X}u, 0}},"
          f" // {a} vs {b}")
    w("};")
    w("")

    w("// VCVT.F32.F64: double input bits -> float32 result bits.")
    w("struct VfpCvtF64F32 { unsigned long long a; unsigned int want; };")
    w("static const VfpCvtF64F32 kCvtF64F32[] = {")
    for a, _ in CVT_F64_F32:
        av = float("nan") if a == "nan" else d(a)
        if math.isnan(av):
            want = NAN32
        elif av > 3.4028235677973366e38:
            want = 0x7F800000
        elif av < -3.4028235677973366e38:
            want = 0xFF800000
        else:
            want = bits32(f32(av))
        w(f"    {{0x{bits64(av):016X}ull, 0x{want:08X}u}}, // {a}")
    w("};")
    w("")

    w("// VCVT to S32/U32 (VCVT = truncate toward zero, saturating).")
    w("struct VfpCvtToInt { unsigned long long a; unsigned int want_s32; unsigned int want_u32; };")
    w("static const VfpCvtToInt kCvtToInt[] = {")
    for a in CVT_TO_INT:
        av = float("nan") if a == "nan" else d(a)
        if math.isnan(av):
            got_s = got_u = 0
        else:
            t = math.trunc(av)
            got_s = (min(max(t, -2147483648), 2147483647)) & 0xFFFFFFFF
            got_u = (min(max(t, 0), 4294967295)) & 0xFFFFFFFF
        w(f"    {{0x{bits64(av):016X}ull, 0x{got_s:08X}u, 0x{got_u:08X}u}}, // {a}")
    w("};")
    w("")

    w("// VCVT from S32/U32: int bit pattern -> double and float32 results.")
    w("struct VfpCvtFromInt { unsigned int iv; int is_signed;")
    w("    unsigned long long want_f64; unsigned int want_f32; };")
    w("static const VfpCvtFromInt kCvtFromInt[] = {")
    for iv, signed in CVT_FROM_INT:
        val = (iv - (1 << 32)) if (signed and iv >= 0x80000000) else iv
        w64 = bits64(float(val))
        w32 = bits32(f32(float(val)))
        w(f"    {{0x{iv:08X}u, {'1' if signed else '0'}, 0x{w64:016X}ull, 0x{w32:08X}u}},"
          f" // {val}")
    w("};")
    w("")

    counts = {op: len([1 for (o, _, _) in CASES if o == op]) for op in names}
    w(f"#define VFP_EXPECTED_COUNT_64 {sum(counts.values())}u")
    w("")
    w("#endif // PSDS_TEST_VFP_EXPECTED_INC")
    return "\n".join(out) + "\n"


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else "vfp_expected.inc"
    with open(target, "w") as f:
        f.write(emit())
    print(f"wrote {target}")


if __name__ == "__main__":
    main()