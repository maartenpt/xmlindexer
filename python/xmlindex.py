"""XmlIndex — Python reader for xmlindexer indexes (format xmlindexer/3, see wiki/Index-Format.md).

    from xmlindex import XmlIndex
    ix = XmlIndex.get("doc.xml", "doc.xmlidx", bin="/usr/local/bin/xmlindexer", package="teitok")
    ix.count("pb"); ix.count("lb", "bbox")              # element and attribute counts (always available)
    rec = ix.by_id("s2")                                # a record (dict) or None
    ix.xml(rec)                                         # its bytes, exactly as in the file
    ix.attributes(rec)                                  # its attributes, read from its start tag
    pbs = ix.records("pb")
    ix.cut(pbs[4], pbs[5], within="text", part="part", wrap="fragment")
    ix.query("//div[@type='letter']//p")                # XPath in the xmlindexer program (query_numbers(): numbers)
    ix.enclosing(tok, "s")                              # the sentence of a token (a record)
    ix.range(w3, w9, "tok"); ix.context(tok, "tok", 5)  # a token span; 5 tokens before and after
    ix.exists("//text[@xml:space='remove']")            # whether it selects anything

The same operations as php/XmlIndex.php, with Python names (by_id, with_value, query_numbers); results are the
same values (records are dicts with the same keys), checked by scripts/check-python-reader.sh. Differences:
- errors are exceptions (XmlIndexError) where PHP returns false with a message;
- bytes are bytes: xml(), bytes() and cut() give bytes as in the file (decode them as the document says);
  names, attribute names and values are str;
- the index and the XML file are mmapped; close() (or a with block) releases them.

The program runs without a shell, for at most `timeout` seconds. Standard library only. Reading only; no regular
expressions on markup. The index is used only while the file's size and mtime are those recorded in it.
"""

import mmap
import os
import struct
import subprocess
import xml.parsers.expat

__all__ = ["XmlIndex", "XmlIndexError"]

MAGIC = b"XMLIDX03"
HEADER = 64
TOC_ENTRY = 64
BLOCK = 128
_CODES = {1: "B", 2: "H", 4: "I", 8: "Q"}


class XmlIndexError(Exception):
    """An index that cannot be built or used, or a query the program refused (the message says why)."""


def _run(bin, args, timeout):
    """Run BIN with ARGS without a shell: (exit code, stdout lines, stderr text); code -1 when it could not run."""
    try:
        p = subprocess.run([bin] + args, stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    except FileNotFoundError:
        return -1, [], f"{bin} not found"
    except subprocess.TimeoutExpired:
        return -1, [], f"{bin} took longer than {timeout} s and was stopped"
    except OSError as e:
        return -1, [], f"cannot run {bin}: {e}"
    out = p.stdout.decode("utf-8", "replace").rstrip("\n")
    return p.returncode, out.split("\n") if out else [], p.stderr.decode("utf-8", "replace").strip()


def local(n):
    """The local part of a stored element name ({uri}local or local)."""
    c = n.rfind("}")
    return n if c < 0 else n[c + 1:]


def lname(qname):
    """The local part of a name as written (prefix:local)."""
    c = qname.rfind(":")
    return qname if c < 0 else qname[c + 1:]


class XmlIndex:
    def __init__(self):
        self.file = self.index = None
        self.bin = "xmlindexer"
        self.timeout = 10          # seconds a query may take
        self.elements = 0
        self.definition = ""
        self.indexes = []
        self._im = self._xm = None
        self._toc = {}
        self._names = self._nameid = self._byid = self._atts = None
        self._bystart = {}

    # ---- opening -------------------------------------------------------------------------------------------------

    @classmethod
    def get(cls, file, index, bin="xmlindexer", package=None, define=None, index_lines=(), timeout=600):
        """The index for FILE, built (or rebuilt) when missing or stale. Raises XmlIndexError when it cannot be built
        (the file does not parse, the program cannot run …)."""
        ix = cls.open(file, index)
        if ix is None:
            cls.build(file, index, bin=bin, package=package, define=define, index_lines=index_lines, timeout=timeout)
            ix = cls.open(file, index, justbuilt=True)   # just built: current by construction
            if ix is None:
                raise XmlIndexError(f"{index}: built, but not readable")
        ix.bin = bin
        return ix

    @classmethod
    def open(cls, file, index, justbuilt=False):
        """The index for FILE if it exists, is this format and is current; else None."""
        if not os.path.isfile(index) or not os.path.isfile(file):
            return None
        with open(index, "rb") as f:
            if os.fstat(f.fileno()).st_size < HEADER:
                return None
            im = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        if im[:8] != MAGIC:
            im.close()
            return None
        version, nsec, size, mtime, elements, deflen, ixlen = struct.unpack_from("<IIQQQII", im, 8)
        st = os.stat(file)
        if version != 3 or st.st_size != size or int(st.st_mtime) != mtime:
            im.close()
            return None
        # mtimes have one-second resolution: an index written in the same second as the file's last change may have
        # missed a same-size change later in that second; not trusted (the next build, a second later, is)
        if not justbuilt and int(os.stat(index).st_mtime) <= mtime:
            im.close()
            return None
        ix = cls()
        ix.file, ix.index, ix._im, ix.elements = file, index, im, elements
        ix.definition = im[HEADER:HEADER + deflen].decode("utf-8")
        ixs = im[HEADER + deflen:HEADER + deflen + ixlen].decode("utf-8")
        for i, line in enumerate(ixs.strip().split("\n")):
            if not line:
                continue
            kind, target = line.split(" ", 1)
            at = target.index("@")
            ix.indexes.append({"kind": kind, "elm": target[:at], "att": target[at + 1:], "pre": f"ix{i}"})
        pos = (HEADER + deflen + ixlen + 7) // 8 * 8
        for i in range(nsec):
            e = pos + i * TOC_ENTRY
            name = im[e:e + 32].rstrip(b"\0").decode("ascii")
            width, _res, offset, count = struct.unpack_from("<IIQQ", im, e + 32)
            ix._toc[name] = (offset, width, count)
        return ix

    @staticmethod
    def build(file, index, bin="xmlindexer", package=None, define=None, index_lines=(), timeout=600):
        """Run xmlindexer index; raises XmlIndexError when it fails."""
        args = ["index"]
        if package:
            args.append("--package=" + package)
        if define:
            args.append("--def=" + define)
        args += ["--index=" + line for line in index_lines]
        args += ["--out=" + index, file]
        d = os.path.dirname(index)
        if d:
            os.makedirs(d, exist_ok=True)
        rc, out, err = _run(bin, args, timeout)
        if rc != 0:
            raise XmlIndexError(err or "\n".join(out) or f"{bin} index failed")

    def close(self):
        for m in (self._im, self._xm):
            if m is not None:
                m.close()
        self._im = self._xm = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # ---- columns, strings, lists ---------------------------------------------------------------------------------

    def _col(self, sec, i, n=1):
        off, w, _ = self._toc[sec]
        if n <= 0:
            return []
        return list(struct.unpack_from(f"<{n}{_CODES[w]}", self._im, off + i * w))

    def _val(self, sec, i):
        off, w, _ = self._toc[sec]
        return struct.unpack_from("<" + _CODES[w], self._im, off + i * w)[0]

    def _size(self, sec):
        return self._toc[sec][2]

    def _strb(self, pre, i):
        a, b = self._col(pre + ".off", i, 2)
        base = self._toc[pre + ".str"][0]
        return self._im[base + a:base + b]

    def _str(self, pre, i):
        return self._strb(pre, i).decode("utf-8")

    def _strfind(self, pre, s):
        s = s.encode("utf-8")
        n = self._size(pre + ".off") - 1
        lo, hi = 0, n
        while lo < hi:
            mid = (lo + hi) // 2
            if self._strb(pre, mid) < s:   # bytewise, as the table is sorted
                lo = mid + 1
            else:
                hi = mid
        return lo if lo < n and self._strb(pre, lo) == s else -1

    def _leb(self, p):
        m = self._im
        v = shift = 0
        while True:
            b = m[p]
            p += 1
            v |= (b & 0x7f) << shift
            shift += 7
            if not b & 0x80:
                return v, p

    def _liststart(self, pre, g):
        return self._toc[pre + ".lst"][0] + self._val(pre + ".ref", g)

    def _listcount(self, pre, g):
        return self._leb(self._liststart(pre, g))[0]

    def _members(self, pre, g, lo=0, hi=None):
        """The members of list G of PRE (ascending), all or those in [LO, HI]."""
        p = self._liststart(pre, g)
        n, p = self._leb(p)
        i = 0
        if n > BLOCK:
            nb = (n + BLOCK - 1) // BLOCK
            skip, data = p, p + nb * 16
            # the last block whose first value is <= LO
            l, h = 0, nb
            while h - l > 1:
                m = (l + h) // 2
                if struct.unpack_from("<Q", self._im, skip + m * 16)[0] <= lo:
                    l = m
                else:
                    h = m
            p = data + struct.unpack_from("<Q", self._im, skip + l * 16 + 8)[0]
            i = l * BLOCK
        res = []
        prev = 0
        while i < n:
            d, p = self._leb(p)
            v = d if i % BLOCK == 0 else prev + d
            prev = v
            if hi is not None and v > hi:
                break
            if v >= lo:
                res.append(v)
            i += 1
        return res

    # ---- small tables --------------------------------------------------------------------------------------------

    def names(self):
        """Element names (as stored: {uri}local or local) and their counts."""
        if self._names is None:
            self._names, self._nameid, self._byid = {}, {}, {}
            for g in range(self._size("name.off") - 1):
                nm = self._str("name", g)
                self._names[nm] = self._listcount("name", g)
                self._nameid[nm] = g
                self._byid[g] = nm
        return self._names

    def _nameids(self, name):
        """The name ids NAME stands for: the stored name itself, else every name with that local part (namespaces
        ignored, as by default in queries); NAME may be a list of names."""
        self.names()
        if isinstance(name, (list, tuple, set)):
            res = []
            for n in name:
                for g in self._nameids(n):
                    if g not in res:
                        res.append(g)
            return res
        if name in self._nameid:
            return [self._nameid[name]]
        if name.startswith("{"):
            return []
        return [g for n, g in self._nameid.items() if local(n) == name]

    def atts(self, name=None):
        """Per element name, its attributes and how many of its elements carry each."""
        if self._atts is None:
            self.names()
            an = [self._str("att", a) for a in range(self._size("att.off") - 1)]
            n = self._size("att.name")
            nm, at, ct = self._col("att.name", 0, n), self._col("att.att", 0, n), self._col("att.count", 0, n)
            self._atts = {}
            for i in range(n):
                self._atts.setdefault(self._byid[nm[i]], {})[an[at[i]]] = ct[i]
        return self._atts if name is None else self._atts.get(name, {})

    def count(self, name, att=None):
        """How many elements NAME [carry attribute ATT]."""
        n = 0
        for g in self._nameids(name):
            nm = self._byid[g]
            n += self._names[nm] if att is None else self.atts(nm).get(att, 0)
        return n

    def index_for(self, kind, name, att):
        """The declared index of KIND (value, presence, token) for element NAME and attribute ATT, or None."""
        anyx = None
        for x in self.indexes:
            if x["kind"] != kind or x["att"] != att:
                continue
            if x["elm"] == name:
                return x
            if x["elm"] == "*":
                anyx = x
        return anyx

    # ---- elements ------------------------------------------------------------------------------------------------

    def record(self, e):
        """The record of element E: e, name, start, stag (end of the start tag), end, anc (the open ancestors,
        outermost first, as [start, end of start tag])."""
        self.names()
        start = self._val("elm.start", e)
        rec = {"e": e, "name": self._byid[self._val("elm.name", e)], "start": start,
               "stag": start + self._val("elm.stag", e), "end": start + self._val("elm.len", e), "anc": []}
        p, d = e, self._val("elm.dist", e)
        while d:
            p -= d
            s = self._val("elm.start", p)
            rec["anc"].insert(0, [s, s + self._val("elm.stag", p)])
            d = self._val("elm.dist", p)
        return rec

    def numbers(self, name, lo=0, hi=None):
        """The element numbers of NAME (a name or a list of names) in document order; [LO, HI] limits them."""
        ids = self._nameids(name)
        res = []
        for g in ids:
            res += self._members("name", g, lo, hi)
        if len(ids) > 1:
            res.sort()
        return res

    def records(self, name):
        """The records of NAME in document order (for large names, use numbers() and record())."""
        return [self.record(e) for e in self.numbers(name)]

    def inside(self, rec, name):
        """The elements of NAME inside record REC (its descendants), as element numbers."""
        return self.numbers(name, rec["e"] + 1, rec["e"] + self._val("elm.size", rec["e"]))

    def attributes(self, rec):
        """The attributes of record REC, read from its start tag (values decoded, namespace declarations left out)."""
        t = self.starttag(rec["start"], rec["stag"])
        return {k: v for k, v in t["atts"].items() if k != "xmlns" and not k.startswith("xmlns:")}

    def _by_value(self, att, val, name="*"):
        x = self.index_for("value", name, att)
        if x is None:
            return None
        v = self._strfind(x["pre"], str(val))
        return [] if v < 0 else self._members(x["pre"], v)

    def with_value(self, name, att, val):
        """The element numbers of NAME whose attribute ATT is VAL, through a value index; None when no index covers it."""
        els = self._by_value(att, val, local(name))
        if els is None:
            return None
        ids = set(self._nameids(name))
        return [e for e in els if self._val("elm.name", e) in ids]

    def find(self, name, att, val):
        """The first NAME whose attribute ATT is VAL: a record or None. Uses a value index when there is one, else
        reads the start tags of NAME's elements."""
        els = self.with_value(name, att, val)
        if els is not None:
            return self.record(els[0]) if els else None
        if not self.count(name, att):
            return None
        for e in self.numbers(name):
            r = self.record(e)
            if self.attributes(r).get(att) == str(val):
                return r
        return None

    def by_id(self, id):
        """The first element (in document order) with @id or @xml:id ID: a record, or None."""
        best = None
        for att in ("id", "xml:id"):
            els = self._by_value(att, id)
            if els is None:
                if any(att in a for a in self.atts().values()):
                    raise XmlIndexError(f"{self.index}: @{att} is not indexed")
                continue
            if els and (best is None or els[0] < best):
                best = els[0]
        return None if best is None else self.record(best)

    def at(self, start):
        """The record of the element that starts at byte START, or None."""
        if start in self._bystart:
            return self._bystart[start]
        lo, hi = 0, self.elements
        while lo < hi:
            mid = (lo + hi) // 2
            if self._val("elm.start", mid) < start:
                lo = mid + 1
            else:
                hi = mid
        r = self.record(lo) if lo < self.elements and self._val("elm.start", lo) == start else None
        self._bystart[start] = r
        return r

    def query(self, path, limit=0):
        """The elements PATH selects (the query language of xmlindexer query), as records. Raises XmlIndexError on an
        error, also when PATH gives something else (attributes, text, a number …: the message names it)."""
        return [self.record(e) for e in self.query_numbers(path, limit)]

    def query_numbers(self, path, limit=0):
        """The same as element numbers (document order), for paging: decode only the records shown, with record()."""
        args = ["query", "--elements", "--no-build", "--trusted", "--index=" + self.index]
        if limit:
            args.append(f"--limit={int(limit)}")
        rc, out, err = _run(self.bin or "xmlindexer", args + [path, self.file], self.timeout)
        if rc != 0:
            # "xmlindexer: FILE: the query gives …, not elements" → "the query gives …, not elements: PATH"
            pre = f"xmlindexer: {self.file}: "
            if err.startswith(pre):
                err = err[len(pre):].rstrip() + ": " + path
            raise XmlIndexError(err or f"query failed: {path}")
        return [int(line) for line in out if line]

    def exists(self, path):
        """Whether PATH selects anything. Raises XmlIndexError when the program cannot answer it."""
        args = ["query", "--count", "--limit=1", "--no-build", "--trusted", "--index=" + self.index, path, self.file]
        rc, out, err = _run(self.bin or "xmlindexer", args, self.timeout)
        if rc != 0 or not out or not out[0].strip().isdigit():
            raise XmlIndexError(err or f"query failed: {path}")
        return int(out[0]) > 0

    def enclosing(self, rec, name, outermost=False):
        """The nearest ancestor of record REC named NAME (a name or a list of names, local names as numbers() matches
        them), or with OUTERMOST the outermost one: a record, or None."""
        ids = set(self._nameids(name))
        found = None
        p, d = rec["e"], self._val("elm.dist", rec["e"])
        while d:
            p -= d
            if self._val("elm.name", p) in ids:
                found = p
                if not outermost:
                    break
            d = self._val("elm.dist", p)
        return None if found is None else self.record(found)

    def range(self, a, b, name):
        """The elements NAME from record A to record B (either order), both included, in document order, as element
        numbers (a token span like w-3..w-9: range(w3, w9, "tok"))."""
        lo, hi = min(a["e"], b["e"]), max(a["e"], b["e"])
        return self.numbers(name, lo, hi)

    def context(self, rec, name, n):
        """The N elements NAME before record REC and the N after it, as element numbers in document order:
        {"before": […], "after": […]}, as XPath's preceding and following axes (ancestors are not before). Reads only
        a window of NAME's list around REC, which doubles until it holds enough."""
        e = rec["e"]
        last = e + self._val("elm.size", e)
        w = 4 * n + 16
        while True:
            lo = max(0, e - w)
            before = [p for p in self.numbers(name, lo, e - 1) if p + self._val("elm.size", p) < e]
            if len(before) >= n or lo == 0:
                break
            w *= 2
        w = 4 * n + 16
        while True:
            hi = last + w
            after = self.numbers(name, last + 1, hi)
            if len(after) >= n or hi >= self.elements - 1:
                break
            w *= 2
        return {"before": before[max(0, len(before) - n):], "after": after[:n]}

    # ---- the XML file --------------------------------------------------------------------------------------------

    def bytes(self, start, end):
        if end <= start:
            return b""
        if self._xm is None:
            with open(self.file, "rb") as f:
                self._xm = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        return self._xm[start:end]

    def xml(self, rec):
        return self.bytes(rec["start"], rec["end"])

    def starttag(self, start, stag):
        """The start tag at [START, STAG): its name as written and its attributes, read with expat."""
        tag = self.bytes(start, stag)
        selfclosed = tag if tag.endswith(b"/>") else tag[:-1] + b"/>"
        res = {}
        p = xml.parsers.expat.ParserCreate("UTF-8")
        p.ordered_attributes = False

        def on_start(n, a):
            if not res:
                res.update(qname=n, atts=dict(a))
        p.StartElementHandler = on_start
        try:
            p.Parse(selfclosed, True)
        except xml.parsers.expat.ExpatError:
            pass   # an entity the tag alone does not declare: what was read so far, as PHP's parser does
        return res or {"qname": "", "atts": {}}

    def cut(self, frm, to=None, within=None, part=None, wrap=None):
        """A well-formed fragment (bytes) from the start of record FRM to the start of record TO: the elements open
        at FRM are reopened before the bytes, those open at TO are closed after them. When TO is None it runs to the
        end of the WITHIN ancestor's content (or of the root's).
          within  name of the ancestor to cut inside (its ancestors and itself are not reopened); default: the root
          part    attribute that marks split elements, TEI style: I (initial), M (medial), F (final); not set on a tag
                  that already has it
          wrap    name of one element around the whole fragment (attributes from, to: byte offsets)
        None when the cut cannot be made (FRM and TO under different WITHIN ancestors, TO before FRM, …)."""
        anc_a = self._trim_anc(frm["anc"], within)
        if anc_a is None:
            return None
        if to is not None:
            if to["start"] < frm["start"]:
                return None
            anc_b = self._trim_anc(to["anc"], within)
            if anc_b is None or anc_b["root"] != anc_a["root"]:
                return None
            end = to["start"]
        else:
            if anc_a["root"] is None:
                if not frm["anc"]:
                    return None
                container = self.at(frm["anc"][0][0])
                anc_b = {"root": None, "list": [frm["anc"][0]]}
            else:
                container = self.at(anc_a["root"])
                anc_b = {"root": anc_a["root"], "list": []}
            if container is None:
                return None
            # the content ends where the container's end tag starts: an end tag contains no "<"
            tail = self.bytes(container["stag"], container["end"])
            end = container["stag"] + tail.rfind(b"<")
        starts_a = [a[0] for a in anc_a["list"]]
        starts_b = [b[0] for b in anc_b["list"]]
        out = b""
        for a in anc_a["list"]:
            out += self._tag_with(a[0], a[1], part, "M" if a[0] in starts_b else "F")
        pos = frm["start"]
        for b in anc_b["list"]:
            if b[0] in starts_a:
                continue
            out += self.bytes(pos, b[0]) + self._tag_with(b[0], b[1], part, "I")
            pos = b[1]
        out += self.bytes(pos, end)
        for b in reversed(anc_b["list"]):
            out += b"</" + self.starttag(b[0], b[1])["qname"].encode("utf-8") + b">"
        if wrap:
            w = wrap.encode("utf-8")
            out = b"<%s from=\"%d\" to=\"%d\">" % (w, frm["start"], end) + out + b"</" + w + b">"
        return out

    def _trim_anc(self, anc, within):
        if within is None:
            return {"root": None, "list": anc}
        for i, a in enumerate(anc):
            if lname(self.starttag(a[0], a[1])["qname"]) == within:
                return {"root": a[0], "list": anc[i + 1:]}
        return None

    def _tag_with(self, start, stag, att, val):
        tag = self.bytes(start, stag)
        if att is None or att in self.starttag(start, stag)["atts"]:
            return tag
        return tag[:-1] + f" {att}=\"{val}\">".encode("utf-8")
