"""python3 scripts/dump-reader.py READER_DIR XMLINDEXER INDEX FILE.xml: the Python reader's answers on the sample of
scripts/dump-reader.php, in the same JSON lines (scripts/check-python-reader.sh compares them)."""
import hashlib, json, sys
sys.path.insert(0, sys.argv[1])
from xmlindex import XmlIndex, XmlIndexError, local

def out(what, v): print(json.dumps([what, v], ensure_ascii=False, separators=(",", ":")))
try: ix = XmlIndex.get(sys.argv[4], sys.argv[3], bin=sys.argv[2])
except XmlIndexError: out("refused", True); sys.exit(0)
def md5(b): return hashlib.md5(b).hexdigest()
def pairs(d): return [[str(k), v] for k, v in d.items()]
def php(o): return json.dumps(o, separators=(",", ":")) if o else "[]"
names = ix.names()
out("names", pairs(names))
out("atts", [[n, pairs(a)] for n, a in ix.atts().items()])
freq = local(sorted(names.items(), key=lambda kv: -kv[1])[0][0])
for n in sorted(names, key=lambda k: -names[k]):
    out(f"count {local(n)}", ix.count(local(n)))
step = max(1, ix.elements // 250)
for e in range(0, ix.elements, step):
    r = ix.record(e); out(f"record {e}", r)
    at = ix.attributes(r); out(f"attributes {e}", pairs(at))
    out(f"xml {e}", md5(ix.xml(r)))
    out(f"at {e}", ix.at(r["start"])["e"])
    enc = ix.enclosing(r, ["s", "p", "div", "l", "body"]); out(f"enclosing {e}", enc["e"] if enc else None)
    enc = ix.enclosing(r, ["s", "p", "div", "l", "body"], True); out(f"outermost {e}", enc["e"] if enc else None)
    out(f"context {e}", ix.context(r, freq, 3))
    out(f"inside {e}", ix.inside(r, freq)[:5])
    e2 = min(ix.elements - 1, e + 37); rg = ix.range(ix.record(e2), r, freq)
    out(f"range {e}", [len(rg), rg[0] if rg else None, rg[-1] if rg else None])
    nx = ix.numbers(r["name"], e + 1); to = ix.record(nx[0]) if nx else None
    for o in ({}, {"part": "part"}, {"within": "text", "wrap": "frag"}, {"within": "body", "part": "part"}):
        c = ix.cut(r, to, **o); out(f"cut {e} {php(o)}", False if c is None else md5(c))
        c = ix.cut(r, None, **o); out(f"cut-end {e} {php(o)}", False if c is None else md5(c))
    for a in ("id", "xml:id"):
        if a in at:
            b = ix.by_id(at[a]); out(f"byId {e} {a}", b["e"] if b else None)
    for x in ix.indexes:
        if x["kind"] == "value" and x["att"] in at:
            l = local(r["name"])
            out(f"withValue {e} {l}@{x['att']}", ix.with_value(l, x["att"], at[x["att"]]))
            f = ix.find(l, x["att"], at[x["att"]]); out(f"find {e} {l}@{x['att']}", f["e"] if f else None)
out("byId missing", ix.by_id("no-such-id-at-all"))
for q in (f"//{freq}", "//*[@id][1]", f"(//{freq})[last()]", "//@id", "count(//*)"):
    try: ns = ix.query_numbers(q, 50)
    except XmlIndexError as ex: ns = ["error", str(ex)]
    out(f"query {q}", ns)
    try: x = ix.exists(q)
    except XmlIndexError: x = None
    out(f"exists {q}", x)
