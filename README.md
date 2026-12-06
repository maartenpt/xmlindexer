# xmlindexer

Exact byte-range indexes for XML files, and fast queries on them. `xmlindexer` reads a file once with a real XML
parser (expat) and writes a compact binary index for it. The index records:
- where every element starts and ends in the file;
- its parent, its descendants (as a range) and its path;
- the attribute values you declare.

Queries, lookups and well-formed cuts are then answered without parsing the file again.

**When it is the right tool.** Use it for questions about large XML files that stay on disk as the master copy,
asked by short-lived processes: one query or one page per request, as a web view does. In that case it is the
fastest and leanest of the tools we measured.

The benchmark (2026-12-04) asked 8 queries on each of 45 corpus files of 0.1–132 MB, each query by a new process.
The median times per request:

| tool | per request (median) |
|---|---|
| xmlindexer | 3 ms |
| pugixml | 9 ms |
| libxml | 67 ms |
| Saxon-HE | 650 ms |
| BaseX | 750 ms |

On a 132 MB file a query takes 4 ms and about 165 MB of memory with xmlindexer, against 2.7 s and 1.4 GB with
Saxon, and 3.1 s and 2.3 GB with libxml. All tools gave the same counts on every query.

**When it is not:**
- **The index costs time once.** Building it takes 0.1–0.5 s for an ordinary file and 5 s for the 132 MB file.
  For one question about a file you will not query again, a fast parser such as pugixml (0.3 s there) is quicker.
  xmlindexer pays off from the second question on, or when indexes are built ahead of time.
- **The others are as fast once the document is loaded.** BaseX answers from its database in a median 1.4 ms,
  and pugixml on a parsed document in 1.5 ms. xmlindexer's 3 ms includes starting a process and opening the
  index. Their per-request times above are slow because a JVM starts and the document loads on every request.
  A BaseX server, or a program that keeps the DOM in memory, competes per query.
- **XPath 1.0, not XQuery or XSLT.** Queries are full XPath 1.0 (variables aside: a query cannot bind them):
  elements, attributes, text, comments, processing instructions and namespace nodes, on every axis, checked
  against Saxon. Element and attribute questions are fast; questions about text read the bytes between the
  elements, so a text search over a whole large file costs about what a parser does. Saxon and BaseX also
  answer XQuery and XSLT. The benchmark only uses element and attribute queries.
- **Large result sets narrow the gap.** A query that returns a large share of the file is dominated by writing
  out the results: 200 ms on the 132 MB file, against 300 ms for pugixml.
- **The index needs space.** It is about half the size of the XML: 61 MB for the 132 MB file.

It is not a database: for XQuery, updates and full-text search, use BaseX or eXist-db.

- **The file stays the source of truth.** The index is valid exactly while the file's size and mtime are unchanged.
  There is no database copy to keep in sync, and a stale index is never used.
- **Byte-exact.** Results are the bytes as they are in the file, not a re-serialisation.
- **You declare what is indexed**, as with `CREATE INDEX`: value, presence and token indexes on `element@attribute`,
  or a package (`structure`, `tei`, `teitok`, `all`). Always there, whatever the package: the structure (elements,
  names, path summary, attribute counts) and the values of `@id` and `@xml:id`, so a lookup by id never has to read
  the file.
- **XPath 1.0, answered exactly.** Queries are parsed as full XPath 1.0 and may give elements, attributes, text
  nodes, a number, a string or a boolean. Two parts answer them:
  - the **planner** answers paths along `/` and `//` (also `child::`, `descendant::`) over element names and `*`,
    with `[@a]`, `[@a='v']` and `[@a!='v']` tests joined by `and` or written as several predicates. It:
    - starts from the smallest candidate set anywhere in the path (path summary counts, index list lengths);
    - moves through descendant ranges and parents;
    - reads non-indexed attributes from start tags only where it must.
  - the **evaluator** answers the rest of what concerns elements and attributes, step by step from the element
    table:
    - all element axes (`..`, `ancestor::`, `following-sibling::`, `preceding::` …);
    - positions (`//s/tok[1]`, `(//pb)[last()]`, `[position() < 4]`);
    - `or`, `not()`, `count()`, `name()`, `local-name()`;
    - tests on child or descendant elements (`//s[tok/@lemma='x']`);
    - comparisons of attribute values with strings and numbers (`@n > 3`), with XPath 1.0's conversions;
    - attributes as results (`//w/@lemma`, `//w[@id]/@*`), and numbers, strings and booleans
      (`count(//w)`, `sum(//s/@n) div count(//s)`, `string(//w/@lemma)`);
    - the string and number functions on attribute values: `starts-with`, `contains`, `substring*`, `translate`,
      `concat`, `string-length`, `normalize-space`, `floor`, `ceiling`, `round`, `sum`. `starts-with(@a, 'x')`,
      `contains(@a, 'x')` and `<`, `>`, `!=` tests are answered from the value index's distinct values when it has
      them all.

    - text and string values, read from the bytes between the indexed elements: `text()` nodes (`//p/text()[1]`,
      `//text()[contains(., 'x')]/..`), the text of elements (`//w[. = 'x']`, `//w[. > 5]`, `string(//title)`,
      `normalize-space()`), `id()` (xml:id), `lang()`, `namespace-uri()`.

    Attributes print as `name="value"`, text nodes as their value (one per line, escaped; `--offsets`: the
    element's range and `@name`, or the text's own range and `text()`), values as XPath's `string()` writes them.
    `--numbers` prints element numbers instead (attributes and text after their element's number).

    It hands the planner what it covers: the leading part of a path, and tests on child elements, which are
    computed once for the whole file.

  Not answered, with a message that names the construct: comments and processing instructions, the namespace axis,
  `text()` on the sibling, following and preceding axes, and node-sets that mix elements, attributes and text.
  `xmlindexer parse QUERY` shows how a query is read and what answers it.
  `--explain` shows the plan.
- **Rendering what an element stands for**, always well-formed:
  - an element with content comes back as is;
  - an empty element with `@sameAs` (TEITOK's standoff `<s sameAs="#w-3 … #w-9"/>`) comes back as the span it lists;
  - an empty milestone (`<pb/>`, `<lb/>`, `<milestone unit="…"/>`, an empty `<s/>`) comes back as everything up to
    the next one of its kind, or with `--tokens=tok` up to its last token, as TEITOK does.

  Open elements are reopened and closed, optionally marked TEI-style with `@part` (I, M, F). On the 132 MB file
  above, page 400 (400 KB) renders in under 10 ms.
- **Checked against libxml.** The bundled scripts compare query results, element ranges, ids and cuts with a full
  DOM parse.

On a 132 MB TEI file (1.07M elements), with the `teitok` package:
- the index is 61 MB and takes 5 s to build;
- `//s//tok[@lemma='London']` and `//div[@type='chapter']//s/tok[@upos='PROPN']` (32 455 hits) answer in
  ~0–10 ms.


## Install

Needs a C++17 compiler, CMake and expat: Debian/Ubuntu `libexpat1-dev`, RHEL/Fedora `expat-devel`; on macOS expat
comes with the command line tools.

```bash
cmake -S . -B build && cmake --build build
sudo cmake --install build      # installs xmlindexer in /usr/local/bin
```

## Usage

```bash
xmlindexer query '//div[@type="letter"]//pb' letter.xml            # the matching elements, byte-exact
xmlindexer query --count '//s//tok[@lemma="London"]' novel.xml
xmlindexer query --offsets --explain '//p//pb[@n]' letter.xml      # byte ranges; the plan on stderr
xmlindexer render --tokens=tok --part=part "//pb[@n='12']" doc.xml  # page 12: up to the next <pb>, well-formed
xmlindexer render "//s[@id='s-20']" doc.xml                         # <s sameAs="#w-3 … #w-9"/>: the span it lists
xmlindexer index --package=teitok --index='value tok@lemmaes' doc.xml
xmlindexer query --lang=lookup '#w-123' doc.xml                    # by id; also tok#w-123, and:
xmlindexer query --lang=lookup "select tok where lemma = London in s where id = s-5" doc.xml
xmlindexer query --lang=cql '"the" [upos="ADJ"]? [upos="NOUN"] within s' doc.xml   # token sequences (see below)
xmlindexer info doc.xml                                            # elements, attributes, paths, the definition
xmlindexer check xmlfiles/*.xml                                    # well-formed? the verdict index would give, nothing built
printf 'a.xml\tidx/a.xmlidx\nb.xml\tidx/b.xmlidx\n' | xmlindexer query --count --list=- '//p'   # many files, each with its own index
xmlindexer packages
```

**Namespaces** are recorded, and how they count is chosen per query:
- **by default** names match on their local part (`div` finds TEI's `div` in any namespace), which is what TEITOK
  and most corpus work want;
- **`--namespaces`** follows XPath: `*:div` matches any namespace, and an unprefixed name means no namespace (or
  `--default-ns=URI`). A prefix in the query stands for, in this order:
  1. `--ns tei=URI`, when given;
  2. the document's own declaration of that prefix (`xmlns:tei="…"`);
  3. with `--default-prefix=tei`: the document's default namespace (`xmlns="…"`, as most TEI files have);
  4. the index definition: the `tei` package binds `tei` to `http://www.tei-c.org/ns/1.0`.

  So `//tei:div` works on any TEI file without typing the URI. A URI given with `--ns` or `--default-ns`, or from
  the definition, that the document does not use is an error listing what the document declares: a misspelt URI
  never gives a silent empty answer.

**CQL** (`--lang=cql`) is a light CQL over the token elements of one document, mainly as an easy way to test
token queries; corpus search belongs to pando. Tokens are the elements named by `--tokens` (default `tok`, else
`w` and `pc`), consecutive in document order.
- `[ATT="…"]` matches the whole value; a missing attribute is `""`, except the forms, which inherit as in TEITOK:
  `form` (also `word`) is `@form`, else the token's text; `fform` is `@fform`, else the form; `nform` is `@nform`,
  else the fform. So `[form="alle"]` finds `<tok>alle</tok>` as well as `<tok form="alle">all-</tok>`.
  `"…"` is a literal unless it has regular-expression characters; `/…/` may match anywhere. `!=`, `!`, `&`, `|`,
  `( )`, `[]` (any token); `"x"` alone is `[word="x"]`.
- Repetition `?`, `{m}`, `{m,n}` (at most 100). Every variant that matches is a hit, each span once
  (`[upos="DET"]? [upos="NOUN"]` gives "the cat" and "cat"). `within s` keeps the whole match inside one `<s>`.
- A value is found by the cheapest exact step: a literal is one lookup, a pattern without repetition a few, a
  literal prefix a range of the sorted values, and only the rest a regex per distinct value. With a value index on
  the attribute (`--package=teitok`) no token is read: on a 984k-token novel `[lemma="letter"]` takes 10 ms with
  it and 2.7 s without; `--explain` says which way each condition went.
- Refused with a message: `*`, `+`, `{m,}`, `%c`/`%d`, `<`/`>`, named tokens, `::`, `<s>` structures,
  `containing`/`having`.
- Differences from pando: a repeated token counts every variant (pando: the longest run); no contraction
  expansion; no `%c`.

A single-token query prints elements as XPath does; a sequence prints its tokens' XML, `--offsets` from the first
start to the last end, `--numbers` the first and last element number; `--elements` refuses sequences.

A document that uses a prefix it never declares is still indexed (by local names), but strict queries on it are
refused with a message.

```bash
xmlindexer query --namespaces '//tei:div[@xml:id]' doc.xml          # tei: from the tei package
xmlindexer query --default-prefix=t '//t:div' doc.xml               # t: = the document's xmlns="…"
xmlindexer query --ns tei=http://www.tei-c.org/ns/1.0 '//tei:div' doc.xml
```

Without `--out`/`--index`, indexes live in `~/.xmlindexer/cache/` (or `$XMLINDEXER_HOME/cache`), named after the
file's real path. `query` and `info` build them, with the default package `tei`, when they are missing or stale. Use
`index` to choose what is indexed.

Index definitions (`--def=FILE`, `--index='LINE'`):

```
package  teitok                # start from a package
value    tok@lemmaes           # value index: attribute value → elements
presence *@bbox                # which elements carry it
token    *@ana                 # space-separated values, each token indexed
exclude  *@style
maxlen   200
```

The format is specified in [wiki/Index-Format.md](wiki/Index-Format.md).

### PHP

```php
require "php/XmlIndex.php";
$ix = XmlIndex::get("doc.xml", "doc.xmlidx", array("bin" => "/usr/local/bin/xmlindexer", "package" => "teitok"));
$ix->count("lb", "bbox");                    # how many <lb> carry @bbox
$rec = $ix->byId("s2");                      # record, null (no such id), or false (ids not indexed)
echo $ix->xml($rec);                         # the element, byte-exact
$ix->attributes($rec);                       # its attributes, from its start tag
$recs = $ix->query("//div[@type='letter']//p");   # XPath, answered by the xmlindexer program
$ns = $ix->queryNumbers("//pb");             # the same as element numbers: page them, then record($n)
$s = $ix->enclosing($rec, "s");              # the nearest <s> around it (a record, or null)
$ix->range($w3, $w9, "tok");                 # the <tok> from w3 to w9, both included (numbers)
$ix->context($tok, "tok", 5);                # 5 <tok> before it and 5 after it: array("before" => …, "after" => …)
$ix->enclosing($tok, array("s", "l", "p"), true);   # names may be lists; true: the outermost, not the nearest
$ix->exists("//text[@xml:space='remove']");  # true, false, or null when the program cannot answer
$pbs = $ix->records("pb");
echo $ix->cut($pbs[4], $pbs[5], array("within" => "body", "part" => "part", "wrap" => "fragment"));
echo $ix->cut($pbs[5], null, array("within" => "body"));    # the last page: to the end of <body>
```

Answers that the index cannot give exactly (ids that are not indexed) come back as `false`, so the caller can fall
back to a full parse. For large names, `numbers()` gives the element numbers without building a record each.
`query()` refuses anything that is not elements (attributes, text, a number …), naming it in `$err`.

`enclosing()`, `range()` and `context()` read the element table only (`context()` a window of the name's list
around the element, which doubles until it holds enough). On the 132 MB file they take 0.03, 0.2 and 0.4 ms;
`queryNumbers("//pb")` 5 ms for 822 elements, where building their records takes another 45 ms.

Only `query()`, `exists()` and `build()` start the xmlindexer program; everything else reads the index file.
The program is started without a shell (`proc_open` with an argument list), and a query is stopped after
`$ix->timeout` seconds (default 10). It is asked for element numbers (`query --elements`), so a hit costs no
lookup by byte offset. `exists()` asks the program for a count of at most one, so a query that
matches a million elements costs no more than one that matches one. When the program cannot run (`proc_open`
disabled on the server, the program missing, too slow), `query()` gives `false` and `exists()` gives `null`, with
the reason in `$err`, so the caller can fall back to its own parse.

### Python

`python/xmlindex.py`: the same reader for Python (standard library only; the index and the file are mmapped). Same
operations and answers, Python names, exceptions instead of `false`, and bytes for the XML itself:

```python
import sys; sys.path.insert(0, "python")
from xmlindex import XmlIndex, XmlIndexError
with XmlIndex.get("doc.xml", "doc.xmlidx", bin="/usr/local/bin/xmlindexer", package="teitok") as ix:
    rec = ix.by_id("s2")                     # a record (dict) or None
    ix.xml(rec)                              # bytes, exactly as in the file
    ix.attributes(rec)                       # a dict, from its start tag
    ix.query_numbers("//pb")                 # XmlIndexError when the query is refused ("… gives attributes, not elements")
    ix.context(rec, "tok", 5); ix.enclosing(rec, ["s", "l", "p"], True); ix.range(w3, w9, "tok")
    pbs = ix.records("pb")
    ix.cut(pbs[4], pbs[5], within="body", part="part", wrap="fragment")   # None when the cut cannot be made
```

## XML search in TEITOK

`teitok_modules/` holds a TEITOK page, `index.php?action=xmlindexer`: XPath over a project's XML files (and other sets,
such as `Annotations/*.psdx`). It is for users with an account in the project, or for anyone where the project opens
it. Visitors search only the corpus (the files the corpus index is built from); users with an account search every file,
and see which are outside the corpus. Admins have an overview at `index.php?action=xmlindexer&act=setup`: the files in and
out of the corpus, the state and age of the indexes, the indexing runs, and the elements and attributes in the files.
Admins can also search with the lookup language and with CQL over the tokens (`[upos="ADJ"] [upos="NOUN"]`):
familiar queries over files that have no other index. It shows matching elements as written, counts per file, or the values of an attribute, and says which files
could not be searched (not well-formed, not indexed in time). Admins see the index state of each set and can index
a large upload in the background.

The searching is done by flexicorp's `xmlindex` backend, so flexicorp must be installed in TEITOK's venv. The page
also needs flexitools's shared TEITOK files (`install-flexitools.pl`). Install the page with
`sudo perl teitok_modules/install-xmlindexer.pl`. Settings go in the project's `Resources/settings.xml`:

```xml
<xmlindexer bin="/usr/local/bin/xmlindexer" cache="tmp/xmlindex" package="teitok">
  <search visitors="0" budget="30" timeout="60">
    <set key="xml"   folder="xmlfiles"    pattern="*.xml"  label="Texts"/>
    <set key="trees" folder="Annotations" pattern="*.psdx" label="Syntax trees" link="psdx"/>
  </search>
</xmlindexer>
```

Sets can only be in `xmlfiles/` and `Annotations/` (or folders below them), as TEITOK's raw editor only edits the XML
folder. A set elsewhere is ignored, and files linked in from outside a set's folder are left out. Without `<search>`,
the page searches `xmlfiles/*.xml`, and `Annotations/` (`*.xml *.psdx`) when the project has it. Add `<item key="xmlindexer" display="XML search"/>` to the
project's menu to show it there.

**Links back from hits.** Hits in `xmlfiles/` link to the text (View file) and, for users with an account, the raw XML at
the line. Hits in `Annotations/` link by what the file is: psdx trees (Tree, and the words in the text) and TEITOK's
standard stand-off spans (`Annotations/{annotation}_{file}.xml` with `span@corresp`: View file, and the annotation
editor for users with an account). Any other kind of stand-off declares its links in the settings, without code; the
module that brings the format can ship the rule:

```xml
<search>
  <link element="item" label="Annotation" url="index.php?action=alignann&amp;annotation={annotation}&amp;aid={aid}&amp;annid={@id}"/>
  <link element="item" label="View file (cs)" url="index.php?action=file&amp;cid={@xml}-cs&amp;jmp={@cs}"/>
</search>
```

`element` is the hit's element or its nearest ancestor of that name; `{@name}` is one of its attributes; `{file}`, `{doc}`,
`{annotation}` and `{aid}` come from the file's name. Values are URL-encoded, a link with an empty or unknown placeholder
is left out, only `index.php?` addresses are accepted, and `account="1"` keeps a link to users with an account.

## Checking

```bash
php scripts/check-queries.php data/fixtures                      # queries against Saxon-HE (XPath 1.0 mode)
php scripts/check-queries.php --oracle=libxml data/fixtures      # the same against libxml XPath (PHP DOMXPath)
php scripts/check-against-dom.php data/fixtures                  # the PHP reader against a DOM parse
php scripts/check-reader-ops.php php/XmlIndex.php build/xmlindexer /tmp/x FILE.xml   # enclosing/range/context vs DOMXPath (TEITOK files)
sh scripts/check-python-reader.sh build/xmlindexer /tmp/x FILE.xml …   # the Python reader against the PHP reader
php scripts/check-cql.php php/XmlIndex.php build/xmlindexer /tmp/x FILE.xml   # --lang=cql vs a brute-force DOM/preg reference
php scripts/check-queries.php --namespaces data/fixtures         # the same, namespace-aware (prefixes bound on both sides)
php scripts/check-queries.php --max=10 /path/to/corpus/
```

`check-queries.php` generates queries from each file's own names, attributes and values (child and descendant
pairs, attribute tests, `=` and `!=`), also in other XPath forms of the same question (`descendant::E`, `.//E`,
`//E | //F`, `//E[@a][@b]` …), and the forms of each XPath stage (axes, positions, attributes and values, text
nodes and string values, comments, PIs, namespace nodes and mixed node-sets). The reference is Saxon-HE in XPath 1.0 compatibility mode when java and its jars are there
(`--saxon=DIR`, default `bench/build/saxon`; `scripts/saxon/XPathOracle.java` answers all queries of a file in one
JVM), compared exactly: elements by number, attributes and text with their element, values as values. Two places
where Saxon's compatibility mode is not XPath 1.0 are allowed for: exponents when numbers become strings, and
`sum()` of non-numbers; namespace nodes are compared per element as a set (XPath leaves their order open).
`--oracle=libxml` compares with libxml instead (elements by shape; not for queries that mix node kinds).

`check-against-dom.php` compares the following against a full DOM parse, for every file:
- whether the file is accepted at all;
- element and attribute counts;
- per element name, a spread of elements: byte range, start tag and ancestors;
- a sample of ids;
- every cut between consecutive milestones (pb, lb, cb, milestone), with and without `@part`.

## Licence

MIT, © Institute of Formal and Applied Linguistics, Charles University. See [LICENSE](LICENSE).
