#!/usr/bin/env python3
"""Mutation test of check_vectors.py against vectors.json.

The vectors are only as good as their ability to tell a wrong receiver from a
right one. check_vectors.py contains the receiver model (spec 4.4, 5.4, 10.2),
the relay and reporter models (8.4, 8.5) and the reply checks. This script
mutates those functions one AST node at a time and runs the checker on the
committed vectors.json: a mutant that still passes is a behaviour that no
vector pins down.

Mutation operators (ast, applied to the functions in FUNCS only):
  - comparison swap: == <-> !=, < <-> <=, > <-> >=, in <-> not in
  - boolean swap: and <-> or
  - `not x` -> `x`
  - integer constant + 1 and - 1 (not True/False, not in a call to Discard, not the `[0]` of `struct.unpack(...)[0]`)

Usage:
  mutate_checker.py [--check] [vectors.json]
Prints the number of mutants, killed and surviving. Every survivor must be
listed in mutation_survivors.txt with the reason why it is equivalent (the
mutant cannot change the verdict of any input), a "KEY  # reason" line each.
--check exits 1 when a survivor is not listed (a gap in the vectors or in the
checker) or when a listed survivor no longer exists (stale entry).
Needs only Python 3.9+; takes about two minutes (it runs the checker once per
mutant, 8 at a time).
"""
import ast
import concurrent.futures as cf
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "check_vectors.py")
BASELINE = os.path.join(HERE, "mutation_survivors.txt")
FUNCS = {"parse_options", "check_inner", "ipv4_field", "match_pairing", "receive", "relay_forward",
         "tree_forward", "reporter_bootstrap", "client_on_elect_response", "check_reply"}
SWAP = {ast.Eq: ast.NotEq, ast.NotEq: ast.Eq, ast.Lt: ast.LtE, ast.LtE: ast.Lt, ast.Gt: ast.GtE,
        ast.GtE: ast.Gt, ast.In: ast.NotIn, ast.NotIn: ast.In}


def sites(tree):
    """Yield (function, node, description, apply) for each mutation site."""
    for fn in tree.body:
        if not isinstance(fn, ast.FunctionDef) or fn.name not in FUNCS:
            continue
        skip = set()
        for node in ast.walk(fn):
            if isinstance(node, ast.Call) and getattr(node.func, "id", "") == "Discard":
                skip.update(id(n) for n in ast.walk(node))
            if isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant):
                skip.add(id(node.value))   # docstrings
        # `struct.unpack(...)[0]`: the tuple has one element, so index -1 is the same and +1 is an error
        unpack_index = {id(n.slice) for n in ast.walk(fn) if isinstance(n, ast.Subscript)
                        and isinstance(n.value, ast.Call) and getattr(n.value.func, "attr", "") == "unpack"}
        for node in ast.walk(fn):
            if id(node) in skip:
                continue
            if isinstance(node, ast.Compare):
                for i, op in enumerate(node.ops):
                    if type(op) in SWAP:
                        yield fn.name, node, "cmp#%d %s->%s" % (i, type(op).__name__, SWAP[type(op)].__name__), \
                            (lambda n=node, i=i, o=op: n.ops.__setitem__(i, SWAP[type(o)]()),
                             lambda n=node, i=i, o=op: n.ops.__setitem__(i, o))
            elif isinstance(node, ast.BoolOp):
                new = ast.Or if isinstance(node.op, ast.And) else ast.And
                old = node.op
                yield fn.name, node, "bool %s->%s" % (type(old).__name__, new.__name__), \
                    (lambda n=node, new=new: setattr(n, "op", new()), lambda n=node, old=old: setattr(n, "op", old))
            elif isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.Not):
                # replace the UnaryOp by its operand: done through the parent, see below
                yield fn.name, node, "not-removed", (None, None)
            elif isinstance(node, ast.Constant) and type(node.value) is int:
                if id(node) in unpack_index:
                    continue
                for d in (1, -1):
                    v = node.value
                    yield fn.name, node, "int %+d" % d, \
                        (lambda n=node, v=v, d=d: setattr(n, "value", v + d), lambda n=node, v=v: setattr(n, "value", v))


def mutate(src, index):
    """Return (key, mutated source) for mutation site number `index`, or None."""
    tree = ast.parse(src)
    lines = src.split("\n")
    count = 0
    seen = {}
    for fname, node, desc, (do, undo) in sites(tree):
        if count != index:
            count += 1
            continue
        line = lines[node.lineno - 1].strip()
        k = (fname, line, desc)
        # occurrence number of the same (function, line, description) before this site
        occ = 0
        c2 = 0
        for f2, n2, d2, _ in sites(tree):
            if c2 == index:
                break
            if (f2, lines[n2.lineno - 1].strip(), d2) == k:
                occ += 1
            c2 += 1
        key = "%s | %s | %s | #%d" % (fname, line, desc, occ)
        if desc == "not-removed":
            for parent in ast.walk(tree):
                for fld, val in ast.iter_fields(parent):
                    if val is node:
                        setattr(parent, fld, node.operand)
                    elif isinstance(val, list):
                        for j, item in enumerate(val):
                            if item is node:
                                val[j] = node.operand
        else:
            do()
        return key, ast.unparse(tree)
    return None


def count_sites(src):
    return sum(1 for _ in sites(ast.parse(src)))


def run_one(args):
    index, src, vec = args
    r = mutate(src, index)
    key, msrc = r
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "check_vectors.py")
        open(p, "w").write(msrc)
        try:
            res = subprocess.run([sys.executable, p, vec], capture_output=True, text=True, timeout=20)
            alive = res.returncode == 0
        except subprocess.TimeoutExpired:
            alive = False   # an endless loop is detected as a failure
    return key, alive, msrc


def load_baseline():
    out = {}
    if os.path.exists(BASELINE):
        for ln in open(BASELINE):
            if ln.strip() and not ln.startswith("#"):
                key, _, reason = ln.rstrip("\n").partition("  # ")
                out[key.strip()] = reason
    return out


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    vec = args[0] if args else os.path.join(HERE, "vectors.json")
    src = open(SRC).read()
    # the checker must pass unmutated
    if subprocess.run([sys.executable, SRC, vec], capture_output=True).returncode != 0:
        print("the unmutated checker fails; fix that first")
        return 2
    n = count_sites(src)
    with cf.ThreadPoolExecutor(8) as ex:
        results = list(ex.map(run_one, [(i, src, vec) for i in range(n)]))
    surv = [k for k, alive, _ in results if alive]
    if "--verbose" in sys.argv:
        orig = ast.unparse(ast.parse(src)).split("\n")
        for k, alive, msrc in results:
            if alive:
                m = msrc.split("\n")
                diff = [(a, b) for a, b in zip(orig, m) if a != b]
                print("SURVIVOR", k)
                for a, b in diff:
                    print("   -", a.strip())
                    print("   +", b.strip())
    base = load_baseline()
    print("%d mutants, %d killed, %d survived" % (n, n - len(surv), len(surv)))
    new = [k for k in surv if k not in base]
    stale = [k for k in base if k not in surv]
    for k in new:
        print("SURVIVOR (not in %s): %s" % (os.path.basename(BASELINE), k))
    for k in stale:
        print("STALE baseline entry: %s" % k)
    if "--write-baseline" in sys.argv:
        with open(BASELINE, "w") as f:
            f.write("# Survivors of mutate_checker.py: mutants of check_vectors.py that no vector kills.\n")
            f.write("# Each line is KEY  # why the mutant is equivalent. Regenerate with --write-baseline, then write the reasons.\n")
            for k in surv:
                f.write("%s  # %s\n" % (k, base.get(k, "TODO")))
    if "--check" in sys.argv and (new or stale):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
