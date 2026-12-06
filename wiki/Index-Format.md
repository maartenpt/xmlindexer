# Index format `xmlindexer/3`

One binary file per XML file, written by `xmlindexer index`. All numbers are little-endian. Readers must check the
magic and the version, and refuse anything else. A reader can mmap the file, or seek in it, and read only what a
question needs.

## Layout

```
header (64 bytes)
  magic        "XMLIDX03"
  version      u32 = 3
  sections     u32         number of entries in the table of contents
  file size    u64         of the XML file when it was indexed
  file mtime   u64         (seconds)
  elements     u64
  def length   u32         length of the definition text
  ix length    u32         length of the index list
  (reserved up to 64 bytes)
definition text            the index definition as declared (see below)
index list                 one line per declared index section ixN, in order: "value tok@lemma", "presence *@bbox" …
(padding to a multiple of 8)
table of contents          per section 64 bytes: name[32] (NUL-padded), width u32, reserved u32,
                           offset u64 (from the start of the file), count u64, reserved u64
sections                   each starting at a multiple of 8
```

**The index is valid only while the XML file's size and mtime are those in the header.** A reader must not use
offsets from a stale index. Because mtimes have one-second resolution, an index file whose own mtime is not later
than the recorded file mtime (built in the second the file last changed) is not trusted either: a same-size change
later in that second would go unnoticed. The process that has just built the index may use it (it checked that the
file did not change while it was read); the command line's `--trusted` says the caller has checked it.

## Section kinds

- **Column:** `count` values of `width` bytes (1, 2, 4 or 8, the smallest that holds the largest value).
- **String table** `X.str` + `X.off`: the strings back to back (width 1, count = bytes), and `count + 1` offsets.
  Strings are sorted bytewise, so a lookup is a binary search.
- **Lists** `X.lst` + `X.ref`: compressed ascending lists back to back (width 1), and where each starts. One list:

  ```
  count            LEB128
  skip table       only when count > 128: per block of 128, 16 bytes: first value u64, byte offset of the
                   block from the start of the blocks u64
  blocks           per block: the first value, then the differences to the previous one, all LEB128
  ```

  The count comes first, so a reader knows a list's length without decoding it. With the skip table it can decode
  only the block that holds a value.

## Sections

| Section | Kind | Content |
|---|---|---|
| `elm.start` | column | per element, in document order: byte offset of its `<` |
| `elm.len` | column | its length in bytes (the element ends at start + len, exclusive) |
| `elm.stag` | column | the length of its start tag |
| `elm.size` | column | its number of descendant elements: element e's descendants are e+1 … e+size |
| `elm.dist` | column | the distance to its parent (e − parent), 0 for the root |
| `elm.name` | column | its name id (index into `name`) |
| `elm.path` | column | its path summary node |
| `name.str/.off` | strings | element names, sorted: `{uri}local` (Clark notation) for an element in a namespace, `local` for one without |
| `name.lst/.ref` | lists | per name, its elements |
| `path.parent` | column | path summary: per node its parent node + 1 (0 for a top node) |
| `path.name` | column | its element name id |
| `path.count` | column | how many elements are on it |
| `att.str/.off` | strings | attribute names as written (`xml:id`), sorted; namespace declarations are not attributes |
| `att.name`, `att.att`, `att.count` | columns | per (element name, attribute): how many of those elements carry it |
| `ns.aware` | column | 1 when the file was read with namespace processing; 0 when it uses a prefix it does not declare (then it was read without, and names are local names) |
| `ns.str/.off` | strings | the namespace declarations in the document, as `prefix=uri` (`=uri` for a default namespace) |
| `ixN.str/.off` | strings | value and token indexes: the distinct values, sorted |
| `ixN.lst/.ref` | lists | per value its elements; for a presence index one list, of the elements that carry the attribute |

Offsets are byte positions in the file exactly as it is on disk, taken from expat's event positions, not found by
searching the text:
- `bytes[start, start+len)` is the element as written;
- `bytes[start, start+stag)` is its start tag;
- an empty-element tag has `len = stag`.

## Index definitions

What is indexed beyond the structure is declared, one line per index:

```
package  NAME          start from a package: structure, tei (default), teitok, all
value    ELM@ATT …     value index: attribute value → elements   (ELM or *, ATT or *)
presence ELM@ATT …     the elements that carry ATT
token    ELM@ATT …     like value, the value split at whitespace, each token indexed once per element
exclude  ELM@ATT …     never indexed
maxlen   N             longer values are not indexed (default 200)
prefix   P=URI …       for namespace-aware queries: P: stands for URI when the document does not declare P (tei package: prefix tei=http://www.tei-c.org/ns/1.0)
```

Every index has value indexes on `*@id` and `*@xml:id`, whatever the definition (an `exclude` cannot remove them).

`*@*` and `ELM@*` are resolved to the attribute names found in the file, so the index list holds real names only.
`xmlindexer packages` prints the packages.

**Names and namespaces.**
- Elements are stored with their namespace (`{http://www.tei-c.org/ns/1.0}div`).
- Attributes are stored as written (`xml:id`, `xlink:href`); the declarations in `ns` resolve their prefixes.
- Definitions use local element names, so `tok@lemma` covers a `tok` in any namespace.
- Readers match names in two ways: by local part (the default of `xmlindexer query`), or strictly as in XPath
  (`--namespaces`).
- Names are case-sensitive, as in XML.
