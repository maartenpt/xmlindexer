<?php
	// php scripts/check-cql.php READER.php XMLINDEXER TMPDIR FILE.xml …
	//
	// Checks query --lang=cql against a brute-force reference written here with DOM and preg, independent of the
	// program's own matching: every token's value read from the DOM (word: @form, else the text), each condition
	// tested on every token (preg, so also a check of the literal / set / prefix / regex steps), every sequence
	// tried from every start token with every repetition count, within by the DOM ancestors.
	// Each file is indexed twice: with the default package (values read from the tokens) and with the teitok
	// package (value indexes on the token attributes), so both ways of answering a condition are compared.
	// Hits are compared as element numbers (--numbers): the n-th element of the document in document order, from 0.
require $argv[1];
$bin = $argv[2]; $tmp = $argv[3];
$bad = 0; $n = 0;
function chk ( $ok, $what ) { global $bad, $n; $n++; if ( !$ok ) { $bad++; if ( $bad < 15 ) echo "DIFF $what\n"; }; }

// the queries: only attributes the reference reads, values chosen to hit each matching step
$queries = array(
	'[lemma="decir"]', '[lemma="dec.*"]', '[lemma="dec(ir|ia)"]', '[lemma="d[aeiou]cir"]', '[lemma=".*ar"]',
	'[lemma=/ar$/]', '[lemma=/^de/]', '[lemma=/c/]', '[lemma="."]', '[lemma="d.c.r"]', '[lemma!="el"]',
	'[upos="VERB" & lemma=".*er"]', '[upos="NOUN" | upos="PROPN"]', '[!upos="PUNCT"]', '[!(upos="DET" | upos="ADP")]',
	'[nosuchatt=""]', '[nosuchatt="x"]', '[upos=""]', '"que"', '"Que"', '[word=/ue/]', '[word="[A-Z].*"]',
	'"que" [upos="VERB"]', '[upos="DET"]? [upos="NOUN"]', '[upos="ADJ"] []{0,2} [upos="NOUN"]',
	'[upos="ADJ"] []{0,2} [upos="NOUN"] within s', '[upos="DET"] [upos="ADJ"]{1,3} [upos="NOUN"]',
	'[] [lemma="decir"] []', '[upos="NOUN"]{2}', '[upos="ADP"]? [upos="DET"]? [upos="NOUN"] within s',
	'[upos="PUNCT"] [] within s', '[]{0,1} "y" []{0,1}',
	'[form="que"]', '[fform="que"]', '[nform="que"]', '[nform="QUE"]', '[fform="q.*"] [nform!="que"]',
	'[nform=/^Q/]', '[fform=""]', '[form="QUE"]',
);

function cond_ok ( $c, $vals, $i ) {
	switch ( $c['kind'] ) {
		case 'any': return true;
		case 'not': return !cond_ok($c['kid'], $vals, $i);
		case 'and': foreach ( $c['kids'] as $k ) if ( !cond_ok($k, $vals, $i) ) return false; return true;
		case 'or': foreach ( $c['kids'] as $k ) if ( cond_ok($k, $vals, $i) ) return true; return false;
		case 'cmp':
			$v = $vals($c['att'], $i);
			$t = $c['val'];
			if ( $c['slash'] ) $m = preg_match('/' . str_replace('/', '\/', $t) . '/u', $v);
			else if ( mb_strlen($t) == 1 ) $m = $v === $t;   // one special character alone: that character
			else $m = preg_match('/^(?:' . str_replace('/', '\/', $t) . ')$/u', $v);
			return $c['ne'] ? !$m : (bool)$m;
	};
}

// a small parser for the subset the queries above use (the program's parser is checked by its refusals elsewhere)
function parse ( $q, &$within ) {
	$within = null;
	if ( preg_match('/^(.*) within (\w+)$/', $q, $m) ) { $q = $m[1]; $within = $m[2]; };
	preg_match_all('/(\[(?:"[^"]*"|\/[^\/]*\/|[^\]"\/])*\]|"[^"]*")(\?|\{\d+(?:,\d+)?\})?/', $q, $ms, PREG_SET_ORDER);
	$toks = array();
	foreach ( $ms as $m ) {
		$body = $m[1][0] == '"' ? "word=" . $m[1] : substr($m[1], 1, -1);
		$min = 1; $max = 1;
		if ( !empty($m[2]) ) {
			if ( $m[2] == '?' ) { $min = 0; $max = 1; }
			else { preg_match('/(\d+)(?:,(\d+))?/', $m[2], $r); $min = (int)$r[1]; $max = isset($r[2]) ? (int)$r[2] : $min; };
		};
		$pos = 0;
		$toks[] = array('cond' => trim($body) === "" ? array('kind' => 'any') : p_or($body, $pos), 'min' => $min, 'max' => $max);
	};
	return $toks;
}
function p_ws ( $s, &$p ) { while ( $p < strlen($s) && $s[$p] == ' ' ) $p++; }
function p_or ( $s, &$p ) {
	$k = array(p_and($s, $p)); p_ws($s, $p);
	while ( $p < strlen($s) && $s[$p] == '|' ) { $p++; $k[] = p_and($s, $p); p_ws($s, $p); };
	return count($k) == 1 ? $k[0] : array('kind' => 'or', 'kids' => $k);
}
function p_and ( $s, &$p ) {
	$k = array(p_not($s, $p)); p_ws($s, $p);
	while ( $p < strlen($s) && $s[$p] == '&' ) { $p++; $k[] = p_not($s, $p); p_ws($s, $p); };
	return count($k) == 1 ? $k[0] : array('kind' => 'and', 'kids' => $k);
}
function p_not ( $s, &$p ) {
	p_ws($s, $p);
	if ( $s[$p] == '!' ) { $p++; return array('kind' => 'not', 'kid' => p_not($s, $p)); };
	if ( $s[$p] == '(' ) { $p++; $c = p_or($s, $p); p_ws($s, $p); $p++; return $c; };
	preg_match('/\G(\w+)\s*(!?=)\s*([\"\/])((?:\\\\.|(?!\3).)*)\3/A', $s, $m, 0, $p);
	$p += strlen($m[0]);
	return array('kind' => 'cmp', 'att' => $m[1], 'ne' => $m[2] == '!=', 'slash' => $m[3] == '/', 'val' => $m[4]);
}

foreach ( array_slice($argv, 4) as $f ) {
	$d = new DOMDocument(); $d->load($f, LIBXML_NONET | LIBXML_PARSEHUGE); $xp = new DOMXPath($d);
	$num = new SplObjectStorage(); $k = 0;
	foreach ( $xp->query("//*") as $e ) $num[$e] = $k++;
	$tl = $xp->query("//tok"); if ( !$tl->length ) $tl = $xp->query("//w | //pc");
	$toks = iterator_to_array($tl);
	$nt = count($toks);
	// word is form; TEITOK's chain: no @nform → fform, no @fform → form, no @form → the text
	$up = array("form" => "#text", "fform" => "form", "nform" => "fform");
	$vals = function ( $att, $i ) use ( $toks, $up, &$vals ) {
		if ( $att == "word" ) $att = "form";
		$t = $toks[$i];
		if ( $t->hasAttribute($att) ) return $t->getAttribute($att);
		if ( !isset($up[$att]) ) return "";
		return $up[$att] == "#text" ? $t->textContent : $vals($up[$att], $i);
	};
	foreach ( array("tei", "teitok") as $pkg ) {
		$ix = XmlIndex::get($f, "$tmp/" . md5($f) . ".$pkg.xmlidx", array("bin" => $bin, "package" => $pkg));
		foreach ( $queries as $q ) {
			$qt = parse($q, $within);
			// the reference
			$flags = array();
			foreach ( $qt as $j => $t ) for ( $i = 0; $i < $nt; $i++ ) $flags[$j][$i] = cond_ok($t['cond'], $vals, $i);
			$want = array();
			for ( $i = 0; $i < $nt; $i++ ) {
				$ends = array();
				$walk = function ( $j, $p ) use ( &$walk, &$ends, $qt, $flags, $nt ) {
					if ( $j == count($qt) ) { $ends[$p] = 1; return; };
					for ( $c = 0, $q = $p; $c <= $qt[$j]['max']; $c++ ) {
						if ( $c >= $qt[$j]['min'] ) $walk($j + 1, $q);
						if ( $c == $qt[$j]['max'] || $q >= $nt || !$flags[$j][$q] ) break;
						$q++;
					};
				};
				$walk(0, $i);
				ksort($ends);
				foreach ( array_keys($ends) as $e ) {
					if ( $e <= $i ) continue;
					$a = $toks[$i]; $b = $toks[$e - 1];
					if ( $within ) {
						$ok = false;
						for ( $x = $a->parentNode; $x && $x instanceof DOMElement; $x = $x->parentNode )
							if ( $x->localName == $within ) { for ( $y = $b; $y && $y !== $x; $y = $y->parentNode ); if ( $y ) { $ok = true; break; }; };
						if ( !$ok ) continue;
					};
					$single = count($qt) == 1 && $qt[0]['min'] == 1 && $qt[0]['max'] == 1;
					$want[] = $single ? (string)$num[$a] : $num[$a] . "\t" . $num[$b];
				};
			};
			$got = array(); $rc = 0;
			exec(escapeshellarg($bin) . " query --lang=cql --numbers --no-build --index=" . escapeshellarg($ix->index) . " " . escapeshellarg($q) . " " . escapeshellarg($f) . " 2>&1", $got, $rc);
			chk($rc == 0 && $got === $want, basename($f) . " $pkg $q: " . count($got) . " hits, reference " . count($want) . ( $rc ? " (" . implode(" ", $got) . ")" : "" ));
		};
	};
};
echo "$n checks, $bad differences\n";
exit($bad ? 1 : 0);
