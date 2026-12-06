<?php
	// XmlIndex — PHP reader for xmlindexer indexes (format xmlindexer/3, see wiki/Index-Format.md)
	//
	//   $ix = XmlIndex::get("doc.xml", "doc.xmlidx", array("bin" => "/usr/local/bin/xmlindexer", "package" => "teitok"));
	//   $ix->count("pb");  $ix->count("lb", "bbox");          # element and attribute counts (always available)
	//   $rec = $ix->byId("s2");                                # a record, null, or false (ids not indexed)
	//   $ix->xml($rec);                                        # its bytes, exactly as in the file
	//   $ix->attributes($rec);                                 # its attributes, read from its start tag
	//   $pbs = $ix->records("pb");
	//   $ix->cut($pbs[4], $pbs[5], array("within" => "text", "part" => "part", "wrap" => "fragment"));
	//   $ix->query("//div[@type='letter']//p");                # XPath in the xmlindexer program (queryNumbers(): numbers)
	//   $ix->enclosing($tok, "s");                             # the sentence of a token (a record)
	//   $ix->range($w3, $w9, "tok");  $ix->context($tok, "tok", 5);   # a token span; 5 tokens before and after
	//   $ix->exists("//text[@xml:space='remove']");             # whether it selects anything (true, false, null)
	//
	// The program runs without a shell (proc_open with an argument list), for at most $ix->timeout seconds
	// (index builds: the option timeout, default 600). When it cannot run (proc_open disabled, not found, too slow),
	// query() and exists() report it and build() fails, so a caller can fall back to its own parse.
	//
	// PHP cannot mmap, so each call seeks and reads only the bytes it needs (the page cache does the rest); only small
	// tables (names, attribute counts) are read whole. Reading only; no regular expressions on markup. The index is
	// used only while the file's size and mtime are those recorded in it.

	if ( !class_exists("XmlIndex") ) {

	class XmlIndex {
		const MAGIC = "XMLIDX03";
		const HEADER = 64;
		const TOC_ENTRY = 64;
		const BLOCK = 128;

		public $file, $index, $bin, $elements, $definition = "", $indexes = array();
		public $timeout = 10;   # seconds a query may take
		private $ih, $xh = null, $toc = array();
		private $names = null, $nameid = null, $byid = null, $atts = null, $bystart = array();

		# The index for FILE, built (or rebuilt) when missing or stale; null when the file does not parse.
		# Options: bin (the xmlindexer program, default "xmlindexer"), package, def (a definition file), index (array
		# of definition lines); for build() also background (start the build and return) and
		# delay (with background: wait so many seconds first)
		static function get ( $file, $index, $opts = array() ) {
			$ix = self::open($file, $index);
			if ( !$ix ) {
				if ( !self::build($file, $index, $opts) ) return null;
				$ix = self::open($file, $index, true);   # just built: current by construction
			};
			if ( $ix ) $ix->bin = $opts['bin'] ?? "xmlindexer";
			return $ix;
		}

		# The index for FILE if it exists, is this format and is current; else null
		static function open ( $file, $index, $justbuilt = false ) {
			if ( !is_file($index) ) return null;
			$ih = fopen($index, "rb");
			$head = fread($ih, self::HEADER);
			if ( strlen($head) < self::HEADER || substr($head, 0, 8) !== self::MAGIC ) { fclose($ih); return null; };
			$h = unpack("Vversion/Vnsec/Psize/Pmtime/Pelements/Vdeflen/Vixlen", $head, 8);
			clearstatcache(true, $file);
			if ( $h['version'] != 3 || !is_file($file) || filesize($file) != $h['size'] || filemtime($file) != $h['mtime'] ) { fclose($ih); return null; };
			# mtimes have one-second resolution: an index written in the same second as the file's last change may have missed
			# a same-size change later in that second; not trusted (the next build, a second later, is)
			clearstatcache(true, $index);
			if ( !$justbuilt && filemtime($index) <= $h['mtime'] ) { fclose($ih); return null; };
			$ix = new XmlIndex();
			$ix->file = $file; $ix->index = $index; $ix->ih = $ih; $ix->elements = $h['elements'];
			$ix->definition = $h['deflen'] ? fread($ih, $h['deflen']) : "";
			$ixs = $h['ixlen'] ? fread($ih, $h['ixlen']) : "";
			foreach ( explode("\n", trim($ixs)) as $i => $line ) {
				if ( $line === "" ) continue;
				list($kind, $target) = explode(" ", $line, 2);
				$at = strpos($target, "@");
				$ix->indexes[] = array("kind" => $kind, "elm" => substr($target, 0, $at), "att" => substr($target, $at + 1), "pre" => "ix$i");
			};
			$pos = intdiv(self::HEADER + $h['deflen'] + $h['ixlen'] + 7, 8) * 8;
			fseek($ih, $pos);
			$toc = fread($ih, $h['nsec'] * self::TOC_ENTRY);
			for ( $i = 0; $i < $h['nsec']; $i++ ) {
				$e = substr($toc, $i * self::TOC_ENTRY, self::TOC_ENTRY);
				$f = unpack("Vwidth/Vres/Poffset/Pcount", $e, 32);
				$ix->toc[rtrim(substr($e, 0, 32), "\0")] = array($f['offset'], $f['width'], $f['count']);
			};
			return $ix;
		}

		# Run xmlindexer index; false (and the error in $err) when it fails
		static function build ( $file, $index, $opts = array(), &$err = null ) {
			$args = array("index");
			if ( !empty($opts['package']) ) $args[] = "--package=" . $opts['package'];
			if ( !empty($opts['def']) ) $args[] = "--def=" . $opts['def'];
			foreach ( $opts['index'] ?? array() as $line ) $args[] = "--index=" . $line;
			$args[] = "--out=" . $index;
			$args[] = $file;
			$bin = $opts['bin'] ?? "xmlindexer";
			$dir = dirname($index);
			if ( !is_dir($dir) && !@mkdir($dir, 0775, true) ) { $err = "cannot create $dir"; return false; };
			# background: started and left to run (true = started); the index is there when it is done
			# delay: seconds to wait first (a build in the second the file last changed would not be trusted later).
			# Detaching needs a shell: every argument is quoted for it.
			if ( !empty($opts['background']) ) {
				$cmd = implode(" ", array_map("escapeshellarg", array_merge(array($bin), $args)));
				if ( !empty($opts['delay']) ) $cmd = "sleep " . (int)$opts['delay'] . "; $cmd";
				$rc = self::run("/bin/sh", array("-c", "nohup /bin/sh -c " . escapeshellarg($cmd) . " > /dev/null 2>&1 &"), $out, $err, 10);
				return $rc == 0;
			};
			$rc = self::run($bin, $args, $out, $err, $opts['timeout'] ?? 600);
			if ( $rc != 0 && $err === "" ) $err = implode("\n", $out);
			return $rc == 0;
		}

		# Run BIN with ARGS, without a shell, for at most TIMEOUT seconds: its exit code, with standard output as lines in
		# OUT and standard error in ERR; -1 when it could not run or was stopped at the timeout (ERR says which)
		static function run ( $bin, $args, &$out, &$err, $timeout = 10 ) {
			$out = array(); $err = "";
			if ( !function_exists("proc_open") ) { $err = "proc_open is disabled on this server"; return -1; };
			if ( PHP_VERSION_ID < 70400 ) { $err = "PHP 7.4 or later is needed to run xmlindexer"; return -1; };
			$p = @proc_open(array_merge(array($bin), $args), array(0 => array("file", "/dev/null", "r"), 1 => array("pipe", "w"), 2 => array("pipe", "w")), $pipes);
			if ( !is_resource($p) ) { $err = "cannot run $bin"; return -1; };
			stream_set_blocking($pipes[1], false);
			stream_set_blocking($pipes[2], false);
			$stdout = ""; $deadline = microtime(true) + $timeout; $open = array(1 => $pipes[1], 2 => $pipes[2]);
			while ( $open ) {
				$left = $deadline - microtime(true);
				if ( $left <= 0 ) {
					foreach ( $pipes as $pp ) fclose($pp);
					proc_terminate($p, 9);
					proc_close($p);
					$err = "$bin took longer than {$timeout} s and was stopped";
					return -1;
				};
				$r = array_values($open); $w = null; $x = null;
				if ( @stream_select($r, $w, $x, (int)$left, (int)( fmod($left, 1) * 1e6 )) === false ) break;
				foreach ( $r as $s ) {
					$chunk = fread($s, 65536);
					if ( $s === $pipes[1] ) $stdout .= $chunk; else $err .= $chunk;
					if ( feof($s) ) unset($open[$s === $pipes[1] ? 1 : 2]);
				};
			};
			fclose($pipes[1]); fclose($pipes[2]);
			$rc = proc_close($p);
			$out = $stdout === "" ? array() : explode("\n", rtrim($stdout, "\n"));
			$err = trim($err);
			if ( $rc == 127 && $err === "" ) $err = "$bin not found";
			return $rc;
		}

		function __destruct () { if ( $this->ih ) fclose($this->ih); if ( $this->xh ) fclose($this->xh); }

		// ---- columns, strings, lists ----------------------------------------------------------------------------

		private static $codes = array(1 => "C", 2 => "v", 4 => "V", 8 => "P");

		private function col ( $sec, $i, $n = 1 ) {
			list($off, $w) = $this->toc[$sec];
			if ( $n <= 0 ) return array();
			fseek($this->ih, $off + $i * $w);
			return array_values(unpack(self::$codes[$w] . $n, fread($this->ih, $n * $w)));
		}
		private function val ( $sec, $i ) { return $this->col($sec, $i, 1)[0]; }
		private function size ( $sec ) { return $this->toc[$sec][2]; }

		private function str ( $pre, $i ) {
			list($a, $b) = $this->col("$pre.off", $i, 2);
			if ( $b == $a ) return "";
			fseek($this->ih, $this->toc["$pre.str"][0] + $a);
			return fread($this->ih, $b - $a);
		}
		private function strfind ( $pre, $s ) {
			$n = $this->size("$pre.off") - 1;
			$lo = 0; $hi = $n;
			while ( $lo < $hi ) { $mid = intdiv($lo + $hi, 2); if ( strcmp($this->str($pre, $mid), $s) < 0 ) $lo = $mid + 1; else $hi = $mid; };
			return ( $lo < $n && $this->str($pre, $lo) === $s ) ? $lo : -1;
		}

		private static function leb ( $s, &$p ) {
			$v = 0; $shift = 0;
			do { $b = ord($s[$p++]); $v |= ( $b & 0x7f ) << $shift; $shift += 7; } while ( $b & 0x80 );
			return $v;
		}

		# The bytes of list G of PRE
		private function listbytes ( $pre, $g ) {
			$start = $this->val("$pre.ref", $g);
			$end = $g + 1 < $this->size("$pre.ref") ? $this->val("$pre.ref", $g + 1) : $this->toc["$pre.lst"][2];
			fseek($this->ih, $this->toc["$pre.lst"][0] + $start);
			return fread($this->ih, $end - $start);
		}
		# The length of list G of PRE, without decoding it
		private function listcount ( $pre, $g ) {
			fseek($this->ih, $this->toc["$pre.lst"][0] + $this->val("$pre.ref", $g));
			$s = fread($this->ih, 10); $p = 0;
			return self::leb($s, $p);
		}
		# The members of list G of PRE (ascending), all or those in [LO, HI]
		private function members ( $pre, $g, $lo = 0, $hi = PHP_INT_MAX ) {
			$s = $this->listbytes($pre, $g);
			$p = 0;
			$n = self::leb($s, $p);
			$i = 0;
			if ( $n > self::BLOCK ) {
				$nb = intdiv($n + self::BLOCK - 1, self::BLOCK);
				$skip = $p; $data = $p + $nb * 16;
				# the last block whose first value is <= LO
				$b = 0; $l = 0; $h = $nb;
				while ( $h - $l > 1 ) { $m = intdiv($l + $h, 2); if ( unpack("P", $s, $skip + $m * 16)[1] <= $lo ) $l = $m; else $h = $m; };
				$b = $l;
				$p = $data + unpack("P", $s, $skip + $b * 16 + 8)[1];
				$i = $b * self::BLOCK;
			};
			$res = array(); $prev = 0;
			for ( ; $i < $n; $i++ ) {
				$d = self::leb($s, $p);
				$v = ( $i % self::BLOCK == 0 ) ? $d : $prev + $d;
				$prev = $v;
				if ( $v > $hi ) break;
				if ( $v >= $lo ) $res[] = $v;
			};
			return $res;
		}

		// ---- small tables ---------------------------------------------------------------------------------------

		# Element names and their counts
		function names () {
			if ( $this->names === null ) {
				$this->names = array(); $this->nameid = array(); $this->byid = array();
				$n = $this->size("name.off") - 1;
				for ( $g = 0; $g < $n; $g++ ) {
					$nm = $this->str("name", $g);
					$this->names[$nm] = $this->listcount("name", $g);
					$this->nameid[$nm] = $g; $this->byid[$g] = $nm;
				};
			};
			return $this->names;
		}
		# The name ids NAME stands for: the stored name itself ({uri}local or local), else every name with that local
		# part (namespaces ignored, as by default in queries); NAME may be a list of names
		private function nameids ( $name ) {
			$this->names();
			if ( is_array($name) ) {
				$res = array();
				foreach ( $name as $n ) $res = array_merge($res, $this->nameids($n));
				return array_values(array_unique($res));
			};
			if ( isset($this->nameid[$name]) ) return array($this->nameid[$name]);
			if ( strpos($name, "{") === 0 ) return array();
			$res = array();
			foreach ( $this->nameid as $n => $g ) if ( self::local($n) === $name ) $res[] = $g;
			return $res;
		}
		# The local part of a stored element name
		static function local ( $n ) { $c = strrpos($n, "}"); return $c === false ? $n : substr($n, $c + 1); }

		# Per element name, its attributes and how many of its elements carry each
		function atts ( $name = null ) {
			if ( $this->atts === null ) {
				$this->names();
				$this->atts = array();
				$an = array();
				for ( $a = 0; $a < $this->size("att.off") - 1; $a++ ) $an[$a] = $this->str("att", $a);
				$n = $this->size("att.name");
				$nm = $this->col("att.name", 0, $n); $at = $this->col("att.att", 0, $n); $ct = $this->col("att.count", 0, $n);
				for ( $i = 0; $i < $n; $i++ ) $this->atts[$this->byid[$nm[$i]]][$an[$at[$i]]] = $ct[$i];
			};
			return $name === null ? $this->atts : ( $this->atts[$name] ?? array() );
		}

		# How many elements NAME [carry attribute ATT]
		function count ( $name, $att = null ) {
			$n = 0;
			foreach ( $this->nameids($name) as $g ) {
				$nm = $this->byid[$g];
				$n += $att === null ? $this->names[$nm] : ( $this->atts($nm)[$att] ?? 0 );
			};
			return $n;
		}

		# The declared index of KIND (value, presence, token) for element NAME and attribute ATT, or null
		function index_for ( $kind, $name, $att ) {
			$any = null;
			foreach ( $this->indexes as $x ) {
				if ( $x['kind'] != $kind || $x['att'] !== $att ) continue;
				if ( $x['elm'] === $name ) return $x;
				if ( $x['elm'] === "*" ) $any = $x;
			};
			return $any;
		}

		// ---- elements -------------------------------------------------------------------------------------------

		# The record of element E: e, name, start, stag (end of the start tag), end, anc (the open ancestors,
		# outermost first, as [start, end of start tag])
		function record ( $e ) {
			$this->names();
			$start = $this->val("elm.start", $e);
			$rec = array("e" => $e, "name" => $this->byid[$this->val("elm.name", $e)], "start" => $start,
				"stag" => $start + $this->val("elm.stag", $e), "end" => $start + $this->val("elm.len", $e), "anc" => array());
			for ( $p = $e, $d = $this->val("elm.dist", $e); $d; $d = $this->val("elm.dist", $p) ) {
				$p -= $d;
				$s = $this->val("elm.start", $p);
				array_unshift($rec['anc'], array($s, $s + $this->val("elm.stag", $p)));
			};
			return $rec;
		}

		# The element numbers of NAME (a name or a list of names) in document order (cheap: one list decoded per name);
		# [LO, HI] limits them
		function numbers ( $name, $lo = 0, $hi = PHP_INT_MAX ) {
			$ids = $this->nameids($name);
			$res = array();
			foreach ( $ids as $g ) $res = array_merge($res, $this->members("name", $g, $lo, $hi));
			if ( count($ids) > 1 ) sort($res);
			return $res;
		}

		# The records of NAME in document order (a record per element: for large names, use numbers() and record())
		function records ( $name ) { return array_map(array($this, "record"), $this->numbers($name)); }

		# The elements of NAME inside record REC (its descendants), as element numbers
		function inside ( $rec, $name ) { return $this->numbers($name, $rec['e'] + 1, $rec['e'] + $this->val("elm.size", $rec['e'])); }

		# The attributes of record REC, read from its start tag (values decoded, namespace declarations left out)
		function attributes ( $rec ) {
			$t = $this->starttag($rec['start'], $rec['stag']);
			$res = array();
			foreach ( $t['atts'] as $k => $v ) if ( $k !== "xmlns" && strncmp($k, "xmlns:", 6) != 0 ) $res[$k] = $v;
			return $res;
		}

		# The elements whose attribute ATT is VAL according to a value index on any element (*@ATT), or false
		private function by_value ( $att, $val, $name = "*" ) {
			$x = $this->index_for("value", $name, $att);
			if ( !$x ) return false;
			$v = $this->strfind($x['pre'], (string)$val);
			return $v < 0 ? array() : $this->members($x['pre'], $v);
		}

		# The element numbers of NAME whose attribute ATT is VAL, through a value index; false when no index covers it
		function withValue ( $name, $att, $val ) {
			$els = $this->by_value($att, $val, self::local($name));
			if ( $els === false ) return false;
			$ids = array_flip($this->nameids($name));
			$res = array();
			foreach ( $els as $e ) if ( isset($ids[$this->val("elm.name", $e)]) ) $res[] = $e;
			return $res;
		}

		# The first NAME whose attribute ATT is VAL: a record or null. Uses a value index when there is one, else
		# reads the start tags of NAME's elements.
		function find ( $name, $att, $val ) {
			$els = $this->withValue($name, $att, $val);
			if ( $els !== false ) return $els ? $this->record($els[0]) : null;
			if ( !$this->count($name, $att) ) return null;
			foreach ( $this->numbers($name) as $e ) {
				$r = $this->record($e);
				if ( ( $this->attributes($r)[$att] ?? null ) === (string)$val ) return $r;
			};
			return null;
		}

		# The first element (in document order) with @id or @xml:id ID: a record, or null; false when ids are not indexed
		function byId ( $id ) {
			$best = null; $any = false;
			foreach ( array("id", "xml:id") as $att ) {
				$els = $this->by_value($att, $id);
				if ( $els === false ) { if ( $this->any_carry($att) ) return false; continue; };
				$any = true;
				if ( $els && ( $best === null || $els[0] < $best ) ) $best = $els[0];
			};
			if ( !$any ) return false;
			return $best === null ? null : $this->record($best);
		}
		private function any_carry ( $att ) {
			foreach ( $this->atts() as $as ) if ( isset($as[$att]) ) return true;
			return false;
		}

		# The record of the element that starts at byte START, or null
		function at ( $start ) {
			if ( isset($this->bystart[$start]) ) return $this->bystart[$start];
			$lo = 0; $hi = $this->elements;
			while ( $lo < $hi ) { $mid = intdiv($lo + $hi, 2); if ( $this->val("elm.start", $mid) < $start ) $lo = $mid + 1; else $hi = $mid; };
			$r = ( $lo < $this->elements && $this->val("elm.start", $lo) == $start ) ? $this->record($lo) : null;
			return $this->bystart[$start] = $r;
		}

		# The elements PATH selects (the query language of xmlindexer query), as records; false (and ERR) on an error,
		# also when PATH gives something else (attributes, text, a number …: ERR names it). LIMIT: at most so many (0: all)
		function query ( $path, &$err = null, $limit = 0 ) {
			$ns = $this->queryNumbers($path, $err, $limit);
			return $ns === false ? false : array_map(array($this, "record"), $ns);
		}

		# The same as element numbers (document order), for paging: decode only the records shown, with record()
		function queryNumbers ( $path, &$err = null, $limit = 0 ) {
			$args = array("query", "--elements", "--no-build", "--trusted", "--index=" . $this->index);
			if ( $limit ) $args[] = "--limit=" . (int)$limit;
			$rc = self::run($this->bin ?: "xmlindexer", array_merge($args, array($path, $this->file)), $out, $err, $this->timeout);
			if ( $rc != 0 ) {
				# "xmlindexer: FILE: the query gives …, not elements" → "the query gives …, not elements: PATH"
				$pre = "xmlindexer: " . $this->file . ": ";
				if ( is_string($err) && strncmp($err, $pre, strlen($pre)) == 0 ) $err = rtrim(substr($err, strlen($pre))) . ": $path";
				return false;
			};
			$res = array();
			foreach ( $out as $line ) if ( $line !== "" ) $res[] = (int)$line;
			return $res;
		}

		# The nearest ancestor of record REC named NAME (a name or a list of names; local names, as numbers() matches
		# them), or with OUTERMOST the outermost one: a record, or null. range(), context() and inside() also take lists.
		function enclosing ( $rec, $name, $outermost = false ) {
			$ids = array_flip($this->nameids($name));
			$found = null;
			for ( $p = $rec['e'], $d = $this->val("elm.dist", $p); $d; $d = $this->val("elm.dist", $p) ) {
				$p -= $d;
				if ( !isset($ids[$this->val("elm.name", $p)]) ) continue;
				$found = $p;
				if ( !$outermost ) break;
			};
			return $found === null ? null : $this->record($found);
		}

		# The elements NAME from record A to record B (either order), both included, in document order: what starts
		# at or after A and at or before B, as element numbers (a token span like w-3..w-9: range($w3, $w9, "tok"))
		function range ( $a, $b, $name ) {
			$lo = min($a['e'], $b['e']); $hi = max($a['e'], $b['e']);
			return $this->numbers($name, $lo, $hi);
		}

		# The N elements NAME before record REC and the N after it, as element numbers in document order:
		# array("before" => …, "after" => …). Before: those that end before REC starts (its ancestors are not before
		# it); after: those that start after REC ends (as XPath's preceding and following axes). Reads only a window
		# of NAME's list around REC, which doubles until it holds enough.
		function context ( $rec, $name, $n ) {
			$e = $rec['e']; $last = $e + $this->val("elm.size", $e);
			$before = array(); $after = array();
			for ( $w = 4 * $n + 16; ; $w *= 2 ) {
				$lo = max(0, $e - $w);
				$before = array();
				foreach ( $this->numbers($name, $lo, $e - 1) as $p ) if ( $p + $this->val("elm.size", $p) < $e ) $before[] = $p;
				if ( count($before) >= $n || $lo == 0 ) break;
			};
			for ( $w = 4 * $n + 16; ; $w *= 2 ) {
				$hi = $last + $w;
				$after = $this->numbers($name, $last + 1, $hi);
				if ( count($after) >= $n || $hi >= $this->elements - 1 ) break;
			};
			return array("before" => array_slice($before, max(0, count($before) - $n)), "after" => array_slice($after, 0, $n));
		}

		# Whether PATH selects anything: true or false; null (and ERR) when the program cannot answer it
		function exists ( $path, &$err = null ) {
			$args = array("query", "--count", "--limit=1", "--no-build", "--trusted", "--index=" . $this->index, $path, $this->file);
			$rc = self::run($this->bin ?: "xmlindexer", $args, $out, $err, $this->timeout);
			if ( $rc != 0 || !isset($out[0]) || !ctype_digit(trim($out[0])) ) return null;
			return (int)$out[0] > 0;
		}

		// ---- the XML file ---------------------------------------------------------------------------------------

		function bytes ( $start, $end ) {
			if ( $end <= $start ) return "";
			if ( !$this->xh ) $this->xh = fopen($this->file, "rb");
			fseek($this->xh, $start);
			return fread($this->xh, $end - $start);
		}

		function xml ( $rec ) { return $this->bytes($rec['start'], $rec['end']); }

		# The start tag at [START, STAG): its name as written and its attributes, read with PHP's XML parser
		function starttag ( $start, $stag ) {
			$tag = $this->bytes($start, $stag);
			$self = substr($tag, -2) == "/>" ? $tag : substr($tag, 0, -1) . "/>";
			$p = xml_parser_create("UTF-8");
			xml_parser_set_option($p, XML_OPTION_CASE_FOLDING, 0);
			$res = null;
			xml_set_element_handler($p, function ( $p, $n, $a ) use ( &$res ) { if ( $res === null ) $res = array("qname" => $n, "atts" => $a); }, function () {});
			xml_parse($p, $self, true);
			return $res ?: array("qname" => "", "atts" => array());
		}

		static function lname ( $qname ) { $c = strrpos($qname, ":"); return $c === false ? $qname : substr($qname, $c + 1); }

		# A well-formed fragment from the start of record FROM to the start of record TO: the elements open at FROM
		# are reopened before the bytes, those open at TO are closed after them. When TO is null the fragment runs to
		# the end of the WITHIN ancestor's content (or of the root's).
		#   within  name of the ancestor to cut inside (its ancestors and itself are not reopened); default: the root
		#   part    attribute that marks split elements, TEI style: I (initial), M (medial), F (final); not set on a
		#           tag that already has it
		#   wrap    name of one element around the whole fragment (attributes from, to: byte offsets)
		# False when the cut cannot be made (FROM and TO under different WITHIN ancestors, TO before FROM, …).
		function cut ( $from, $to = null, $opts = array() ) {
			$within = $opts['within'] ?? null;
			$ancA = $this->trim_anc($from['anc'], $within);
			if ( $ancA === false ) return false;
			if ( $to ) {
				if ( $to['start'] < $from['start'] ) return false;
				$ancB = $this->trim_anc($to['anc'], $within);
				if ( $ancB === false || $ancB['root'] != $ancA['root'] ) return false;
				$end = $to['start'];
			} else {
				if ( $ancA['root'] === null ) {
					if ( !$from['anc'] ) return false;
					$container = $this->at($from['anc'][0][0]);
					$ancB = array("root" => null, "list" => array($from['anc'][0]));
				} else {
					$container = $this->at($ancA['root']);
					$ancB = array("root" => $ancA['root'], "list" => array());
				};
				if ( !$container ) return false;
				# the content ends where the container's end tag starts: an end tag contains no "<"
				$tail = $this->bytes($container['stag'], $container['end']);
				$end = $container['stag'] + strrpos($tail, "<");
			};
			$startsA = array_column($ancA['list'], 0);
			$startsB = array_column($ancB['list'], 0);
			$mark = $opts['part'] ?? null;
			$out = "";
			foreach ( $ancA['list'] as $a ) $out .= $this->tag_with($a[0], $a[1], $mark, in_array($a[0], $startsB) ? "M" : "F");
			$pos = $from['start'];
			foreach ( $ancB['list'] as $b ) {
				if ( in_array($b[0], $startsA) ) continue;
				$out .= $this->bytes($pos, $b[0]) . $this->tag_with($b[0], $b[1], $mark, "I");
				$pos = $b[1];
			};
			$out .= $this->bytes($pos, $end);
			foreach ( array_reverse($ancB['list']) as $b ) $out .= "</" . $this->starttag($b[0], $b[1])['qname'] . ">";
			if ( !empty($opts['wrap']) ) {
				$w = $opts['wrap'];
				$out = "<$w from=\"" . $from['start'] . "\" to=\"$end\">$out</$w>";
			};
			return $out;
		}

		private function trim_anc ( $anc, $within ) {
			if ( $within === null ) return array("root" => null, "list" => $anc);
			foreach ( $anc as $i => $a ) {
				if ( self::lname($this->starttag($a[0], $a[1])['qname']) === $within ) return array("root" => $a[0], "list" => array_slice($anc, $i + 1));
			};
			return false;
		}

		private function tag_with ( $start, $stag, $att, $val ) {
			$tag = $this->bytes($start, $stag);
			if ( $att === null ) return $tag;
			if ( array_key_exists($att, $this->starttag($start, $stag)['atts']) ) return $tag;
			return substr($tag, 0, -1) . " $att=\"$val\">";
		}
	};

	};
?>
