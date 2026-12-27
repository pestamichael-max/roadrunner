#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""The tests of Roadrunner.

Purpose.  To show that the auditor accepts what is sound, and, which matters
more, that it refuses what is not, even when every digest is genuine.
Design.   A second writer of the export format is written here in Python, from
the published page, so that forged files can be made with true digests.  Terms
are nested tuples.  Each case states the exit status and the verdicts due.
Sources.  anthropics/rattle at 3237c14: antt/docs/export-format.md, and
tests/vectors.file.txt, which is copied from antt/crates/antt-export/tests.

Usage: check.py PROGRAM
"""

import hashlib
import pathlib
import random
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent


# ---- Primitives and terms ----

def u32(n):
    """Return N as four little-endian bytes."""
    return struct.pack("<I", n)


def u64(n):
    """Return N as eight little-endian bytes."""
    return struct.pack("<Q", n)


def raw(b):
    """Return the bytes B behind their length."""
    return u64(len(b)) + b


def text(s):
    """Return the string S as the format writes it."""
    return raw(s.encode())


def level(l):
    """Encode a level, given as an integer or as (constant, {param: n})."""
    c, ps = l if isinstance(l, tuple) else (l, {})
    return (u64(c) + u32(len(ps))
            + b"".join(u32(p) + u64(n) for p, n in sorted(ps.items())))


def P(i, n=0):
    """The level of parameter I raised by N."""
    return (n, HashableDict({i: n}))


class HashableDict(dict):
    """A dictionary that may stand inside a tuple used as a key."""

    def __hash__(self):
        return hash(tuple(sorted(self.items())))


def Var(i): return ("Var", i)
def Def(n, *ls): return ("Ref", 2, n, ls)
def Data(n, *ls): return ("Ref", 13, n, ls)
def Record(n, *ls): return ("Ref", 16, n, ls)
def Let(a, t, u): return ("Node", 3, a, t, u)
def The(a, t): return ("Node", 4, a, t)
def Type(l=0): return ("Type", l)
def Pi(a, b): return ("Node", 6, a, b)
def Lam(b): return ("Node", 7, b)
def App(f, *xs):
    """Apply F to each of XS in turn."""
    for x in xs:
        f = ("Node", 8, f, x)
    return f
def RecTy(*fs): return ("Fields", 9, fs)
def Rec(*fs): return ("Fields", 10, fs)
def Proj(r, n): return ("Proj", r, n)
def Con(s, c, *xs): return ("Con", s, c, xs)
def Cubical(tag, *ks): return ("Cubical", tag, ks)


def stream(t, share=True):
    """Encode the root T with its END byte.  Unless SHARE, repeat trees in
    full, which the format forbids."""
    seen = {}

    def go(t):
        if share and t in seen:
            return b"\0" + u32(seen[t])
        seen.setdefault(t, len(seen))
        k = t[0]
        if k == "Var":
            return b"\1" + u32(t[1])
        if k == "Ref":
            return (bytes([t[1]]) + text(t[2]) + u32(len(t[3]))
                    + b"".join(map(level, t[3])))
        if k == "Type":
            return b"\5" + level(t[1])
        if k == "Node":
            return bytes([t[1]]) + b"".join(map(go, t[2:]))
        if k == "Fields":
            return (bytes([t[1]]) + u32(len(t[2]))
                    + b"".join(text(n) + go(x) for n, x in t[2]))
        if k == "Proj":
            return b"\13" + go(t[1]) + text(t[2])
        if k == "Con":
            return (b"\17" + text(t[1]) + text(t[2]) + u32(len(t[3]))
                    + b"".join(map(go, t[3])))
        if k == "Cubical":
            return bytes([t[1]]) + u32(len(t[2])) + b"".join(map(go, t[2]))
        raise ValueError(k)

    return go(t) + b"\xff"


def names_in(t):
    """Yield every name of an item that T mentions."""
    if isinstance(t, tuple):
        if t and t[0] == "Ref":
            yield t[2]
        elif t and t[0] == "Con":
            yield t[1]
        for x in t:
            yield from names_in(x)


# ---- Items and files ----

class File:
    """Writes a session item by item."""

    def __init__(self):
        self.items, self.owner = [], {}

    def _add(self, kind, name, admission, messages, terms, arity, extra=b"",
             mentions=None):
        number = len(self.items)
        self.owner.setdefault(name, number)
        if mentions is None:
            mentions = sorted({self.owner.get(n, 0) for t in terms
                               for n in names_in(t)} - {number})
        fields = (u32(arity) + b"".join(text("l%d" % i) for i in range(arity))
                  + u32(len(mentions)) + b"".join(map(u32, mentions)) + extra)
        self.items.append(
            bytes([kind]) + text(name) + u32(number) + bytes([admission])
            + b"".join(hashlib.sha256(m).digest() + raw(m) for m in messages)
            + raw(fields))
        return self

    def define(self, name, type_, body, arity=0, share=True, mentions=None):
        """Add a definition; a BODY of None makes it an axiom."""
        face = text("antt def iface") + u32(arity) + stream(type_, share)
        inner = (text("antt def assumed") if body is None
                 else text("antt def body") + stream(body, share))
        return self._add(1, name, 2 if body is None else 1, [face, inner],
                         [type_, body], arity, mentions=mentions)

    def record(self, name, universe, formation, params, fields, arity=0):
        """Add a record declaration."""
        tele = lambda es: u32(len(es)) + b"".join(
            text(n) + stream(t) for n, t in es)
        m = (text("antt record decl") + text(name) + u32(arity)
             + level(universe) + stream(formation) + tele(params)
             + tele(fields))
        return self._add(3, name, 1, [m],
                         [formation] + [t for _, t in params + fields], arity)

    def nat(self):
        """Add the natural numbers.  The derived eliminator is a dummy, since
        the program under test decodes it and defers its judgement."""
        N, dummy = Data("N"), Type()
        m = (text("antt data decl") + u32(0) + level(0) + u32(1) + text("N")
             + u32(0) + stream(Type()) + stream(dummy) + u32(2))
        for name, type_ in (("zero", N), ("suc", Pi(N, N))):
            m += (text(name) + u32(0) + u32(0) + stream(type_)
                  + stream(dummy) * 3)
        no_terms = u32(0)
        extra = (u32(0) + u32(2)
                 + u32(0) + no_terms
                 + u32(1) + text("n") + stream(N) + b"\1" + u32(0) + u32(0)
                 + no_terms + no_terms)
        return self._add(2, "N", 1, [m], [], 0, extra)

    def indexed(self):
        """Add E : N -> Type, whose one constructor is `here : E zero'."""
        dummy, zero = Type(), Con("N", "zero")
        here = App(Data("E"), zero)
        formation = Pi(Data("N"), Type())
        m = (text("antt data decl") + u32(0) + level(0) + u32(1) + text("E")
             + u32(1) + stream(formation) + stream(dummy) + u32(1)
             + text("here") + u32(0) + u32(0) + stream(here)
             + stream(dummy) * 3)
        extra = u32(0) + u32(1) + u32(0) + u32(1) + stream(zero)
        return self._add(2, "E", 1, [m], [formation, here], 0, extra)

    def bytes(self):
        """Return the whole file."""
        return (text("antt stored items 2") + text("tests/check.py")
                + text("by hand") + b"\0" + u32(len(self.items))
                + b"".join(self.items))


# ---- Running ----

PROGRAM = None
FAILURES = 0
COUNT = 0


def run(data, *options):
    """Audit DATA; return the exit status and what was printed."""
    with tempfile.NamedTemporaryFile() as f:
        f.write(data)
        f.flush()
        r = subprocess.run([PROGRAM, *options, f.name], capture_output=True,
                           timeout=120)
    return r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace")


def case(what, f, status, *wanted, options=()):
    """Demand of F's audit the exit STATUS and each of the WANTED strings."""
    global FAILURES, COUNT
    COUNT += 1
    data = f if isinstance(f, bytes) else f.bytes()
    got, out = run(data, *options)
    squeezed = " ".join(out.split())
    if got != status or any(w not in squeezed for w in wanted):
        FAILURES += 1
        print("FAIL: %s\n  wanted %d %s, got %d:\n%s"
              % (what, status, wanted, got, out))
    else:
        print("ok:   %s" % what)


ID_TYPE = Pi(Type(P(0)), Pi(Var(0), Var(1)))
ID = Lam(Lam(Var(0)))
NAT = Pi(Type(), Pi(Pi(Var(0), Var(1)), Pi(Var(1), Var(2))))


def church(n):
    """The Church numeral N."""
    t = Var(0)
    for _ in range(n):
        t = App(Var(1), t)
    return Lam(Lam(Lam(t)))


def lawful():
    """What is sound must be accepted."""
    case("a polymorphic identity, used at two levels",
         File().define("id", ID_TYPE, ID, 1)
         .define("use", Pi(Type(), Type()),
                 App(Def("id", 1), Type())), 0, "2 verified")
    case("let and annotation",
         File().define("f", Pi(Type(), Type()),
                       Lam(Let(Type(), Var(0), The(Type(), Var(0))))), 0)
    add = Lam(Lam(Lam(Lam(Lam(App(
        Var(4), Var(2), Var(1), App(Var(3), Var(2), Var(1), Var(0))))))))
    eq = Pi(NAT, Pi(NAT, Type(1)))
    leibniz = Lam(Lam(Pi(Pi(NAT, Type()), Pi(App(Var(0), Var(2)),
                                             App(Var(1), Var(2))))))
    two_and_two = (File().define("add", Pi(NAT, Pi(NAT, NAT)), add)
                   .define("Eq", eq, leibniz))
    # NAT inhabits Type 1, so predicates upon it are Pi (NAT, Type 0).
    refl = Lam(Lam(Var(0)))
    case("two and two are four, by computation",
         two_and_two.define("thm", App(Def("Eq"), App(
             Def("add"), church(2), church(2)), church(4)), refl), 0,
         "3 verified")
    case("two and two are not five",
         File().define("add", Pi(NAT, Pi(NAT, NAT)), add)
         .define("Eq", eq, leibniz)
         .define("thm", App(Def("Eq"), App(
             Def("add"), church(2), church(2)), church(5)), refl), 1,
         "REFUSED thm")
    pair = RecTy(("a", Type()), ("b", Var(0)))
    case("eta for records",
         File().define("eta", Pi(Pi(pair, Type(0)), Pi(pair, Pi(
             App(Var(1), Var(0)),
             App(Var(2), Rec(("a", Proj(Var(1), "a")),
                             ("b", Proj(Var(1), "b"))))))),
             Lam(Lam(Lam(Var(0))))), 0)
    case("eta for functions",
         File().define("eta", Pi(Pi(Pi(Type(), Type()), Type()), Pi(
             Pi(Type(), Type()), Pi(App(Var(1), Var(0)),
                                    App(Var(2), Lam(App(Var(2), Var(0))))))),
             Lam(Lam(Lam(Var(0))))), 0)
    unit = RecTy()
    case("any two elements of the empty record are equal",
         File().define("u", Pi(Pi(unit, Type()), Pi(unit, Pi(unit, Pi(
             App(Var(2), Var(1)), App(Var(3), Var(1)))))),
             Lam(Lam(Lam(Lam(Var(0)))))), 0)
    case("a declared record, made and projected",
         File().record("Box", P(0), Pi(Type(P(0)), Type(P(0))),
                       [("A", Type(P(0)))], [("it", Var(0))], 1)
         .define("mk", Pi(Type(), Pi(Var(0), App(Record("Box", 0), Var(1)))),
                 Lam(Lam(Rec(("it", Var(0))))))
         .define("un", Pi(Type(), Pi(App(Record("Box", 0), Var(0)), Var(1))),
                 Lam(Lam(Proj(Var(0), "it")))), 0, "3 verified")


def partial():
    """What was not judged must never be called verified."""
    N = Data("N")
    case("a use of data is conditional",
         File().nat().define("one", N, Con("N", "suc", Con("N", "zero"))), 3,
         "conditional one -- rests on N")
    case("a use of an axiom is conditional, at any remove",
         File().define("false", Pi(Type(), Var(0)), None)
         .define("x", Pi(Type(), Var(0)), Def("false"))
         .define("y", Pi(Type(), Var(0)), Def("x")), 3,
         "assumed false", "conditional x", "conditional y")
    line = Cubical(35, Cubical(51, Type(), Cubical(41)))
    case("a cubical form is deferred",
         File().define("p", Type(1), line), 3, "deferred p -- uses Ext")
    case("the limit of steps yields no verdict",
         File().define("id", ID_TYPE, ID, 1), 3, "deferred id",
         options=("-s", "3"))


def unlawful():
    """What is ill typed must be refused, though its digests are true."""
    N = Data("N")
    bad = [
        ("Type 0 in Type 0", Type(), Type()),
        ("universes are not cumulative", Type(2), Type()),
        ("a function type in too small a universe", Type(),
         Pi(Type(), Var(0))),
        ("a proof of falsehood by the identity", Pi(Type(), Var(0)),
         Lam(Var(0))),
        ("self-application", Pi(Type(), Type()),
         Lam(App(Var(0), Var(0)))),
        ("a projection from a type", Type(1), Proj(Type(), "a")),
        ("a field misnamed", RecTy(("a", Type(1))), Rec(("b", Type()))),
        ("a field missing", RecTy(("a", Type(1))), Rec()),
        ("a field ill typed", RecTy(("a", Type(1)), ("b", Var(0))),
         Rec(("a", Type()), ("b", Type(3)))),
        ("a false annotation", Type(1), The(Type(1), Type(1))),
        ("an unchecked let", Type(1), Let(Type(), Type(), Type())),
        ("a type that is no type", Lam(Var(0)), Type()),
        ("a function where a type is due", Type(1), Pi(Lam(Var(0)), Type())),
    ]
    for what, type_, body in bad:
        case("refused: " + what, File().define("bad", type_, body), 1,
             "REFUSED bad")
    case("refused: a constructor of another type",
         File().nat().define("bad", Type(), Con("N", "zero")), 1,
         "REFUSED bad")
    case("refused: a constructor's field ill typed",
         File().nat().define("bad", N, Con("N", "suc", Type())), 1,
         "REFUSED bad")
    case("refused: one variable for another",
         File().define("bad", Pi(Type(), Pi(Type(), Pi(Var(1), Var(1)))),
                       Lam(Lam(Lam(Var(0))))), 1, "REFUSED bad")
    one = Con("N", "suc", Con("N", "zero"))
    case("accepted: a constructor at its own index",
         File().nat().indexed().define(
             "x", App(Data("E"), Con("N", "zero")), Con("E", "here")), 3,
         "conditional x")
    case("refused: a constructor at another index",
         File().nat().indexed().define(
             "bad", App(Data("E"), one), Con("E", "here")), 1, "REFUSED bad")
    case("refused: one constructor for another",
         File().nat().define("bad", Pi(Pi(N, Type()), Pi(
             App(Var(0), Con("N", "zero")), App(Var(1), one))),
             Lam(Lam(Var(0)))), 1, "REFUSED bad")
    case("refused: one record at two levels",
         File().record("U", 1, Type(1), [], [("A", Type())], 1).define(
             "bad", Pi(Record("U", 0), Record("U", 1)), Lam(Var(0))), 1,
         "REFUSED bad")
    case("refused: a level ill instantiated",
         File().define("id", ID_TYPE, ID, 1)
         .define("bad", Pi(Type(), Type()), App(Def("id", 0), Type())), 1,
         "REFUSED bad")
    case("refused: a record too large for its universe",
         File().record("R", 0, Type(), [], [("A", Type())]), 1, "REFUSED R")
    case("refused: a record whose formation lies about its universe",
         File().record("R", 1, Type(), [], [("A", Type())]), 1, "REFUSED R")
    case("refused: a record whose formation lies about its parameters",
         File().record("R", 1, Pi(Type(1), Type(1)), [("A", Type())], []), 1,
         "REFUSED R")


def malformed():
    """Departures from the format must be found, and named."""
    good = File().define("id", ID_TYPE, ID, 1)
    data = good.bytes()
    case("a byte within a message is changed",
         data.replace(b"antt def iface", b"antt def ifacf"), 2, "digest")
    case("the file is cut short", data[:-1], 2, "end of data")
    case("the file runs on", data + b"\0", 2, "trailing")
    case("a part is no session",
         data.replace(text("antt stored items 2"),
                      text("antt stored items 2, a part")), 2, "part")
    f = lambda: File()
    case("a variable is unbound", f().define("x", Type(1), Var(0)), 2,
         "unbound")
    case("a tree is written twice",
         f().define("x", Pi(Type(), Type()), Lam(Var(0)), share=False), 2,
         "repeated tree")
    case("a definition cites itself",
         f().define("x", Pi(Type(), Var(0)), Def("x")), 2, "itself")
    case("a definition cites a later one",
         f().define("x", Type(1), Def("y")).define("y", Type(1), Type()), 2,
         "no earlier item")
    case("a name is used twice",
         f().define("x", Type(1), Type()).define("x", Type(1), Type()), 2,
         "taken")
    case("an axiom hides from the mentions",
         f().define("ax", Pi(Type(), Var(0)), None)
         .define("x", Pi(Type(), Var(0)), Def("ax"), mentions=[]), 2,
         "mentions")
    case("a level is unsaturated",
         f().define("x", Type((9, HashableDict())),
                    Type((0, HashableDict({0: 1}))), 1), 2, "saturation")
    case("a wrong number of levels",
         f().define("x", ID_TYPE, ID, 1).define("y", ID_TYPE, Def("x"), 1), 2,
         "levels")
    case("an axiom is said to be checked",
         f().define("ax", Pi(Type(), Var(0)), None).bytes().replace(
             text("ax") + u32(0) + b"\2", text("ax") + u32(0) + b"\1"), 2,
         "admission")
    deep = Type()
    for _ in range(300):
        deep = Pi(Type(), deep)
    case("a term of moderate depth is read", f().define("x", Type(1), deep),
         0)


def genuine():
    """The sample that Rattle publishes for the writers of readers."""
    data = bytes.fromhex(
        (HERE / "vectors.file.txt").read_text().replace("\n", ""))
    case("Rattle's own sample", data, 3, "27 digests", "3 verified",
         "3 conditional", "10 deferred", "0 refused", "verified id",
         "verified at1", "verified R", "conditional first")
    return data


def rehash(data):
    """Repair every digest in DATA, so that a mutation reaches the decoder
    and the judge.  A digest stands 40 bytes before its message, whose text
    begins with a tag that is known."""
    out = bytearray(data)
    at = 0
    while (at := data.find(b"antt ", at)) >= 0:
        start = at - 8
        head = start - 8
        if head >= 32:
            size = struct.unpack("<Q", out[head:start])[0]
            if 0 < size <= len(out) - start:
                out[head - 32:head] = hashlib.sha256(
                    out[start:start + size]).digest()
        at += 1
    return bytes(out)


def hostile(data, rounds):
    """Mutilate DATA at random.  The program must end in good order, with one
    of its own statuses, and must never call the whole file verified."""
    global FAILURES, COUNT
    COUNT += 1
    dice = random.Random(20261222)  # Fixed, that a failure may be repeated.
    tally = {}
    for i in range(rounds):
        b = bytearray(data)
        for _ in range(dice.randint(1, 3)):
            b[dice.randrange(len(b))] = dice.choice(
                [0, 1, 255, dice.randrange(256)])
        status, out = run(rehash(bytes(b)), "-q", "-s", "200000")
        tally[status] = tally.get(status, 0) + 1
        if status not in (1, 2, 3):
            FAILURES += 1
            print("FAIL: mutation %d ended with %d:\n%s"
                  % (i, status, out[:2000]))
            return
    print("ok:   %d mutilated files, by exit status: %s"
          % (rounds, dict(sorted(tally.items()))))


def main():
    """Run every test; the exit status tells whether all passed."""
    global PROGRAM
    if len(sys.argv) != 2:
        sys.exit("usage: check.py PROGRAM")
    PROGRAM = sys.argv[1]
    lawful()
    partial()
    unlawful()
    malformed()
    hostile(genuine(), 3000)
    print("%d tests, %d failures" % (COUNT, FAILURES))
    sys.exit(1 if FAILURES else 0)


if __name__ == "__main__":
    main()
