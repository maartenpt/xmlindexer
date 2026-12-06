<?php
	// php scripts/check-queries.php [--bin=PATH] [--max=N] [--queries=N] [--oracle=saxon|libxml] [--saxon=DIR] FILE.xml|DIR …
	//
	// Compares `xmlindexer query` with a reference XPath implementation on generated queries:
	// - saxon (the default when java and the Saxon-HE jars are there; DIR default bench/build/saxon): Saxon-HE in XPath
	//   1.0 compatibility mode (scripts/saxon/XPathOracle.java), one JVM per file for all its queries. Answers are
	//   compared exactly: elements by their number in document order, attributes and text nodes with their element,
	//   values as values. Two allowances for where Saxon's compatibility mode is not XPath 1.0: it writes doubles of
	//   1e6 and up (and below 1e-6) with an exponent inside strings, where XPath 1.0 writes them out; and its sum()
	//   casts strings to doubles (an error for "abc"), so it is asked sum((X) ! number(.)), XPath 1.0's meaning;
	// - libxml (PHP DOMXPath): elements compared by shape (see below). libxml keeps CDATA sections as text nodes of
	//   their own, so documents are loaded with LIBXML_NOCDATA. For every file, queries
	// are made from its own names, attributes and values:
	//   //E, //E[@a], //E[@a='v'], //E[@a!='v'], //P/E, //A//E, /ROOT/E, //*[@a], //P/E[@a and @b] …
	// and the same questions in other XPath forms (descendant::E, .//E, ROOT/E, //E | //F, //E[@a][@b],
	// //E["v" = @a] …), compared with the DOM's answer to the plain form, and the forms only the step-by-step evaluator
	// answers: positions (//E[1], (//E)[last()]), all element axes, not(), or, count(), tests on child elements.
	// and both sides must select the same elements in the same order. xmlindexer's answers are compared through
	// their byte ranges (parsed, reduced to names, attributes and text), the DOM's through the nodes themselves.
	// Prints only differences, then a summary; exit code 1 when there are differences.
	ini_set("memory_limit", "-1");
	$bin = __DIR__ . "/../build/xmlindexer";
	$max = 20; $nq = 60; $targets = array(); $strict = false; $lookup = false; $oracle = null; $saxondir = __DIR__ . "/../bench/build/saxon";
	foreach ( array_slice($argv, 1) as $a ) {
		if ( preg_match('/^--bin=(.+)$/', $a, $m) ) $bin = $m[1];
		else if ( preg_match('/^--max=(\d+)$/', $a, $m) ) $max = (int)$m[1];
		else if ( preg_match('/^--queries=(\d+)$/', $a, $m) ) $nq = (int)$m[1];
		else if ( $a == "--namespaces" ) $strict = true;
		else if ( preg_match('/^--oracle=(saxon|libxml)$/', $a, $m) ) $oracle = $m[1];
		else if ( preg_match('/^--saxon=(.+)$/', $a, $m) ) $saxondir = $m[1];
		else if ( $a == "--lookup" ) $lookup = true;   # the same questions in the lookup language, where it can ask them   # compare namespace-aware queries (prefixes bound on both sides)
		else $targets[] = $a;
	};
	if ( !$targets ) { fwrite(STDERR, "usage: php scripts/check-queries.php [--bin=PATH] [--max=N] [--queries=N] FILE.xml|DIR …\n"); exit(2); };
	$files = array();
	foreach ( $targets as $t ) {
		if ( !is_dir($t) ) { $files[] = $t; continue; };
		$found = array();
		$it = new RecursiveIteratorIterator(new RecursiveDirectoryIterator($t, FilesystemIterator::SKIP_DOTS));
		foreach ( $it as $f ) if ( substr($f, -4) == ".xml" && $f->isFile() ) $found[(string)$f] = $f->getSize();
		arsort($found);
		$files = array_merge($files, array_slice(array_keys($found), 0, $max));
	};
	$home = sys_get_temp_dir() . "/xmlindexer-q-" . getmypid();
	putenv("XMLINDEXER_HOME=$home");
	# Saxon: the jars and the oracle, compiled once into the temporary folder
	$saxoncp = null;
	$jars = glob("$saxondir/*.jar") ?: array();
	if ( $oracle != "libxml" && $jars && trim((string)shell_exec("command -v javac")) !== "" ) {
		@mkdir("$home/oracle", 0777, true);
		exec("javac -cp " . escapeshellarg(implode(":", $jars)) . " -d " . escapeshellarg("$home/oracle") . " " . escapeshellarg(__DIR__ . "/saxon/XPathOracle.java") . " 2>&1", $o, $rc);
		if ( $rc == 0 ) $saxoncp = implode(":", $jars) . ":$home/oracle";
		else fwrite(STDERR, "cannot compile the Saxon oracle: " . implode(" ", $o) . "\n");
	};
	if ( $oracle == "saxon" && !$saxoncp ) { fwrite(STDERR, "--oracle=saxon needs java, javac and the Saxon-HE jars in $saxondir (--saxon=DIR)\n"); exit(2); };
	if ( !$oracle ) $oracle = $saxoncp ? "saxon" : "libxml";

	# CMD's output as exact lines (exec() strips trailing white space, which text nodes have) and its exit code
	function run_lines ( $cmd, &$out, &$rc ) {
		$o = (string)shell_exec("$cmd; echo \"\x01\$?\"");
		$cut = strrpos($o, "\x01");
		$rc = (int)substr($o, $cut + 1);
		$o = substr($o, 0, $cut);
		$out = $o === "" ? array() : explode("\n", substr($o, -1) == "\n" ? substr($o, 0, -1) : $o);
	}

	# Saxon's answers to QUERIES on FILE: per query array(kind, lines)
	function saxon_answers ( $file, $queries, $nspairs ) {
		global $saxoncp, $home, $tot;
		file_put_contents("$home/queries.txt", implode("\n", $queries) . "\n");
		$t = hrtime(true);
		$cmd = "java -Xss16m -cp " . escapeshellarg($saxoncp) . " XPathOracle " . escapeshellarg($file) . " " . escapeshellarg("$home/queries.txt");
		foreach ( $nspairs as $pu ) $cmd .= " " . escapeshellarg($pu);
		run_lines("$cmd 2>" . escapeshellarg("$home/saxon.err"), $out, $rc);   # warnings stay out of the answers
		$tot['ms_dom'] += ( hrtime(true) - $t ) / 1e6;
		$ans = array(); $cur = null;
		foreach ( $out as $line ) {
			if ( preg_match('/^#(\d+)\t(\w+)$/', $line, $m) ) { $cur = (int)$m[1]; $ans[$cur] = array($m[2], array()); continue; };
			if ( $cur !== null ) $ans[$cur][1][] = $line;
		};
		if ( $rc != 0 ) fwrite(STDERR, basename($file) . ": Saxon failed: " . substr((string)@file_get_contents("$home/saxon.err"), 0, 300) . "\n");
		return $ans;
	}

	# a double as XPath 1.0 writes it (for Saxon's exponents)
	function plain_number ( $m ) {
		$x = (float)$m[0];
		if ( $x == floor($x) && abs($x) < 1e15 ) return sprintf("%.0f", $x);
		$s = rtrim(sprintf("%.20F", $x), "0");
		return rtrim($s, ".");
	}

	# runs of namespace lines of one element, sorted
	function ns_sorted ( $lines ) {
		$out = array(); $run = array(); $el = null;
		foreach ( $lines as $l ) {
			if ( preg_match('/^(\d+)\t#namespace\t/', $l, $m) && ( $el === null || $el === $m[1] ) ) { $el = $m[1]; $run[] = $l; continue; };
			if ( $run ) { sort($run); $out = array_merge($out, $run); $run = array(); $el = null; };
			if ( preg_match('/^(\d+)\t#namespace\t/', $l, $m) ) { $el = $m[1]; $run[] = $l; continue; };
			$out[] = $l;
		};
		if ( $run ) { sort($run); $out = array_merge($out, $run); };
		return $out;
	}

	# xmlindexer's answer (--numbers) against Saxon's (KIND, LINES)
	function saxon_check ( $file, $q, $got, $want ) {
		global $tot;
		list($kind, $lines) = $want;
		if ( $kind == "error" ) { bad(basename($file) . " $q: Saxon refused it: " . implode(" ", $lines)); return; };
		$tot['hits'] += $kind == "nodes" ? count($lines) : 1;
		if ( $kind == "number" ) {
			$g = implode("", $got); $w = $lines[0] ?? "";
			$gn = $g === "NaN" ? NAN : ( $g === "Infinity" ? INF : ( $g === "-Infinity" ? -INF : (float)$g ) );
			$wn = (float)$w; if ( $w === "NaN" ) $wn = NAN; if ( $w === "Infinity" ) $wn = INF; if ( $w === "-Infinity" ) $wn = -INF;
			if ( !( ( is_nan($gn) && is_nan($wn) ) || $gn == $wn || abs($gn - $wn) <= 1e-9 * max(1, abs($wn)) ) || ( !is_numeric($g) && !in_array($g, array("NaN", "Infinity", "-Infinity")) ) )
				bad(basename($file) . " $q: xmlindexer " . json_encode($g) . ", Saxon " . json_encode($w));
			return;
		};
		# namespace nodes have no order of their own in XPath: sorted per element on both sides
		$got = ns_sorted($got); $lines = ns_sorted($lines);
		if ( $got === $lines ) return;
		if ( $kind == "string" && count($got) == 1 && count($lines) == 1 && preg_replace_callback('/-?\d+(?:\.\d+)?E-?\d+/', "plain_number", $lines[0]) === $got[0] ) return;
		$i = 0;
		while ( $i < count($got) && $i < count($lines) && $got[$i] === $lines[$i] ) $i++;
		bad(basename($file) . " $q: xmlindexer " . count($got) . " lines, Saxon " . count($lines) . " ($kind); first difference at " . ( $i + 1 ) . ": " . json_encode($got[$i] ?? null, JSON_UNESCAPED_UNICODE) . " vs " . json_encode($lines[$i] ?? null, JSON_UNESCAPED_UNICODE));
	}

	function shape ( DOMNode $n ) {
		if ( $n->nodeType == XML_TEXT_NODE || $n->nodeType == XML_CDATA_SECTION_NODE ) return $n->nodeValue;
		if ( $n->nodeType != XML_ELEMENT_NODE ) return "";
		$atts = array();
		foreach ( $n->attributes as $a ) $atts[] = $a->nodeName . "=" . $a->nodeValue;
		sort($atts);
		$kids = "";
		foreach ( $n->childNodes as $c ) $kids .= shape($c);
		return "<" . $n->localName . " " . implode(" ", $atts) . ">" . $kids . "</>";
	};
	# xmlindexer's path → the same query in XPath 1.0 with local-name() steps
	function to_xpath ( $q ) {
		# quoted strings are matched first and left as they are (a value like 'https://a.b/c' has slashes too)
		return preg_replace_callback('#\'[^\']*\'|"[^"]*"|(/+)([\w.\-:]+|\*)#u', function ( $m ) {
			if ( !isset($m[1]) || $m[1] === "" ) return $m[0];
			if ( $m[2] == "*" ) return $m[1] . "*";
			$c = strrpos($m[2], ":"); $ln = $c === false ? $m[2] : substr($m[2], $c + 1);
			return $m[1] . "*[local-name()='$ln']";
		}, $q);
	};
	# an XPath query from the generator → the lookup language, or null when lookup has no form for it
	function to_lookup ( $q ) {
		$name = '([\w.\-:]+|\*)';
		$test = "(?:\\[@([\\w.\\-:]+)(?:(!?=)'([^']*)')?\\])?";
		if ( preg_match("#^//$name$test\$#u", $q, $m) ) return "select " . $m[1] . cond($m);
		if ( preg_match("#^//$name//$name$test\$#u", $q, $m) ) return "select " . $m[2] . cond(array_slice($m, 1)) . " in " . $m[1];
		return null;
	};
	function cond ( $m ) {
		if ( empty($m[2]) ) return "";
		if ( empty($m[3]) ) return " where " . $m[2];
		return " where " . $m[2] . " " . $m[3] . " '" . $m[4] . "'";
	};
	function lit ( $v ) { return strpos($v, "'") === false ? "'$v'" : ( strpos($v, '"') === false ? "\"$v\"" : null ); };

	# attributes or a value: xmlindexer's printed answer against DOMXPath::evaluate()
	function value_check ( $bin, $nsargs, $file, $q, $dq, $kind, $xp, $asis ) {
		global $tot;
		$t = hrtime(true);
		run_lines(escapeshellarg($bin) . " query$nsargs " . escapeshellarg($q) . " " . escapeshellarg($file) . " 2>&1", $out, $rc);
		$tot['ms_x'] += ( hrtime(true) - $t ) / 1e6;
		if ( $rc != 0 ) { bad(basename($file) . " $q: xmlindexer failed: " . implode(" ", array_slice($out, 0, 2))); return; };
		$want = @$xp->evaluate($asis ? $dq : to_xpath($dq));
		if ( $want === false ) { bad(basename($file) . " $q: DOM refused $dq"); return; };
		$tot['hits']++;
		if ( $kind == "texts" ) {
			$w = array();
			foreach ( $want as $tn ) $w[] = $tn->nodeValue;
			$g = array();
			foreach ( $out as $line ) $g[] = html_entity_decode($line, ENT_QUOTES | ENT_XML1, "UTF-8");
			if ( $g !== $w ) bad(basename($file) . " $q: xmlindexer " . count($g) . " text nodes, DOM " . count($w));
			return;
		};
		if ( $kind == "atts" ) {
			$w = array();
			foreach ( $want as $a ) $w[] = $a->nodeName . "=" . $a->nodeValue;
			$g = array();
			foreach ( $out as $line ) { if ( !preg_match('/^([^=]+)="(.*)"$/s', $line, $m) ) { $g[] = "?$line"; continue; }; $g[] = $m[1] . "=" . html_entity_decode($m[2], ENT_QUOTES | ENT_XML1, "UTF-8"); };
			if ( $g !== $w ) bad(basename($file) . " $q: xmlindexer " . count($g) . " attributes, DOM " . count($w) . ( count($g) == count($w) ? ", first difference: " . json_encode(array_values(array_diff_assoc($g, $w))[0] ?? null) . " vs " . json_encode(array_values(array_diff_assoc($w, $g))[0] ?? null) : "" ));
			return;
		};
		$got = implode("\n", $out);
		if ( is_bool($want) ) $same = $got === ( $want ? "true" : "false" );
		else if ( is_float($want) ) { $gn = $got === "NaN" ? NAN : ( $got === "Infinity" ? INF : ( $got === "-Infinity" ? -INF : (float)$got ) ); $same = ( is_nan($want) && is_nan($gn) ) || $gn == $want || abs($gn - $want) <= 1e-9 * max(1, abs($want)); }
		else $same = $got === (string)$want;
		if ( !$same ) bad(basename($file) . " $q: xmlindexer " . json_encode($got, JSON_UNESCAPED_UNICODE) . ", DOM " . json_encode($want, JSON_UNESCAPED_UNICODE));
	}

	$tot = array("files" => 0, "queries" => 0, "hits" => 0, "bad" => 0, "ms_x" => 0, "ms_dom" => 0);
	function bad ( $what ) { global $tot; $tot['bad']++; if ( $tot['bad'] <= 40 ) print "DIFF $what\n"; };

	foreach ( $files as $file ) {
		$dom = new DOMDocument();
		if ( !@$dom->load($file, LIBXML_PARSEHUGE | LIBXML_NONET | LIBXML_NOCDATA) ) continue;
		$xp = new DOMXPath($dom);
		$tot['files']++;
		# strict mode: a prefix per namespace, bound in DOMXPath and passed to xmlindexer
		$pfx = array(); $nsargs = "";
		if ( $strict ) {
			foreach ( $dom->getElementsByTagName("*") as $el ) if ( $el->namespaceURI !== null && !isset($pfx[$el->namespaceURI]) ) $pfx[$el->namespaceURI] = "p" . count($pfx);
			foreach ( $pfx as $uri => $p ) { $xp->registerNamespace($p, $uri); $nsargs .= " --ns " . escapeshellarg("$p=$uri"); };
			if ( !$pfx ) $nsargs = " --namespaces";
		};
		# the file's own vocabulary
		$names = array(); $pairs = array(); $atts = array(); $vals = array(); $svals = array();
		foreach ( $dom->getElementsByTagName("*") as $el ) {
			$ln = $strict && $el->namespaceURI !== null ? $pfx[$el->namespaceURI] . ":" . $el->localName : $el->localName;
			$names[$ln] = 1;
			$sv = $el->textContent;
			if ( count($svals[$ln] ?? array()) < 2 && trim($sv) !== "" && mb_strlen($sv) <= 40 && strpbrk($sv, "\r\n\t") === false && lit($sv) !== null ) $svals[$ln][$sv] = 1;
			if ( $el->parentNode instanceof DOMElement ) {
				$pn = $el->parentNode;
				$pl = $strict && $pn->namespaceURI !== null ? $pfx[$pn->namespaceURI] . ":" . $pn->localName : $pn->localName;
				$pairs[$pl . "/" . $ln] = 1;
			};
			foreach ( $el->attributes as $a ) {
				if ( $a->prefix && $a->prefix != "xml" ) continue;
				$atts[$ln][$a->nodeName] = 1;
				if ( count($vals[$ln][$a->nodeName] ?? array()) < 3 ) $vals[$ln][$a->nodeName][$a->nodeValue] = 1;
			};
		};
		$re = $dom->documentElement;
		$root = $strict && $re->namespaceURI !== null ? $pfx[$re->namespaceURI] . ":" . $re->localName : $re->localName;
		$qs = array();
		foreach ( array_keys($names) as $n ) {
			$qs[] = "//$n";
			foreach ( array_keys($atts[$n] ?? array()) as $a ) {
				$qs[] = "//{$n}[@$a]";
				$qs[] = "//*[@$a]";
				foreach ( array_keys($vals[$n][$a] ?? array()) as $v ) {
					if ( lit($v) === null ) continue;
					$qs[] = "//{$n}[@$a=" . lit($v) . "]";
					$qs[] = "//{$n}[@$a!=" . lit($v) . "]";
				};
			};
			$qs[] = "/$root/$n";
			$qs[] = "/$root//$n";
		};
		# the same questions in other XPath forms (the full parser, 2026-12-04): array(xmlindexer's query, the DOM's)
		$ns = array_keys($names);
		foreach ( array_slice($ns, 0, 6) as $k => $n ) {
			$qs[] = array("descendant::$n", "//$n");
			$qs[] = array(".//$n", "//$n");
			$qs[] = array("$root/$n", "/$root/$n");
			$qs[] = array("/$root/child::$n", "/$root/$n");
			$qs[] = array("/descendant-or-self::$n", "//$n");
			if ( isset($ns[$k + 1]) ) $qs[] = "//$n | //{$ns[$k + 1]}";
			$as = array_keys($atts[$n] ?? array());
			if ( count($as) >= 2 ) $qs[] = array("//{$n}[@{$as[0]}][@{$as[1]}]", "//{$n}[@{$as[0]} and @{$as[1]}]");
			foreach ( $as as $a ) foreach ( array_keys($vals[$n][$a] ?? array()) as $v ) {
				if ( strpos($v, '"') !== false || lit($v) === null ) continue;
				$qs[] = array("//{$n}[ \"$v\" = @$a ]", "//{$n}[@$a=" . lit($v) . "]");
				break 2;
			};
		};
		# stage 2 (2026-12-04): element axes, positions, and/or/not(), counts, filter expressions. The DOM side is
		# written out (third element true): names as *[local-name()='x'] unless namespaces are compared
		$N = function ( $n ) use ( $strict ) { return $strict || $n == "*" ? $n : "*[local-name()='$n']"; };
		foreach ( array_slice($ns, 0, 8) as $k => $n ) {
			$m = $ns[($k + 1) % count($ns)];
			$d = $N($n); $dm = $N($m);
			foreach ( array(
				array("//{$n}[1]", "//{$d}[1]"), array("//{$n}[last()]", "//{$d}[last()]"),
				array("//{$n}[position() < 3]", "//{$d}[position() < 3]"), array("(//$n)[1]", "(//$d)[1]"),
				array("(//$n)[last()]", "(//$d)[last()]"), array("(//$n | //$m)[2]", "(//$d | //$dm)[2]"),
				array("//$n/..", "//$d/.."), array("//$n/parent::*", "//$d/parent::*"),
				array("//$n/ancestor::*", "//$d/ancestor::*"), array("//$n/ancestor-or-self::$m", "//$d/ancestor-or-self::$dm"),
				array("//$n/following-sibling::*[1]", "//$d/following-sibling::*[1]"),
				array("//$n/preceding-sibling::*[1]", "//$d/preceding-sibling::*[1]"),
				array("//$n/following-sibling::$m", "//$d/following-sibling::$dm"),
				array("//$n/preceding-sibling::{$m}[last()]", "//$d/preceding-sibling::{$dm}[last()]"),
				array("//$n/following::{$m}[1]", "//$d/following::{$dm}[1]"),
				array("//$n/preceding::{$m}[1]", "//$d/preceding::{$dm}[1]"),
				array("//$n/self::$n", "//$d/self::$d"), array("//$n/descendant-or-self::$m", "//$d/descendant-or-self::$dm"),
				array("//*[$n]", "//*[$d]"), array("//*[not($n)][$m]", "//*[not($d)][$dm]"),
				array("//*[count($n) > 1]", "//*[count($d) > 1]"), array("//*[$n][1]", "//*[$d][1]"),
				array("//$n/*[2]", "//$d/*[2]"), array("//*[local-name() = '$n'][last()]", "//*[local-name() = '$n'][last()]"),
				array("//{$n}[position() = last() - 1]", "//{$d}[position() = last() - 1]"),
				array("//{$n}[following-sibling::$m or preceding-sibling::$m]", "//{$d}[following-sibling::$dm or preceding-sibling::$dm]"),
			) as $pair ) {
				if ( $n == $root && $pair[0] == "//$n/.." ) continue;   # the document node: refused, it is not an element
				$qs[] = array($pair[0], $pair[1], true);
			};
			$as = array_keys($atts[$n] ?? array());
			foreach ( array_slice($as, 0, 2) as $a ) {
				$qs[] = array("//{$n}[not(@$a)]", "//{$d}[not(@$a)]", true);
				$qs[] = array("//{$n}[@$a][2]", "//{$d}[@$a][2]", true);
				$qs[] = array("//*[$n/@$a]", "//*[$d/@$a]", true);
				foreach ( array_keys($vals[$n][$a] ?? array()) as $v ) {
					if ( lit($v) === null ) continue;
					$qs[] = array("//{$n}[@$a=" . lit($v) . " or not(@$a)]", "//{$d}[@$a=" . lit($v) . " or not(@$a)]", true);
					$qs[] = array("//{$n}[@$a=" . lit($v) . "]/following-sibling::*[1]", "//{$d}[@$a=" . lit($v) . "]/following-sibling::*[1]", true);
					$qs[] = array("//*[$n/@$a=" . lit($v) . "]", "//*[$d/@$a=" . lit($v) . "]", true);
					$qs[] = array("//*[$n/@$a!=" . lit($v) . "]", "//*[$d/@$a!=" . lit($v) . "]", true);
					$qs[] = array("//*[not(.//$n/@$a=" . lit($v) . ")]", "//*[not(.//$d/@$a=" . lit($v) . ")]", true);
					$qs[] = array("//*[descendant::{$n}[@$a=" . lit($v) . "]]", "//*[descendant::{$d}[@$a=" . lit($v) . "]]", true);
					$qs[] = array("//{$n}[@$a=" . lit($v) . " and not(following-sibling::*)]", "//{$d}[@$a=" . lit($v) . " and not(following-sibling::*)]", true);
					if ( is_numeric($v) ) $qs[] = array("//{$n}[@$a >= $v]", "//{$d}[@$a >= $v]", true);
					break;
				};
			};
		};
		# stage 3 (2026-12-04): attributes and values as results, the string and number functions on attribute values,
		# attribute tests answered from the value tables. Fourth element: what the answer is ("atts" or "value")
		foreach ( array_slice($ns, 0, 8) as $k => $n ) {
			$d = $N($n);
			$qs[] = array("count(//$n)", "count(//$d)", true, "value");
			foreach ( array_slice(array_keys($atts[$n] ?? array()), 0, 3) as $a ) {
				$v = array_keys($vals[$n][$a] ?? array())[0] ?? null;
				$qs[] = array("//$n/@$a", "//$d/@$a", true, "atts");
				$qs[] = array("//{$n}[@$a]/@*", "//{$d}[@$a]/@*", true, "atts");
				$qs[] = array("//$n/@$a | //$n/@*", "//$d/@$a | //$d/@*", true, "atts");
				foreach ( array("count(//$n/@$a)", "string(//$n/@$a)", "name(//$n/@$a)", "boolean(//{$n}[@$a])", "string-length(//$n/@$a)",
					"normalize-space(//$n/@$a)", "translate(//$n/@$a, 'aeiou-', 'AEIOU')", "substring(//$n/@$a, 2, 3)", "concat(//$n/@$a, '|', count(//$n))",
					"substring-before(//$n/@$a, '-')", "substring-after(//$n/@$a, '-')", "sum(//$n/@$a)", "round(sum(//$n/@$a) div 3)", "floor(count(//$n) div 2)",
					"count(//{$n}[string-length(@$a) > 3])", "count(//{$n}[@$a > 5])", "count(//{$n}[@$a <= 2.5])", "count(//{$n}[not(@$a = 1)])" ) as $vq )
					$qs[] = array($vq, str_replace("//$n", "//$d", $vq), true, "value");
				if ( $v !== null && lit($v) !== null && $v !== "" ) {
					$pre = mb_substr($v, 0, max(1, intdiv(mb_strlen($v), 2))); $mid = mb_substr($v, intdiv(mb_strlen($v), 3), 2);
					foreach ( array("//{$n}[starts-with(@$a, " . lit($pre) . ")]", "//{$n}[contains(@$a, " . lit($mid) . ")]", "//{$n}[@$a != " . lit($v) . "]",
						"//{$n}[@$a > " . lit($v) . "]", "//{$n}[starts-with(@$a, " . lit($pre) . ") and not(@$a = " . lit($v) . ")]" ) as $eq )
						if ( lit($pre) !== null && lit($mid) !== null ) $qs[] = array($eq, str_replace("//$n", "//$d", $eq), true);
					$qs[] = array("count(//{$n}[contains(@$a, " . lit($mid) . ")]/@$a)", "count(//{$d}[contains(@$a, " . lit($mid) . ")]/@$a)", true, "value");
				};
			};
		};
		# stage 4 (2026-12-04): text nodes and the string values of elements. Templates with @N@ for the name; the
		# fourth element: "texts" (text nodes), "value", or none (elements)
		$t4 = function ( $tpl, $kind = null ) use ( &$qs, $N ) {
			return function ( $n ) use ( $tpl, $kind, &$qs, $N ) {
				$q = array(str_replace("@N@", $n, $tpl), str_replace("@N@", $N($n), $tpl), true);
				if ( $kind ) $q[] = $kind;
				$qs[] = $q;
			};
		};
		foreach ( array("count(//text())" => "value", "string-length(/)" => "value", "count(id(//@xml:id))" => "value",
			"count(//*[lang('en')])" => "value", "namespace-uri(/*)" => "value", "(//text())[last()]" => "texts",
			"//text()[normalize-space()][2]" => "texts", "count(//text()[normalize-space()]/ancestor::*)" => "value",
			"string(/*/text()[normalize-space()][1])" => "value", "name(//text())" => "value" ) as $tq => $kind )
			$qs[] = array($tq, $tq, true, $kind);
		foreach ( array_slice($ns, 0, 8) as $n ) {
			foreach ( array(
				array("//@N@/text()", "texts"), array("//@N@/text()[1]", "texts"), array("//@N@/text()[last()]", "texts"),
				array("(//@N@/text())[2]", "texts"), array("//@N@/text()[normalize-space()]", "texts"),
				array("count(//@N@/text())", "value"), array("string(//@N@)", "value"), array("normalize-space(//@N@)", "value"),
				array("string-length(//@N@)", "value"), array("count(//@N@[normalize-space()])", "value"),
				array("count(//text()[parent::@N@])", "value"), array("count(//@N@/text()/..)", "value"), array("sum(//@N@)", "value"),
				array("count(//@N@[. > 5])", "value"), array("count(//@N@[string-length() > 3])", "value"),
				array("count(//@N@[number() = number()])", "value"), array("concat(//@N@, '|', //@N@/text())", "value"),
				array("//@N@[text()]"), array("//@N@[not(text())]"), array("//@N@/text()/ancestor::*[1]"),
				array("//@N@[string-length(normalize-space()) = 0]"), array("//*[@N@ = 'x' or @N@ > 0]"),
			) as $f ) $t4($f[0], $f[1] ?? null)($n);
			foreach ( array_keys($svals[$n] ?? array()) as $sv ) {
				$mid = mb_substr($sv, intdiv(mb_strlen($sv), 3), 3);
				if ( lit($mid) === null ) continue;
				foreach ( array(
					array("//@N@[. = " . lit($sv) . "]"), array("//@N@[contains(., " . lit($mid) . ")]"), array("//*[@N@ = " . lit($sv) . "]"),
					array("//@N@[normalize-space(.) = normalize-space(" . lit($sv) . ")]"), array("//*[. = " . lit($sv) . "]"),
					array("count(//text()[contains(., " . lit($mid) . ")])", "value"), array("//text()[contains(., " . lit($mid) . ")]", "texts"),
					array("//text()[contains(., " . lit($mid) . ")]/..") ,
				) as $f ) $t4($f[0], $f[1] ?? null)($n);
			};
		};
		# stage 5 (2026-12-04): comments, PIs, namespace nodes, node() with text and comments, every axis from and to
		# them, mixed node-sets. Only [n] forms on the following and preceding axes (from many nodes they are long)
		foreach ( array("//comment()", "//processing-instruction()", "/node()", "count(//node())", "//node()[1]",
			"count(/descendant::node())", "//comment()/following::node()[1]", "//comment()/preceding::node()[1]", "//comment()/..",
			"count(//*/namespace::*)", "//*[namespace::*[name() != 'xml']]", "name(//processing-instruction())", "string(//comment())",
			"count(//text()/following-sibling::node())", "count(//text()/preceding-sibling::text())", "//text()[2]/preceding-sibling::node()[1]",
			"(//comment() | //processing-instruction())[last()]", "count(//@*/..)", "(//@*)[1]/following::node()[1]",
			"//processing-instruction()[1]/following-sibling::node()", "count(/*/namespace::*)", "/*/namespace::*[name() = 'xml']",
			"//*[@*][1]/@*[1]/preceding::node()[1]", "count(//comment()/ancestor::*)", "//comment()[contains(., 'e')]",
			"//*[namespace::*[. = 'http://example.org/ex']][1]", "local-name(//*[namespace::*[name() = '']][1]/namespace::*[name() = ''])",
			"string(/*/namespace::*[1])", "count(//node()[not(self::*)][not(self::text())])" ) as $tq )
			$qs[] = array($tq, $tq, true, "mixed");
		foreach ( array_slice($ns, 0, 8) as $n ) {
			foreach ( array("//@N@/node()", "//@N@/node()[1]", "//@N@/node()[last()]", "//@N@/following-sibling::node()[1]",
				"//@N@/preceding-sibling::node()[1]", "//@N@/following::node()[1]", "//@N@/preceding::node()[2]", "//@N@/following::text()[1]",
				"//@N@/@*[1]/..", "//@N@/@*[. != '']", "count(//@N@/namespace::*)", "//@N@[comment()]", "//@N@[node()[2][self::text()]]",
				"//@N@/text()/following-sibling::*[1]", "//@N@/text()[1]/preceding-sibling::node()", "//@N@/node()[self::text()][2]",
				"//@N@/descendant-or-self::node()[last()]", "//@N@/child::node()[not(self::*)]", "//@N@ | //@N@/text()", "//@N@/@* | //@N@",
				"//@N@/@*/following-sibling::node()", "//@N@/@*[1]/following::node()[1]", "count(//@N@/@*/ancestor::node())",
				"//@N@[preceding-sibling::node()[1][self::text()]]", "//@N@/following-sibling::text()[1]" ) as $f )
				$t4($f, "mixed")($n);
		};
		foreach ( array_keys($pairs) as $pc ) {
			list($p, $c) = explode("/", $pc);
			$c0 = $c;
			$qs[] = "//$p/$c";
			$qs[] = "//$p//$c";
			$as = array_keys($atts[$c0] ?? array());
			if ( count($as) >= 2 ) $qs[] = "//$p/{$c}[@{$as[0]} and @{$as[1]}]";
			$qs[] = "//$p/*/$c";
		};
		$qs = array_values(array_unique($qs, SORT_REGULAR));
		mt_srand(crc32($file));
		shuffle($qs);
		$qs = array_slice($qs, 0, $nq);

		$s = file_get_contents($file);
		if ( $oracle == "saxon" ) {
			$items = array(); $oqs = array();
			foreach ( $qs as $q ) {
				$final = is_array($q) && !empty($q[2]);
				list($xq, $dq) = is_array($q) ? $q : array($q, $q);
				$lq = null;
				if ( $lookup ) { if ( is_array($q) ) continue; $lq = to_lookup($xq); if ( $lq === null ) continue; };
				$items[] = array($xq, $lq);
				$oq = $strict || $final ? $dq : to_xpath($dq);
				# Saxon's sum() casts strings to doubles (an error for "abc"); XPath 1.0 takes number() of each (NaN)
				$oqs[] = preg_replace('/\bsum\(((?:[^()]|\((?:[^()]|\([^()]*\))*\))*)\)/', 'sum(($1) ! number(.))', $oq);
			};
			$nspairs = array();
			foreach ( $pfx as $uri => $p ) $nspairs[] = "$p=$uri";
			$ans = saxon_answers($file, $oqs, $nspairs);
			foreach ( $items as $i => $it ) {
				list($xq, $lq) = $it;
				$tot['queries']++;
				$t = hrtime(true);
				run_lines(escapeshellarg($bin) . " query --numbers$nsargs" . ( $lq !== null ? " --lang=lookup " . escapeshellarg($lq) : " " . escapeshellarg($xq) ) . " " . escapeshellarg($file) . " 2>&1", $out, $rc);
				$tot['ms_x'] += ( hrtime(true) - $t ) / 1e6;
				if ( $rc != 0 ) bad(basename($file) . " $xq: xmlindexer failed: " . implode(" ", array_slice($out, 0, 2)));
				else if ( !isset($ans[$i]) ) bad(basename($file) . " $xq: no answer from Saxon");
				else saxon_check($file, $xq, $out, $ans[$i]);
				$out = array();
			};
			continue;
		};
		foreach ( $qs as $q ) {
			$dq = $q;
			$final = is_array($q) && !empty($q[2]);
			$kind = is_array($q) ? ( $q[3] ?? "elements" ) : "elements";
			if ( is_array($q) ) { if ( $lookup ) continue; list($q, $dq) = $q; };
			$lq = $lookup ? to_lookup($q) : null;
			if ( $lookup && $lq === null ) continue;
			$tot['queries']++;
			$t = hrtime(true);
			if ( $kind == "mixed" ) { $tot['queries']--; continue; };   # stage 5: compared with Saxon only
			if ( $kind != "elements" ) { value_check($bin, $nsargs, $file, $q, $dq, $kind, $xp, $strict || $final); continue; };
			exec(escapeshellarg($bin) . " query --offsets$nsargs" . ( $lookup ? " --lang=lookup " . escapeshellarg($lq) : " " . escapeshellarg($q) ) . " " . escapeshellarg($file) . " 2>&1", $out, $rc);
			$tot['ms_x'] += ( hrtime(true) - $t ) / 1e6;
			if ( $rc != 0 ) { bad(basename($file) . " $q: xmlindexer failed: " . implode(" ", array_slice($out, 0, 2))); $out = array(); continue; };
			$t = hrtime(true);
			$nodes = $xp->query($strict || $final ? $dq : to_xpath($dq));
			$tot['ms_dom'] += ( hrtime(true) - $t ) / 1e6;
			if ( $nodes === false ) { bad(basename($file) . " $q: DOM refused " . ( $strict || $final ? $dq : to_xpath($dq) )); $out = array(); continue; };
			if ( count($out) != $nodes->length ) { bad(basename($file) . " $q: xmlindexer " . count($out) . ", DOM " . $nodes->length); $out = array(); continue; };
			$tot['hits'] += count($out);
			foreach ( $out as $i => $line ) {
				if ( $i >= 300 ) break;
				list($a, $b) = explode("\t", $line);
				$d = new DOMDocument();
				$frag = substr($s, (int)$a, (int)$b - (int)$a);
				# prefixes declared outside the fragment: drop them for this comparison (local names are compared)
				if ( !@$d->loadXML(preg_replace('#(</?)[A-Za-z_][\w.\-]*:#', '$1', $frag)) ) { bad(basename($file) . " $q #$i: range does not parse"); break; };
				if ( shape($d->documentElement) !== shape($nodes->item($i)) ) { bad(basename($file) . " $q #$i: another element"); break; };
			};
			$out = array();
		};
	};
	exec("rm -rf " . escapeshellarg($home));
	printf("\n%d files, %d queries, %d hits compared with %s%s; %d differences\n", $tot['files'], $tot['queries'], $tot['hits'], $oracle == "saxon" ? "Saxon-HE (XPath 1.0 compatibility mode)" : "libxml XPath", $strict ? " (namespace-aware)" : ( $lookup ? " (asked in the lookup language)" : "" ), $tot['bad']);
	printf("xmlindexer %.0f ms in total (a process per query, index built on first use), %s %.0f ms\n", $tot['ms_x'], $oracle == "saxon" ? "Saxon (a JVM per file, start and loading included)" : "DOMXPath (document already loaded)", $tot['ms_dom']);
	exit($tot['bad'] ? 1 : 0);
?>
