<?php
	// php scripts/dump-reader.php READER.php XMLINDEXER INDEX FILE.xml: the PHP reader's answers on a fixed sample of
	// the file's elements, one JSON line per question (scripts/check-python-reader.sh compares them with Python's)
require $argv[1];
$ix = XmlIndex::get($argv[4], $argv[3], array("bin" => $argv[2]));
function out ( $what, $v ) { echo json_encode(array($what, $v), JSON_UNESCAPED_UNICODE | JSON_UNESCAPED_SLASHES | JSON_PARTIAL_OUTPUT_ON_ERROR), "\n"; }
if ( !$ix ) { out("refused", true); exit; };
function pairs ( $a ) { $r = array(); foreach ( $a as $k => $v ) $r[] = array((string)$k, $v); return $r; }
$names = $ix->names();
out("names", pairs($names));
$atts = array(); foreach ( $ix->atts() as $n => $as ) $atts[] = array($n, pairs($as)); out("atts", $atts);
arsort($names); $freq = $ix::local(array_key_first($names));
foreach ( array_keys($names) as $n ) { $l = $ix::local($n); out("count $l", $ix->count($l)); };
$step = max(1, intdiv($ix->elements, 250));
for ( $e = 0; $e < $ix->elements; $e += $step ) {
	$r = $ix->record($e); out("record $e", $r);
	$at = $ix->attributes($r); out("attributes $e", pairs($at));
	out("xml $e", md5($ix->xml($r)));
	out("at $e", $ix->at($r['start'])['e']);
	$enc = $ix->enclosing($r, array("s", "p", "div", "l", "body")); out("enclosing $e", $enc ? $enc['e'] : null);
	$enc = $ix->enclosing($r, array("s", "p", "div", "l", "body"), true); out("outermost $e", $enc ? $enc['e'] : null);
	out("context $e", $ix->context($r, $freq, 3));
	out("inside $e", array_slice($ix->inside($r, $freq), 0, 5));
	$e2 = min($ix->elements - 1, $e + 37); $rg = $ix->range($ix->record($e2), $r, $freq);
	out("range $e", array(count($rg), $rg ? $rg[0] : null, $rg ? end($rg) : null));
	$nx = $ix->numbers($r['name'], $e + 1); $to = $nx ? $ix->record($nx[0]) : null;
	foreach ( array(array(), array("part" => "part"), array("within" => "text", "wrap" => "frag"), array("within" => "body", "part" => "part")) as $o ) {
		$c = $ix->cut($r, $to, $o); out("cut $e " . json_encode($o), $c === false ? false : md5($c));
		$c = $ix->cut($r, null, $o); out("cut-end $e " . json_encode($o), $c === false ? false : md5($c));
	};
	foreach ( array("id", "xml:id") as $a ) if ( isset($at[$a]) ) { $b = $ix->byId($at[$a]); out("byId $e $a", $b ? $b['e'] : $b); };
	foreach ( $ix->indexes as $x ) if ( $x['kind'] == "value" && isset($at[$x['att']]) ) {
		$l = $ix::local($r['name']);
		out("withValue $e $l@" . $x['att'], $ix->withValue($l, $x['att'], $at[$x['att']]));
		$f = $ix->find($l, $x['att'], $at[$x['att']]); out("find $e $l@" . $x['att'], $f ? $f['e'] : null);
	};
};
out("byId missing", $ix->byId("no-such-id-at-all"));
foreach ( array("//$freq", "//*[@id][1]", "(//$freq)[last()]", "//@id", "count(//*)") as $q ) {
	$ns = $ix->queryNumbers($q, $err, 50); out("query $q", $ns === false ? array("error", $err) : $ns);
	$x = $ix->exists($q, $err); out("exists $q", $x);
};
