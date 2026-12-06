<?php
	// php scripts/check-against-dom.php [--bin=PATH] [--max=N] FILE.xml|DIR …
	//
	// Checks xmlindexer and the PHP reader against a full parse (DOM), for every file given (DIR: its *.xml files,
	// the N largest, default 20):
	//   - files the indexer refuses are exactly the files the DOM parser refuses;
	//   - element counts and attribute counts equal the DOM's;
	//   - every listed element: its byte range parses to the same element as the DOM node (local names, attributes,
	//     text, children), its start-tag range is a start tag, and every ancestor range is a start tag;
	//   - byId finds the element the DOM finds;
	//   - cuts between consecutive milestones (pb, lb, cb, milestone), and from the last one to the end of its
	//     container, are well-formed, also with @part marking.
	// Prints only problems, then a summary. Exit code 1 when there are problems.
	ini_set("memory_limit", "-1");
	require(__DIR__ . "/../php/XmlIndex.php");

	$bin = ( getenv("XMLINDEXER_BIN") ?: __DIR__ . "/../build/xmlindexer" );
	$max = 20; $targets = array(); $per = 300; $package = "tei";
	foreach ( array_slice($argv, 1) as $a ) {
		if ( preg_match('/^--bin=(.+)$/', $a, $m) ) $bin = $m[1];
		else if ( preg_match('/^--max=(\d+)$/', $a, $m) ) $max = (int)$m[1];
		else if ( preg_match('/^--per=(\d+)$/', $a, $m) ) $per = (int)$m[1];
		else if ( preg_match('/^--package=(.+)$/', $a, $m) ) $package = $m[1];
		else $targets[] = $a;
	};
	if ( !$targets ) { fwrite(STDERR, "usage: php scripts/check-against-dom.php [--bin=PATH] [--max=N] FILE.xml|DIR …\n"); exit(2); };
	$files = array();
	foreach ( $targets as $t ) {
		if ( !is_dir($t) ) { $files[] = $t; continue; };
		$found = array();
		$it = new RecursiveIteratorIterator(new RecursiveDirectoryIterator($t, FilesystemIterator::SKIP_DOTS));
		foreach ( $it as $f ) if ( substr($f, -4) == ".xml" && $f->isFile() ) $found[(string)$f] = $f->getSize();
		arsort($found);
		$files = array_merge($files, array_slice(array_keys($found), 0, $max));
	};

	$tmp = sys_get_temp_dir() . "/xmlindexer-check-" . getmypid();
	@mkdir($tmp);
	$tot = array("files" => 0, "refused" => 0, "elements" => 0, "ids" => 0, "cuts" => 0, "bad" => 0, "mb" => 0, "ms_index" => 0, "ms_dom" => 0);
	function bad ( $file, $what ) { global $tot; $tot['bad']++; if ( $tot['bad'] <= 50 ) print "BAD " . basename($file) . ": $what\n"; };

	# An element reduced to what must be equal: local names, attributes without namespace declarations, text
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
	# Parse a fragment cut from the file. Prefixes declared outside the fragment are declared on a wrapper, with the
	# URIs the document uses, so the fragment parses as it would in place.
	function parse_frag ( $x, $nsdecl ) {
		$d = new DOMDocument();
		if ( !@$d->loadXML("<xmlindexer-check$nsdecl>$x</xmlindexer-check>", LIBXML_PARSEHUGE | LIBXML_NONET) ) return null;
		return $d;
	};
	function first_element ( $d ) {
		foreach ( $d->documentElement->childNodes as $c ) if ( $c->nodeType == XML_ELEMENT_NODE ) return $c;
		return null;
	};

	foreach ( $files as $file ) {
		$index = "$tmp/" . md5($file) . ".xmlidx";
		$t = hrtime(true);
		$built = XmlIndex::build($file, $index, array("bin" => $bin, "package" => $package), $err);
		$ms_index = (hrtime(true) - $t) / 1e6;
		$t = hrtime(true);
		$dom = new DOMDocument();
		$ok = @$dom->load($file, LIBXML_PARSEHUGE | LIBXML_NONET);
		$ms_dom = (hrtime(true) - $t) / 1e6;
		if ( !$built || !$ok ) {
			if ( $built != $ok ) bad($file, "indexer " . ( $built ? "accepted" : "refused" ) . ", DOM " . ( $ok ? "parsed" : "refused" ) . ( $err ? ": $err" : "" ));
			else $tot['refused']++;
			continue;
		};
		$ix = XmlIndex::open($file, $index);
		if ( !$ix ) { bad($file, "index not usable after build"); continue; };
		$tot['files']++; $tot['ms_index'] += $ms_index; $tot['ms_dom'] += $ms_dom; $tot['mb'] += filesize($file) / 1e6;

		# the namespace declarations in the document, to parse fragments in context
		$nsdecl = "";
		$xp = new DOMXPath($dom);
		$seen = array();
		foreach ( $xp->query("//namespace::*") as $ns ) {
			if ( $ns->localName == "xml" || isset($seen[$ns->nodeName]) ) continue;
			$seen[$ns->nodeName] = 1;
			$nsdecl .= " " . $ns->nodeName . "=\"" . htmlspecialchars($ns->nodeValue, ENT_QUOTES | ENT_XML1) . "\"";
		};

		# counts and attribute counts
		$counts = array(); $byname = array(); $ids = array(); $attc = array();
		foreach ( $dom->getElementsByTagName("*") as $el ) {
			$ln = $el->localName;
			$counts[$ln] = ( $counts[$ln] ?? 0 ) + 1;
			$byname[$ln][] = $el;
			foreach ( $el->attributes as $a ) $attc[$ln][$a->nodeName] = ( $attc[$ln][$a->nodeName] ?? 0 ) + 1;
			$id = $el->hasAttribute("id") ? $el->getAttribute("id") : ( $el->hasAttributeNS("http://www.w3.org/XML/1998/namespace", "id") ? $el->getAttributeNS("http://www.w3.org/XML/1998/namespace", "id") : null );
			if ( $id !== null && !isset($ids[$id]) ) $ids[$id] = $el;
		};
		ksort($counts);
		$ic = array();   # stored names are {uri}local for namespaced elements: compare per local name
		foreach ( $ix->names() as $n => $c ) $ic[XmlIndex::local($n)] = ( $ic[XmlIndex::local($n)] ?? 0 ) + $c;
		ksort($ic);
		if ( $ic !== $counts ) bad($file, "element counts differ");
		foreach ( $attc as $ln => $as ) foreach ( $as as $an => $c ) if ( $ix->count($ln, $an) != $c ) bad($file, "attribute count $ln@$an: index " . $ix->count($ln, $an) . ", DOM $c");

		# elements against their DOM nodes (both in document order): per name the first, last and a spread of PER
		foreach ( array_keys($counts) as $ln ) {
			$nums = $ix->numbers($ln);
			$nodes = $byname[$ln] ?? array();
			if ( count($nodes) != count($nums) ) { bad($file, "$ln: " . count($nums) . " elements, DOM " . count($nodes)); continue; };
			$step = max(1, intdiv(count($nums), $per));
			foreach ( $nums as $i => $num ) {
				if ( $i % $step && $i != count($nums) - 1 ) continue;
				$r = $ix->record($num);
				$tot['elements']++;
				$stag = $ix->bytes($r['start'], $r['stag']);
				if ( $stag[0] != "<" || substr($stag, -1) != ">" || $stag[1] == "/" ) { bad($file, "$ln #$i: start tag range is " . json_encode(substr($stag, 0, 60))); continue; };
				$fd = parse_frag($ix->xml($r), $nsdecl);
				if ( !$fd ) { bad($file, "$ln #$i: range does not parse: " . json_encode(substr($ix->xml($r), 0, 80))); continue; };
				if ( shape(first_element($fd)) !== shape($nodes[$i]) ) bad($file, "$ln #$i: range is another element: " . json_encode(substr($ix->xml($r), 0, 80)));
				foreach ( $r['anc'] as $a ) {
					$at = $ix->bytes($a[0], $a[1]);
					if ( $at[0] != "<" || substr($at, -1) != ">" || $at[1] == "/" ) bad($file, "$ln #$i: ancestor is not a start tag: " . json_encode(substr($at, 0, 60)));
				};
			};
		};

		# byId: a sample of ids
		$sample = array_slice(array_keys($ids), 0, 50);
		foreach ( array_slice(array_keys($ids), -50) as $id ) $sample[] = $id;
		foreach ( array_unique($sample) as $id ) {
			$r = $ix->byId((string)$id);
			if ( $r === false ) continue;   # not decidable from the index (its element is not listed)
			$tot['ids']++;
			if ( $r === null ) { bad($file, "byId($id): not found"); continue; };
			$fd = parse_frag($ix->xml($r), $nsdecl);
			if ( !$fd || shape(first_element($fd)) !== shape($ids[$id]) ) bad($file, "byId($id): another element");
		};

		# cuts between consecutive milestones, and from the last one to the end of its container
		foreach ( array("pb", "lb", "cb", "milestone") as $ms ) {
			$nums = $ix->numbers($ms);
			if ( !$nums ) continue;
			$recs = array_map(array($ix, "record"), array_slice($nums, 0, 301));
			$n = min(count($recs), 300);
			for ( $i = 0; $i < $n; $i++ ) {
				$next = $i + 1 < count($recs) ? $recs[$i + 1] : ( count($nums) > count($recs) ? null : null );
				if ( $i + 1 >= count($recs) && count($nums) > count($recs) ) break;   # only cut to the end from the real last one
				foreach ( array(array(), array("part" => "part", "wrap" => "fragment")) as $opts ) {
					$cut = $ix->cut($recs[$i], $next, $opts);
					if ( $cut === false ) continue;
					$tot['cuts']++;
					if ( !parse_frag($cut, $nsdecl) ) bad($file, "cut $ms #$i" . ( $opts ? " (part, wrap)" : "" ) . " is not well-formed: " . json_encode(substr($cut, 0, 120)));
				};
			};
		};
		unset($ix, $dom, $xp);
	};
	exec("rm -rf " . escapeshellarg($tmp));
	printf("\n%d files (%.1f MB), %d elements, %d ids, %d cuts checked; %d refused by both parsers; %d problems\n",
		$tot['files'], $tot['mb'], $tot['elements'], $tot['ids'], $tot['cuts'], $tot['refused'], $tot['bad']);
	printf("xmlindexer %.0f ms in total (process start included), DOM load %.0f ms\n", $tot['ms_index'], $tot['ms_dom']);
	exit($tot['bad'] ? 1 : 0);
?>
