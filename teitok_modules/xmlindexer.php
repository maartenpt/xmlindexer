<?php
/**
 * TEITOK action `xmlindexer`: XPath over the project's XML files with xmlindexer (xmlindexer.js / .css).
 *
 *   index.php?action=xmlindexer[&set=…&xpath=…&view=…]      the page
 *   index.php?action=xmlindexer&act=setup                  admins: the corpus, the files and their indexes (xmlindexer-setup.js)
 *   index.php?action=xmlindexer&api=…                       JSON: status, query, reindex, reindex_state, setup
 *
 * The searching itself is flexicorp's xmlindex backend (Python, in TEITOK's venv: python -m flexicorp.xmlsearch),
 * which this page depends on; it is a separate workflow, not one of flexicorp's search engines. Background indexing
 * runs through flexitools's job runner (flexitools-jobs.php, installed by install-flexitools.pl).
 *
 * Settings (Resources/settings.xml; the xmlindexer element is the one TEITOK's TTXML reads):
 *   <xmlindexer bin="…" cache="tmp/xmlindex" package="teitok">
 *     <search visitors="0" budget="30" timeout="60">
 *       <set key="xml" folder="xmlfiles" pattern="*.xml" label="Texts"/>
 *       <set key="trees" folder="Annotations" pattern="*.psdx" label="Trees" link="psdx"/>
 *     </search>
 *   </xmlindexer>
 *
 * Sets only search xmlfiles/ and Annotations/ (or folders below them), as TEITOK's raw editor only edits the XML
 * folder; a set elsewhere is ignored, and files linked in from outside the set's folder are left out. Without
 * <search>: xmlfiles/*.xml, and Annotations/ (*.xml *.psdx) when the project has it.
 *
 * Who may search: users with a TEITOK account (check_login(); external-identity logins do not count), or anyone
 * when the project opens it (xmlindexer/search@visitors="1"). The lookup and CQL languages and indexing are for
 * admins (CQL: over the token elements, hits are spans of tokens).
 * Queries go to the backend exactly as typed.
 */

require_once "$ttroot/common/Sources/venv.php";

function xs_core( $name ) {
	foreach ( array( __DIR__ . "/$name", __DIR__ . "/../../flexitools/teitok_modules/$name" ) as $f ) if ( is_file( $f ) ) return require_once $f;
	http_response_code( 500 );
	die( "the XML search needs the TEITOK modules of flexitools ($name is missing): install them first (install-flexitools.pl)" );
}
xs_core( 'flexitools-jobs.php' );

function xs_h( $s ) { return htmlspecialchars( (string) $s, ENT_QUOTES, 'UTF-8' ); }

function xs_is_admin() {
	return isset( $GLOBALS['user']['permissions'] ) && $GLOBALS['user']['permissions'] === 'admin';
}

/** 'admin', 'user' (a TEITOK account), 'visitor' (open projects only); a closed project sends others to log in. */
function xs_access() {
	$account = isset( $GLOBALS['username'] ) && is_string( $GLOBALS['username'] ) && trim( $GLOBALS['username'] ) !== '';
	if ( $account && xs_is_admin() ) return 'admin';
	if ( $account ) {
		check_login();
		return 'user';
	}
	if ( in_array( strtolower( (string) getset( 'xmlindexer/search/visitors', '' ) ), array( '1', 'yes', 'true' ), true ) ) return 'visitor';
	check_login();   // sends visitors to the login page
	return '';       // an external-identity login that check_login() let through: not an account
}

/** The project folder: TEITOK runs a page in the project's own folder. */
function xs_root() {
	return rtrim( str_replace( "\\", "/", (string) getcwd() ), "/" );
}

/** The command that runs flexicorp's xmlindex backend in TEITOK's venv ('' when there is no venv). */
function xs_python() {
	$venv = new VENV();
	$python = rtrim( (string) $venv->path(), '/' ) . '/bin/python';
	if ( ! is_file( $python ) ) return '';
	$pp = trim( (string) getset( 'xmlindexer/search/pythonpath', '' ) );
	return ( $pp !== '' ? 'env PYTHONPATH=' . escapeshellarg( $pp ) . ' ' : '' ) . escapeshellarg( $python ) . ' -m flexicorp.xmlsearch';
}

/** The request for the backend: the project folder and TEITOK's reading of the xmlindexer settings (with the shared project's). */
function xs_request( $operation, $params, $role ) {
	$project = array( 'root' => xs_root() );
	foreach ( array( 'bin', 'cache', 'package' ) as $k ) {
		$v = trim( (string) getset( "xmlindexer/$k", '' ) );
		if ( $v !== '' ) $project['xmlindexer'][ $k ] = $v;
	}
	$params['request_role'] = $role === 'visitor' ? 'visitor' : 'admin';
	return array( 'operation' => $operation, 'project' => $project, 'params' => $params );
}

/** Run one request and wait for it (within the search's time limit): the answer, or array( ok => false, errors => … ). */
function xs_call( $operation, $params, $role, $limit = 120 ) {
	$py = xs_python();
	if ( $py === '' ) return array( 'ok' => false, 'errors' => array( 'The Python environment of this server is not available.' ) );
	$cmd = $py . ' ' . escapeshellarg( json_encode( xs_request( $operation, $params, $role ), JSON_UNESCAPED_UNICODE ) );
	$proc = proc_open( $cmd, array( 0 => array( 'file', '/dev/null', 'r' ), 1 => array( 'pipe', 'w' ), 2 => array( 'pipe', 'w' ) ), $pipes );
	if ( ! is_resource( $proc ) ) return array( 'ok' => false, 'errors' => array( 'The XML search did not start.' ) );
	stream_set_blocking( $pipes[1], false );
	stream_set_blocking( $pipes[2], false );
	$out = $err = '';
	$t0 = microtime( true );
	while ( true ) {
		$read = array( $pipes[1], $pipes[2] );
		$w = $e = null;
		@stream_select( $read, $w, $e, 1 );
		$out .= (string) stream_get_contents( $pipes[1] );
		$err .= (string) stream_get_contents( $pipes[2] );
		if ( feof( $pipes[1] ) && feof( $pipes[2] ) ) break;
		if ( microtime( true ) - $t0 > $limit ) {
			proc_terminate( $proc, 9 );
			return array( 'ok' => false, 'errors' => array( "The search took longer than $limit seconds and was stopped." ) );
		}
	}
	fclose( $pipes[1] );
	fclose( $pipes[2] );
	proc_close( $proc );
	$ans = json_decode( $out, true );
	if ( is_array( $ans ) ) return $ans;
	$msg = trim( $err );
	if ( strpos( $msg, 'No module named flexicorp' ) !== false ) $msg = 'flexicorp is not installed in the Python environment of this server.';
	return array( 'ok' => false, 'errors' => array( $role === 'admin' && $msg !== '' ? $msg : 'The XML search did not answer.' ) );
}

/** The job folder (flexitools's job runner) and the command for a background reindex. */
function xs_jobcfg() {
	return array( 'dir' => 'tmp/xmlindexer-jobs', 'cmd' => function ( $args ) {
		return xs_python() . ' --out ' . escapeshellarg( $args[0] ) . ' ' . escapeshellarg( $args[1] );
	} );
}

/** The latest reindex job of SET: its json, with status (ft_job_status) and the answer when it ended. */
function xs_last_job( $set ) {
	$cfg = xs_jobcfg();
	foreach ( ft_jobs( $cfg, 200 ) as $job ) {
		if ( ( $job['source'] ?? '' ) !== "reindex:$set" ) continue;
		$job['status'] = ft_job_status( $cfg, $job );
		$f = ft_jobdir( $cfg ) . '/' . $job['id'] . '.answer.json';
		$job['answer'] = is_file( $f ) ? json_decode( (string) file_get_contents( $f ), true ) : null;
		$job['ended'] = xs_job_ended( $cfg, $job );
		return $job;
	}
	return null;
}

/** When JOB ended (its done file's time, ISO 8601), '' while it runs. */
function xs_job_ended( $cfg, $job ) {
	$t = @filemtime( ft_jobdir( $cfg ) . '/' . $job['id'] . '.done' );
	return $t ? date( 'c', $t ) : '';
}

/** The latest indexing runs (all sets): when, who, how it ended, what it did. */
function xs_jobs( $n = 20 ) {
	$cfg = xs_jobcfg();
	$out = array();
	foreach ( ft_jobs( $cfg, $n ) as $job ) {
		if ( strpos( (string) ( $job['source'] ?? '' ), 'reindex:' ) !== 0 ) continue;
		$f = ft_jobdir( $cfg ) . '/' . $job['id'] . '.answer.json';
		$a = is_file( $f ) ? json_decode( (string) file_get_contents( $f ), true ) : null;
		$r = is_array( $a ) && isset( $a['result'] ) ? $a['result'] : array();
		$out[] = array( 'set' => (string) ( $job['set'] ?? substr( $job['source'], 8 ) ), 'started' => (string) $job['started'],
			'ended' => xs_job_ended( $cfg, $job ), 'status' => $job['status'], 'user' => (string) ( $job['user'] ?? '' ),
			'files' => $r['files'] ?? null, 'built' => $r['built'] ?? null,
			'not_well_formed' => isset( $r['not_well_formed'] ) ? count( $r['not_well_formed'] ) : null,
			'errors' => is_array( $a ) && empty( $a['ok'] ) ? ( $a['errors'] ?? array() ) : array() );
	}
	return $out;
}

function xs_token() {
	if ( session_status() === PHP_SESSION_NONE && ! headers_sent() ) @session_start();
	if ( empty( $_SESSION['xmlsearch_token'] ) ) $_SESSION['xmlsearch_token'] = bin2hex( random_bytes( 16 ) );
	return (string) $_SESSION['xmlsearch_token'];
}

function xs_reply( $data ) {
	while ( ob_get_level() ) ob_end_clean();
	header( 'Content-Type: application/json; charset=UTF-8' );
	print json_encode( $data, JSON_UNESCAPED_UNICODE | JSON_INVALID_UTF8_SUBSTITUTE );
	exit;
}

function xs_api( $op ) {
	$role = xs_access();
	if ( $role === '' ) xs_reply( array( 'ok' => false, 'errors' => array( 'XML search is for users with an account in this project.' ) ) );
	$in = json_decode( (string) file_get_contents( 'php://input' ), true );
	if ( ! is_array( $in ) ) $in = $_REQUEST;
	$set = (string) ( $in['set'] ?? '' );
	if ( in_array( $op, array( 'reindex', 'reindex_state', 'setup' ), true ) && $role !== 'admin' ) xs_reply( array( 'ok' => false, 'errors' => array( 'This is for admins.' ) ) );
	switch ( $op ) {
		case 'status':
			$ans = xs_call( 'status', ! empty( $in['inventory'] ) ? array( 'inventory' => 1 ) : array(), $role );
			if ( isset( $ans['result'] ) && is_array( $ans['result'] ) ) {
				$ans['result']['role'] = $role;
				if ( $role !== 'admin' ) unset( $ans['result']['bin'], $ans['result']['cache'] );   // no server paths
			}
			xs_reply( $ans );
		case 'query':
			$lang = (string) ( $in['query_language'] ?? 'xpath' );
			if ( in_array( $lang, array( 'lookup', 'cql' ), true ) && $role !== 'admin' ) xs_reply( array( 'ok' => false, 'errors' => array( "The $lang language is for admins." ) ) );
			$p = array( 'set' => $set, 'xpath' => (string) ( $in['xpath'] ?? '' ), 'query_language' => $lang );
			foreach ( array( 'view', 'start', 'size', 'folder', 'order', 'limit' ) as $k ) {
				if ( isset( $in[ $k ] ) && $in[ $k ] !== '' ) $p[ $k ] = $in[ $k ];
			}
			if ( ! empty( $in['with_zero'] ) ) $p['with_zero'] = true;
			if ( isset( $in['docs'] ) && is_array( $in['docs'] ) ) $p['docs'] = array_values( array_map( 'strval', $in['docs'] ) );
			$limit = (int) getset( 'xmlindexer/search/timeout', 60 ) + 30;
			xs_reply( xs_call( 'query', $p, $role, $limit ) );
		case 'reindex':
			if ( ( $_SERVER['REQUEST_METHOD'] ?? '' ) !== 'POST' ) xs_reply( array( 'ok' => false, 'errors' => array( 'POST only' ) ) );
			if ( ! hash_equals( xs_token(), (string) ( $_SERVER['HTTP_X_XMLSEARCH_TOKEN'] ?? '' ) ) ) xs_reply( array( 'ok' => false, 'errors' => array( 'The page has expired; reload it.' ) ) );
			if ( xs_python() === '' ) xs_reply( array( 'ok' => false, 'errors' => array( 'The Python environment of this server is not available.' ) ) );
			$req = json_encode( xs_request( 'reindex', array( 'set' => $set ), 'admin' ), JSON_UNESCAPED_UNICODE );
			$id = ft_start_task( xs_jobcfg(), "reindex:$set", 'reindex', array( '{dir}/{id}.answer.json', $req ),
				(string) $GLOBALS['username'], (string) ( $GLOBALS['user']['fullname'] ?? $GLOBALS['username'] ), array( 'set' => $set ), array( 'lock' => true ) );
			xs_reply( array( 'ok' => true, 'running' => true, 'already' => $id === null ) );
		case 'reindex_state':
			$job = xs_last_job( $set );
			xs_reply( array( 'ok' => true, 'running' => $job && in_array( $job['status'], array( 'running', 'queued' ), true ),
				'last' => $job && $job['answer'] ? $job['answer'] : null, 'status' => $job ? $job['status'] : '',
				'started' => $job ? (string) $job['started'] : '', 'ended' => $job ? $job['ended'] : '' ) );
		case 'setup':
			$ans = xs_call( 'setup', array(), $role, 300 );
			if ( isset( $ans['result'] ) && is_array( $ans['result'] ) ) $ans['result']['jobs'] = xs_jobs();
			xs_reply( $ans );
	}
	xs_reply( array( 'ok' => false, 'errors' => array( 'unknown request' ) ) );
}

/** URL of the folder the scripts are installed in: TEITOK's getjsurl(), else Scripts. */
function xs_scripts_url() {
	if ( function_exists( 'getjsurl' ) ) {
		$u = preg_replace( '/\?.*$/', '', trim( (string) getjsurl( 'xmlindexer' ) ) );
		if ( substr( $u, -14 ) === '/xmlindexer.js' ) return substr( $u, 0, -14 );
	}
	return 'Scripts';
}

$xsApi = (string) ( $_GET['api'] ?? '' );
if ( $xsApi !== '' ) xs_api( $xsApi );

$xsRole = xs_access();
if ( $xsRole === '' ) {
	$maintext .= '<p>XML search is for users with an account in this project.</p>';
} else {
	$xsSetup = ( $_GET['act'] ?? '' ) === 'setup' && $xsRole === 'admin';
	$xsScripts = xs_scripts_url();
	$xsVer = (string) max( array_map( function ( $f ) { return (int) @filemtime( $f ); }, glob( __DIR__ . '/xmlindexer*' ) ?: array( __FILE__ ) ) );
	$xsBoot = xs_h( json_encode( array(
		'api' => 'index.php?action=xmlindexer&api=',
		'token' => $xsRole === 'admin' ? xs_token() : '',
		'role' => $xsRole,
		'set' => (string) ( $_GET['set'] ?? '' ),
		'xpath' => (string) ( $_GET['xpath'] ?? '' ),
		'view' => (string) ( $_GET['view'] ?? '' ),
		'page' => $xsSetup ? 'setup' : 'search',
	), JSON_UNESCAPED_UNICODE ) );
	$maintext .= '<link rel="stylesheet" href="' . xs_h( "$xsScripts/xmlindexer.css?v=$xsVer" ) . "\">\n"
		. ( $xsSetup
			? '<script src="' . xs_h( "$xsScripts/xmlindexer-setup.js?v=$xsVer" ) . "\" defer></script>\n"
				. "<h1>XML files and indexes</h1>\n<div id=\"tt-xs-setup\" class=\"tt-xs\" data-boot=\"$xsBoot\"></div>\n"
			: '<script src="' . xs_h( "$xsScripts/xmlindexer.js?v=$xsVer" ) . "\" defer></script>\n"
				. "<h1>XML search</h1>\n<div id=\"tt-xs\" class=\"tt-xs\" data-boot=\"$xsBoot\"></div>\n" );
}
