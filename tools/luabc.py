# -*- coding: utf-8 -*-
"""luabc.py : lecture / ecriture de bytecode Lua 5.1 (format standard 0x00).

Sert a gwld_tool.py pour les jeux Singe livres compiles (American Laser Games,
Hypseus "Multiplayer Edition") : conversion des nombres double -> float (Lua de la
console) et decoupage en fonctions chargees a la demande. Aucun dechiffrement :
seul le format standard est accepte."""
import struct

# opcodes Lua 5.1
OPN = ("MOVE LOADK LOADBOOL LOADNIL GETUPVAL GETGLOBAL GETTABLE SETGLOBAL SETUPVAL SETTABLE "
       "NEWTABLE SELF ADD SUB MUL DIV MOD POW UNM NOT LEN CONCAT JMP EQ LT LE TEST TESTSET CALL "
       "TAILCALL RETURN FORLOOP FORPREP TFORLOOP SETLIST CLOSE CLOSURE VARARG").split()
OP = {n: i for i, n in enumerate(OPN)}


def dec(i):
    """instruction -> (op, A, B, C, Bx, sBx)"""
    op = i & 0x3F
    a = (i >> 6) & 0xFF
    c = (i >> 14) & 0x1FF
    b = (i >> 23) & 0x1FF
    bx = (i >> 14) & 0x3FFFF
    return op, a, b, c, bx, bx - 131071


def enc_abc(op, a, b, c):
    return op | (a << 6) | (c << 14) | (b << 23)


def enc_abx(op, a, bx):
    return op | (a << 6) | (bx << 14)


class Proto:
    def __init__(self):
        self.source = None
        self.line, self.lastline = 0, 0
        self.nups, self.nparams, self.vararg, self.maxstack = 0, 0, 0, 2
        self.code = []
        self.k = []          # None / bool / float / bytes (chaine sans le 0 final)
        self.p = []
        self.lineinfo, self.locvars, self.upvals = [], [], []


def _keystream(seed, n):
    """flux ChaCha20 (RFC 8439, compteur 0), cle + nonce tires de seed par SplitMix64"""
    M64, M32 = (1 << 64) - 1, 0xFFFFFFFF
    raw, x = b"", seed
    for _ in range(6):
        x = (x + 0x9E3779B97F4A7C15) & M64
        z = ((x ^ (x >> 30)) * 0xBF58476D1CE4E5B9) & M64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & M64
        raw += struct.pack("<Q", z ^ (z >> 31))
    base = list(struct.unpack("<4I", b"expand 32-byte k")) + list(struct.unpack("<8I", raw[:32]))
    tail = list(struct.unpack("<3I", raw[32:44]))
    out = bytearray()
    for cnt in range((n + 63) // 64):
        init = base + [cnt] + tail
        w = init[:]
        for r in range(20):
            for i in range(4):
                o = r & 1
                a, b, c, d = i, 4 + (i + o) % 4, 8 + (i + 2 * o) % 4, 12 + (i + 3 * o) % 4
                for s1, s2 in ((16, 12), (8, 7)):
                    w[a] = (w[a] + w[b]) & M32; t = w[d] ^ w[a]; w[d] = (t << s1 | t >> (32 - s1)) & M32
                    w[c] = (w[c] + w[d]) & M32; t = w[b] ^ w[c]; w[b] = (t << s2 | t >> (32 - s2)) & M32
        out += struct.pack("<16I", *[(u + v) & M32 for u, v in zip(w, init)])
    return bytes(out)


class Reader:
    """format 0 = standard ; format 0x0F = celui d'Hypseus (Cops) : code et chaines masques, graine dans l'en-tete"""
    def unmask(self, v):
        if self.seed is None or not v:
            return v
        if len(v) > len(self.ks):
            self.ks = _keystream(self.seed, max(len(v), 2 * len(self.ks), 4096))
        n = len(v)
        return (int.from_bytes(v, "little") ^ int.from_bytes(self.ks[:n], "little")).to_bytes(n, "little")

    def __init__(self, b):
        self.b, self.p = b, 0
        self.seed, self.ks = None, b""
        h = b[:12]
        if h[:4] != b"\x1bLua" or h[4] != 0x51:
            raise ValueError("pas du bytecode Lua 5.1")
        if h[5] not in (0, 0x0F):
            raise ValueError("format Lua non standard (0x%02X)" % h[5])
        self.le = h[6] == 1
        self.si, self.ss, self.sn, self.nb, self.integral = h[7], h[8], h[9], h[10], h[11]
        if not self.le or self.si != 4 or self.sn != 4 or self.ss not in (4, 8) or self.integral:
            raise ValueError("en-tete Lua inattendu " + h.hex())
        self.p = 12
        if h[5] == 0x0F:
            typ, flags, seed = struct.unpack_from("<3I", b, 12)
            self.p = 24
            if typ != 0x0F:
                raise ValueError("version de bytecode inconnue")
            if flags & 0x0F == 0x0F:
                self.seed = seed

    def u(self, n):
        v = int.from_bytes(self.b[self.p:self.p + n], "little"); self.p += n; return v

    def i32(self):
        return self.u(4)

    def s(self):
        n = self.u(self.ss)
        if n == 0:
            return None
        v = self.b[self.p:self.p + n - 1]; self.p += n
        return self.unmask(v)

    def num(self):
        if self.nb == 8:
            v = struct.unpack_from("<d", self.b, self.p)[0]
        else:
            v = struct.unpack_from("<f", self.b, self.p)[0]
        self.p += self.nb
        return v

    def proto(self):
        f = Proto()
        f.source = self.s()
        f.line, f.lastline = self.i32(), self.i32()
        f.nups, f.nparams, f.vararg, f.maxstack = self.b[self.p:self.p + 4]; self.p += 4
        n = self.i32()
        f.code = list(struct.unpack("<%dI" % n, self.unmask(self.b[self.p:self.p + 4 * n]))); self.p += 4 * n
        for _ in range(self.i32()):
            t = self.b[self.p]; self.p += 1
            if t == 0: f.k.append(None)
            elif t == 1: f.k.append(bool(self.b[self.p])); self.p += 1
            elif t == 3: f.k.append(float(self.num()))
            elif t == 4: f.k.append(self.s())
            else: raise ValueError("constante de type %d" % t)
        f.p = [self.proto() for _ in range(self.i32())]
        f.lineinfo = [self.i32() for _ in range(self.i32())]
        f.locvars = [(self.s(), self.i32(), self.i32()) for _ in range(self.i32())]
        f.upvals = [self.s() for _ in range(self.i32())]
        return f


def load(b):
    r = Reader(b)
    f = r.proto()
    if r.p != len(b):
        raise ValueError("octets en trop apres la fonction principale")
    return f


class Writer:
    """bytecode de la console : float 4 octets, size_t 4, sans infos de debug"""
    HDR = bytes([0x1B, 0x4C, 0x75, 0x61, 0x51, 0, 1, 4, 4, 4, 4, 0])

    def __init__(self):
        self.o = bytearray(self.HDR)

    def i32(self, v):
        self.o += struct.pack("<I", v & 0xFFFFFFFF)

    def s(self, v):
        if v is None:
            self.i32(0)
        else:
            self.i32(len(v) + 1); self.o += v + b"\0"

    def proto(self, f, strip=True):
        self.s(None if strip else f.source)
        self.i32(f.line); self.i32(f.lastline)
        self.o += bytes([f.nups, f.nparams, f.vararg, f.maxstack])
        self.i32(len(f.code))
        for c in f.code:
            self.i32(c)
        self.i32(len(f.k))
        for v in f.k:
            if v is None: self.o.append(0)
            elif isinstance(v, bool): self.o += bytes([1, int(v)])
            elif isinstance(v, float): self.o.append(3); self.o += struct.pack("<f", v)
            else: self.o.append(4); self.s(v)
        self.i32(len(f.p))
        for p in f.p:
            self.proto(p, strip)
        self.i32(0); self.i32(0); self.i32(0)   # debug retire


def dump(f):
    w = Writer(); w.proto(f); return bytes(w.o)


def float_issues(f, path="main"):
    """constantes dont la valeur change en float (entiers > 2^24 surtout)"""
    out = []
    for v in f.k:
        if isinstance(v, float) and v == v and abs(v) < 3e38:
            if struct.unpack("<f", struct.pack("<f", v))[0] != v and v == int(v):
                out.append((path, v))
    for i, p in enumerate(f.p):
        out += float_issues(p, f"{path}/{i}")
    return out


def size(f):
    return len(dump(f)) - 12


def toplevel_globals(main):
    """fonctions de premier niveau : [(index du proto, nom global, pc du CLOSURE, pc du SETGLOBAL)]
    seulement les 'CLOSURE r, i ; SETGLOBAL r, "nom"' sans upvalue."""
    out = []
    c = main.code
    for pc, ins in enumerate(c):
        op, a, b, cc, bx, _ = dec(ins)
        if op != OP["CLOSURE"]:
            continue
        p = main.p[bx]
        if p.nups or pc + 1 >= len(c):
            continue
        op2, a2, _, _, bx2, _ = dec(c[pc + 1])
        if op2 == OP["SETGLOBAL"] and a2 == a and isinstance(main.k[bx2], bytes):
            out.append((bx, main.k[bx2].decode("latin1"), pc, pc + 1))
    return out


# ------------------------------------------------------------------ fabrication
def stub_proto(name):
    """function(...) return __gwlz("name", ...) end"""
    f = Proto()
    f.vararg, f.maxstack = 2, 3
    f.k = [b"__gwlz", name.encode("latin1")]
    f.code = [enc_abx(OP["GETGLOBAL"], 0, 0), enc_abx(OP["LOADK"], 1, 1),
              enc_abc(OP["VARARG"], 2, 0, 0), enc_abc(OP["TAILCALL"], 0, 0, 0),
              enc_abc(OP["RETURN"], 0, 0, 0)]
    return f


def define_chunk(name, proto):
    """chunk principal : name = <proto> (fonction sans upvalue)"""
    f = Proto()
    f.vararg, f.maxstack = 2, 2
    f.k = [name.encode("latin1")]
    f.p = [proto]
    f.code = [enc_abx(OP["CLOSURE"], 0, 0), enc_abx(OP["SETGLOBAL"], 0, 0), enc_abc(OP["RETURN"], 0, 1, 0)]
    return f


# ------------------------------------------------------------ execution symbolique
class Fail(Exception):
    pass


class Table:
    __slots__ = ("d",)

    def __init__(self):
        self.d = {}


def run_constant(f, limit=20000000):
    """Execute une fonction faite seulement de tables constantes, boucles for et
    arithmetique. Rend (ordre des globales ecrites, {nom: valeur}). Fail sinon."""
    R = [None] * 256
    G, order = {}, []
    K = f.k
    code = f.code
    pc, steps = 0, 0

    def rk(x):
        return K[x - 256] if x >= 256 else R[x]

    def num(v):
        if not isinstance(v, float):
            raise Fail("pas un nombre")
        return v

    def key(v):
        if isinstance(v, float):
            if v != v: raise Fail("cle NaN")
            return v
        if isinstance(v, bytes):
            return v
        raise Fail("cle")

    while True:
        steps += 1
        if steps > limit:
            raise Fail("trop long")
        op, a, b, c, bx, sbx = dec(code[pc]); pc += 1
        n = OPN[op]
        if n == "MOVE": R[a] = R[b]
        elif n == "LOADK": R[a] = K[bx]
        elif n == "LOADBOOL":
            R[a] = bool(b)
            if c: pc += 1
        elif n == "LOADNIL":
            for r in range(a, b + 1): R[r] = None
        elif n == "GETGLOBAL":
            nm = K[bx]
            if nm not in G: raise Fail("lit la globale " + nm.decode("latin1"))
            R[a] = G[nm]
        elif n == "SETGLOBAL":
            nm = K[bx]
            if nm not in G: order.append(nm)
            G[nm] = R[a]
        elif n == "NEWTABLE": R[a] = Table()
        elif n == "SETTABLE":
            t = R[a]
            if not isinstance(t, Table): raise Fail("index sur non-table")
            k, v = key(rk(b)), rk(c)
            if v is None: t.d.pop(k, None)
            else: t.d[k] = v
        elif n == "GETTABLE":
            t = R[b]
            if not isinstance(t, Table): raise Fail("index sur non-table")
            R[a] = t.d.get(key(rk(c)))
        elif n == "SETLIST":
            if b == 0: raise Fail("SETLIST ouvert")
            if c == 0:
                c = code[pc]; pc += 1
            t = R[a]
            for i in range(1, b + 1):
                v = R[a + i]
                k = float((c - 1) * 50 + i)
                if v is None: t.d.pop(k, None)
                else: t.d[k] = v
        elif n in ("ADD", "SUB", "MUL", "DIV", "MOD"):
            x, y = num(rk(b)), num(rk(c))
            if n == "ADD": R[a] = x + y
            elif n == "SUB": R[a] = x - y
            elif n == "MUL": R[a] = x * y
            elif n == "DIV":
                if y == 0: raise Fail("division par 0")
                R[a] = x / y
            else:
                if y == 0: raise Fail("modulo 0")
                R[a] = x - (x // y) * y
        elif n == "UNM": R[a] = -num(R[b])
        elif n == "JMP": pc += sbx
        elif n == "FORPREP":
            R[a] = num(R[a]) - num(R[a + 2]); num(R[a + 1]); pc += sbx
        elif n == "FORLOOP":
            st = R[a + 2]
            R[a] += st
            if (R[a] <= R[a + 1]) if st > 0 else (R[a] >= R[a + 1]):
                pc += sbx; R[a + 3] = R[a]
        elif n == "RETURN":
            if b != 1: raise Fail("rend une valeur")
            return order, G
        else:
            raise Fail("instruction " + n)


# ------------------------------------------------------- decoupage d'une chaine if/elseif
RK_B = {"SETTABLE", "ADD", "SUB", "MUL", "DIV", "MOD", "POW", "EQ", "LT", "LE"}
RK_C = {"SETTABLE", "GETTABLE", "SELF", "ADD", "SUB", "MUL", "DIV", "MOD", "POW", "EQ", "LT", "LE"}
JUMPS = {"JMP", "FORLOOP", "FORPREP"}


def _remap_consts(f, code):
    """code (liste d'instructions de f) -> (nouveau code, nouvelles constantes) : seules
    les constantes utilisees sont gardees, celles des operandes RK en premier (< 256)."""
    rk, other = [], []
    for ins in code:
        op, a, b, c, bx, _ = dec(ins); n = OPN[op]
        if n in ("LOADK", "GETGLOBAL", "SETGLOBAL"): other.append(bx)
        if n in RK_B and b >= 256: rk.append(b - 256)
        if n in RK_C and c >= 256: rk.append(c - 256)
    order = list(dict.fromkeys(rk))
    if len(order) > 256:
        raise Fail("trop de constantes RK")
    order += [x for x in dict.fromkeys(other) if x not in order]
    m = {old: i for i, old in enumerate(order)}
    out = []
    for ins in code:
        op, a, b, c, bx, _ = dec(ins); n = OPN[op]
        if n in ("LOADK", "GETGLOBAL", "SETGLOBAL"):
            ins = enc_abx(op, a, m[bx])
        elif n in RK_B or n in RK_C:
            if n in RK_B and b >= 256: b = 256 + m[b - 256]
            if n in RK_C and c >= 256: c = 256 + m[c - 256]
            ins = enc_abc(op, a, b, c)
        out.append(ins)
    return out, [f.k[i] for i in order]


def split_chain(f, fname, min_body=40):
    """Fonction faite d'une longue chaine 'if p == G1 then ... elseif p == G2 ...' (setupLevel) :
    rend (repartiteur, [(nom, proto de branche)]). Chaque grosse branche devient une fonction
    a part (memes registres : les variables locales deja definies sont ses parametres, elle
    rend leurs nouvelles valeurs) appelee par __gwlz. Fail si la forme n'est pas reconnue."""
    code = f.code
    if f.p or f.nups or f.vararg & 2 and f.nparams == 0 and False:
        raise Fail("sous-fonctions")
    D = [dec(i) for i in code]
    N = [OPN[d[0]] for d in D]
    heads = [pc for pc in range(len(code) - 2)
             if N[pc] == "GETGLOBAL" and N[pc + 1] == "EQ" and D[pc + 1][1] == 0
             and D[pc + 1][2] == 0 and D[pc + 1][3] == D[pc][1] and N[pc + 2] == "JMP"]
    if len(heads) < 3:
        raise Fail("pas de chaine")
    hs = set(heads)
    nloc = D[heads[0]][1]
    chain, h = [], heads[0]
    while True:
        if D[h][1] != nloc:
            raise Fail("registres")
        nxt = h + 3 + D[h + 2][5]
        chain.append((h, nxt))
        if nxt in hs and D[nxt][1] == nloc and N[nxt - 1] == "JMP":
            h = nxt
            continue
        break
    if len(chain) < 3:
        raise Fail("chaine courte")
    join = None
    branches = []                                       # (tete, debut, fin du corps, reprise)
    for h, nxt in chain[:-1]:
        end = nxt - 1
        j = end + 1 + D[end][5]
        if join is None: join = j
        elif j != join:
            raise Fail("sorties differentes")
        branches.append((h, h + 3, end, end + 1))
    h, nxt = chain[-1]
    if nxt != join:
        raise Fail("branche else")
    branches.append((h, h + 3, join, join))            # derniere : tombe dans la sortie
    first, lastpc = branches[0][0], join - 1
    for pc, n in enumerate(N):
        if n in JUMPS and not (first <= pc <= lastpc):
            t = pc + 1 + D[pc][5]
            if first < t <= lastpc:
                raise Fail("saut entrant")
    newfuncs, keep = [], []                              # keep : (debut, fin) des corps decoupes
    for bi, (h, b0, end, resume) in enumerate(branches):
        if end - b0 < min_body:
            continue
        body = []
        for pc in range(b0, end):
            n = N[pc]
            if n in JUMPS:
                t = pc + 1 + D[pc][5]
                if t == join:
                    body.append(("J", pc)); continue
                if not (b0 <= t < end + 1):
                    raise Fail("saut sortant")
            if n in ("CLOSURE", "GETUPVAL", "SETUPVAL", "VARARG", "CLOSE"):
                raise Fail(n)
            body.append(("I", pc))
        # code de la branche : saut vers la sortie -> RETURN final
        nb = len(body)
        bcode = []
        for i, (kind, pc) in enumerate(body):
            if kind == "J":
                bcode.append(enc_abx(OP["JMP"], 0, (nb - i - 1) + 131071))
            else:
                bcode.append(code[pc])
        bcode.append(enc_abc(OP["RETURN"], 1, nloc, 0))    # rend R1..R(nloc-1)
        bcode.append(enc_abc(OP["RETURN"], 0, 1, 0))
        g = Proto()
        g.nparams, g.vararg, g.maxstack = nloc, 0, f.maxstack
        g.code, g.k = _remap_consts(f, bcode)
        name = f"{fname}__{bi}"
        newfuncs.append((name, g))
        keep.append((b0, resume, name))
    if not newfuncs:
        raise Fail("rien a decouper")
    # repartiteur : code d'origine, corps remplaces par l'appel
    names = {b0: (end, name) for b0, end, name in keep}
    extra = [b"__gwlz"] + [n.encode() for _, _, n in keep]
    kbase = len(f.k)
    K = list(f.k) + extra
    out, newpc, pc = [], {}, 0
    fix = []                                            # (index dans out, ancienne cible)
    R = nloc
    while pc < len(code):
        if pc in names:
            resume, name = names[pc]
            newpc[pc] = len(out)
            out.append(enc_abx(OP["GETGLOBAL"], R, kbase))
            out.append(enc_abx(OP["LOADK"], R + 1, kbase + extra.index(name.encode())))
            for r in range(nloc):
                out.append(enc_abc(OP["MOVE"], R + 2 + r, r, 0))
            out.append(enc_abc(OP["CALL"], R, nloc + 2, nloc))   # nloc-1 resultats
            for r in range(1, nloc):
                out.append(enc_abc(OP["MOVE"], r, R + r - 1, 0))
            fix.append((len(out), join)); out.append(None)       # JMP sortie
            pc = resume
            continue
        newpc[pc] = len(out)
        if N[pc] in JUMPS:
            fix.append((len(out), pc + 1 + D[pc][5]))
        out.append(code[pc])
        pc += 1
    newpc[len(code)] = len(out)
    for i, t in fix:
        if t not in newpc:
            raise Fail("cible perdue")
        ins = out[i] if out[i] is not None else enc_abx(OP["JMP"], 0, 0)
        op, a = ins & 0x3F, (ins >> 6) & 0xFF
        out[i] = enc_abx(op, a, newpc[t] - (i + 1) + 131071)
    d = Proto()
    d.nparams, d.vararg = f.nparams, f.vararg
    d.maxstack = max(f.maxstack, R + 2 + nloc)
    tmp = Proto(); tmp.k = K
    d.code, d.k = _remap_consts(tmp, out)
    return d, newfuncs
