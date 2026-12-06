<?php
	// php scripts/check-reader-ops.php READER.php XMLINDEXER TMPDIR FILE.xml …
	//
	// Checks the PHP reader's navigation against DOMXPath, by ids, on TEITOK-style files (tok@id, s@id); 200 random
	// tokens per file:
	//   - enclosing($tok, "s") is ancestor::s[1];
	//   - context($tok|$s, "tok", m) is preceding::tok[position() <= m] and following::tok[position() <= m];
	//   - range($a, $b, "tok") is the document-order slice of //tok from a to b;
	//   - queryNumbers()/query() give what DOM counts and what query --offsets gives;
	//   - query() refuses attributes, numbers, text, the document node and comments, naming them.
	// Indexes go to TMPDIR. Large files need php -d memory_limit=… (DOM and full record lists).
require $argv[1];
$bin = $argv[2]; $tmp = $argv[3];
$bad = 0; $n = 0;
function chk ( $ok, $what ) { global $bad, $n; $n++; if ( !$ok ) { $bad++; if ( $bad < 15 ) echo "DIFF $what\n"; }; }
foreach ( array_slice($argv, 4) as $f ) {
	$ix = XmlIndex::get($f, "$tmp/" . md5($f) . ".xmlidx", array("bin" => $bin, "package" => "teitok"));
	$d = new DOMDocument(); $d->load($f, LIBXML_NONET | LIBXML_PARSEHUGE); $xp = new DOMXPath($d);
	$id = function ( $e ) use ( $ix ) { return $ix->attributes($ix->record($e))['id'] ?? null; };
	$toks = array(); foreach ( $xp->query("//tok") as $t ) $toks[] = $t->getAttribute("id");
	$nt = count($toks);
	mt_srand(7);
	$t0 = microtime(true);
	for ( $k = 0; $k < 200; $k++ ) {
		$i = mt_rand(0, $nt - 1); $tid = $toks[$i];
		$rec = $ix->byId($tid);
		// enclosing
		$s = $ix->enclosing($rec, "s");
		$ds = $xp->query("//tok[@id='$tid']/ancestor::s[1]")->item(0);
		chk(( $s ? ( $ix->attributes($s)['id'] ?? "?" ) : null ) === ( $ds ? $ds->getAttribute("id") : null ), basename($f) . " enclosing $tid");
		// context, tokens around a token and around its sentence
		foreach ( array(array($rec, "tok", "//tok[@id='$tid']"), $ds ? array($s, "tok", "//s[@id='" . $ds->getAttribute("id") . "']") : null) as $c ) {
			if ( !$c ) continue;
			list($r, $nm, $dq) = $c;
			$m = mt_rand(0, 8);
			$cx = $ix->context($r, $nm, $m);
			$want_b = array(); foreach ( $xp->query("$dq/preceding::{$nm}[position() <= $m]") as $x ) $want_b[] = $x->getAttribute("id");

			$want_a = array(); foreach ( $xp->query("$dq/following::{$nm}[position() <= $m]") as $x ) $want_a[] = $x->getAttribute("id");
			chk(array_map($id, $cx['before']) === $want_b, basename($f) . " context before $dq $m");
			chk(array_map($id, $cx['after']) === $want_a, basename($f) . " context after $dq $m");
		};
		// range
		$j = min($nt - 1, $i + mt_rand(0, 30));
		$rg = $ix->range($ix->byId($toks[$j]), $rec, "tok");
		chk(array_map($id, $rg) === array_slice($toks, $i, $j - $i + 1), basename($f) . " range $tid.." . $toks[$j]);
	};
	$t1 = microtime(true);
	// queryNumbers against the program's --offsets and DOM counts
	foreach ( array("//s", "//tok[@id]", "//s[1]/tok[last()]", "//tok/..") as $q ) {
		$ns = $ix->queryNumbers($q, $err);
		chk($ns !== false && count($ns) == $xp->query($q)->length, basename($f) . " queryNumbers $q ($err)");
		$recs = $ix->query($q, $err);
		$offs = array(); exec(escapeshellarg($bin) . " query --offsets --no-build --index=" . escapeshellarg($ix->index) . " " . escapeshellarg($q) . " " . escapeshellarg($f), $offs);
		chk(array_map(function ( $r ) { return $r['start'] . "\t" . $r['end']; }, $recs) === $offs, basename($f) . " query records $q");
	};
	foreach ( array("//@id" => "attributes", "count(//s)" => "a number", "//s/text()" => "text nodes", "/*/.." => "the document node", "//comment()" => "comments") as $q => $kind ) {
		$r = $ix->query($q, $err);
		// a general query with an empty answer has no node to name its kind by
		chk($r === false && ( $err === "the query gives $kind, not elements: $q" || ( $kind == "comments" && $err === "the query gives nodes other than elements, not elements: $q" ) ), basename($f) . " refusal $q: " . json_encode($err));
	};
	printf("%s: %d tokens, 200 rounds in %.0f ms\n", basename($f), $nt, ( $t1 - $t0 ) * 1e3);
};
echo "$n checks, $bad differences\n";
