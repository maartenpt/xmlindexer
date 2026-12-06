#!/bin/sh
# sh scripts/check-python-reader.sh XMLINDEXER TMPDIR FILE.xml …
# The Python reader (python/xmlindex.py) against the PHP reader (php/XmlIndex.php, itself checked against DOM by
# check-against-dom.php and check-reader-ops.php): the same questions on a sample of ~250 elements per file
# (records, attributes, bytes, at, enclosing, context, inside, range, cuts with part/within/wrap, byId, value
# lookups, find, queryNumbers/exists and their refusals), answers compared line by line.
here=$(cd "$(dirname "$0")/.." && pwd)
bin=$1; tmp=$2; shift 2
bad=0; n=0
for f in "$@"; do
	ix="$tmp/$(basename "$f").pycheck.xmlidx"
	php -d memory_limit=2G "$here/scripts/dump-reader.php" "$here/php/XmlIndex.php" "$bin" "$ix" "$f" > "$tmp/php.out"
	python3 "$here/scripts/dump-reader.py" "$here/python" "$bin" "$ix" "$f" > "$tmp/py.out"
	lines=$(wc -l < "$tmp/php.out"); n=$((n + lines))
	if cmp -s "$tmp/php.out" "$tmp/py.out"; then echo "$(basename "$f"): $lines answers, identical"
	else bad=$((bad + 1)); echo "$(basename "$f"): DIFFERENT"; diff "$tmp/php.out" "$tmp/py.out" | head -10; fi
done
echo "$n answers compared, $bad files different"
[ $bad -eq 0 ]
