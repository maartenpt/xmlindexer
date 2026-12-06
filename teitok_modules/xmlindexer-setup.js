/*
 * The admin overview of the XML search (xmlindexer.php?act=setup): which files are in the corpus and which are not,
 * the state and age of the indexes per set, the indexing runs, how old the corpus index is, and the elements and
 * attributes of the files (with which attributes have a value index). Read-only, except the Index button.
 */
(function () {
	'use strict';

	function el(tag, attrs, kids) {
		var e = document.createElement(tag);
		Object.keys(attrs || {}).forEach(function (k) {
			if (k === 'text') e.textContent = attrs[k];
			else if (k === 'on') Object.keys(attrs.on).forEach(function (ev) { e.addEventListener(ev, attrs.on[ev]); });
			else if (attrs[k] !== null && attrs[k] !== undefined && attrs[k] !== false) e.setAttribute(k, attrs[k] === true ? '' : attrs[k]);
		});
		(kids || []).forEach(function (k) { if (k !== null && k !== undefined) e.appendChild(typeof k === 'string' || typeof k === 'number' ? document.createTextNode(String(k)) : k); });
		return e;
	}

	function when(t) {
		if (!t) return '–';
		var d = typeof t === 'number' ? new Date(t * 1000) : new Date(t);
		return isNaN(d) ? String(t) : d.toLocaleString();
	}

	function mb(n) { return n >= 1048576 ? (n / 1048576).toFixed(1) + ' MB' : Math.max(1, Math.round(n / 1024)) + ' kB'; }

	function n(x) { return (x || 0).toLocaleString(); }

	/** A collapsible list of files (FILES: names or {file, line, column, message}); COUNT when the list is cut. */
	function fileList(title, files, count) {
		count = count === undefined ? files.length : count;
		if (!count) return null;
		return el('details', { class: 'tt-xs-problems' }, [el('summary', { text: title + ' (' + n(count) + ')' }),
			el('ul', {}, files.map(function (f) {
				if (typeof f === 'string') return el('li', {}, [el('code', { text: f })]);
				return el('li', {}, [el('code', { text: f.file || '' }), (f.line ? ' line ' + f.line + ', column ' + f.column : '') + (f.message ? ': ' + f.message : '')]);
			}).concat(count > files.length ? [el('li', { text: '… and ' + n(count - files.length) + ' more' })] : []))]);
	}

	function table(head, rows, cls) {
		return el('table', { class: 'tt-xs-table ' + (cls || '') }, [el('thead', {}, [el('tr', {}, head.map(function (h) { return el('th', { text: h }); }))]),
			el('tbody', {}, rows.map(function (r) { return el('tr', {}, r.map(function (c) { return c && c.nodeType ? el('td', {}, [c]) : el('td', { text: c === null || c === undefined ? '' : String(c) }); })); }))]);
	}

	function Setup(root) {
		this.root = root;
		this.boot = JSON.parse(root.getAttribute('data-boot') || '{}');
		this.load();
	}

	Setup.prototype.api = function (body) {
		var headers = { 'Content-Type': 'application/json' };
		if (body.op === 'reindex') headers['X-XmlSearch-Token'] = this.boot.token;
		return fetch(this.boot.api + encodeURIComponent(body.op), { method: 'POST', credentials: 'same-origin', headers: headers, body: JSON.stringify(body) })
			.then(function (r) { return r.json(); })
			.catch(function () { return { ok: false, errors: ['The server did not answer.'] }; });
	};

	Setup.prototype.load = function () {
		var self = this;
		this.root.textContent = '';
		this.root.appendChild(el('p', { class: 'tt-xs-busy', text: 'Reading the files and their indexes…' }));
		this.api({ op: 'setup' }).then(function (r) {
			self.root.textContent = '';
			if (!r.ok) {
				self.root.appendChild(el('div', { class: 'tt-xs-error' }, (r.errors || ['Something went wrong.']).map(function (m) { return el('p', { text: m }); })));
				return;
			}
			self.show(r.result);
		});
	};

	Setup.prototype.show = function (x) {
		var box = this.root;
		box.appendChild(el('p', {}, [el('a', { href: 'index.php?action=xmlindexer', text: '‹ XML search' }), ' · ',
			el('button', { type: 'button', class: 'tt-xs-link', text: 'Read again', on: { click: this.load.bind(this) } })]));
		if (x.corpus) box.appendChild(this.corpus(x.corpus, x.corpus_index || {}));
		box.appendChild(this.sets(x.sets || []));
		box.appendChild(this.jobs(x.jobs || []));
		(x.sets || []).forEach(function (s) { box.appendChild(this.inventory(s)); }, this);
		box.appendChild(el('h2', { text: 'Settings' }));
		box.appendChild(table(['Setting', 'Value'], [
			['xmlindexer program', x.bin || '(not found)'], ['Index folder', x.cache], ['Index package', x.package],
			['Visitors may search', x.visitors ? 'yes (the corpus only)' : 'no'],
			['Time for indexing during a search', x.budget + ' s'], ['Time for a search', x.timeout + ' s']]));
	};

	Setup.prototype.corpus = function (c, ci) {
		var box = el('section', {}, [el('h2', { text: 'Corpus' })]);
		box.appendChild(el('p', {}, ['The corpus is the XML files in ', el('code', { text: c.folders.join(', ') }),
			c.restriction ? el('span', {}, [' where ', el('code', { text: c.restriction }), ' finds something']) : null,
			' (settings cqp@searchfolder and cqp@restriction; a folder\'s index.txt, when there is one, lists its files), the files the corpus index is built from. Visitors search only these; users with an account search all files, and see which are outside.']));
		if (c.restriction_error) box.appendChild(el('p', { class: 'tt-xs-warn', text: 'The restriction does not work: ' + c.restriction_error }));
		box.appendChild(el('p', { text: n(c['in']) + ' files in the corpus, ' + n(c.out) + ' outside'
			+ (c.unknown ? ', ' + n(c.unknown) + ' not decided yet (the restriction needs their index)' : '') + '.' }));
		var outList = fileList('Outside the corpus', c.out_files || [], c.out);
		if (outList) box.appendChild(outList);
		var unk = fileList('Not decided yet', c.unknown_files || [], c.unknown);
		if (unk) box.appendChild(unk);
		var rows = Object.keys(ci).map(function (k) {
			return [k === 'pando' ? 'pando' : 'CWB (cqp)', when(ci[k].built), ci[k].changed_since ? n(ci[k].changed_since) + ' files changed since' : 'no file changed since'];
		});
		box.appendChild(el('h3', { text: 'Corpus index' }));
		if (rows.length) {
			box.appendChild(table(['Index', 'Last built', 'Corpus files'], rows));
			Object.keys(ci).forEach(function (k) { var l = fileList('Changed since the ' + k + ' index', ci[k].changed || [], ci[k].changed_since); if (l) box.appendChild(l); });
		} else box.appendChild(el('p', { text: 'This project has no corpus index (pando/ or cqp/).' }));
		return box;
	};

	Setup.prototype.sets = function (sets) {
		var self = this;
		var box = el('section', {}, [el('h2', { text: 'XML indexes (xmlindexer)' })]);
		box.appendChild(table(['Set', 'Files', 'Size', 'Indexed', 'Changed since', 'Not indexed', 'Not well-formed', 'tei_ names', 'Newest index', 'Oldest index', ''],
			sets.map(function (s) {
				var btn = el('button', { type: 'button', text: 'Index now', title: 'Check every file and index those without a current index (in the background)',
					on: { click: function () { self.reindex(s.key, btn); } } });
				return [s.label + ' (' + s.folder + '/' + s.pattern + ')', n(s.files), mb(s.bytes), n(s.current), n(s.stale_count), n(s.missing_count),
					n(s.refused.length), n(s.tei_count), when(s.index_newest), when(s.index_oldest), btn];
			}), 'tt-xs-sets'));
		sets.forEach(function (s) {
			[fileList(s.label + ': changed since their index', s.stale, s.stale_count), fileList(s.label + ': not indexed', s.missing, s.missing_count),
				fileList(s.label + ': not well-formed', s.refused), fileList(s.label + ': with tei_ element names (open and save to repair)', s.tei_files, s.tei_count)]
				.forEach(function (l) { if (l) box.appendChild(l); });
		});
		return box;
	};

	Setup.prototype.reindex = function (key, btn) {
		var self = this;
		btn.disabled = true;
		btn.textContent = 'Indexing…';
		this.api({ op: 'reindex', set: key }).then(function (r) {
			if (!r.ok) { btn.textContent = (r.errors || ['failed'])[0]; return; }
			var poll = function () {
				self.api({ op: 'reindex_state', set: key }).then(function (st) {
					if (st.ok && st.running) { setTimeout(poll, 3000); return; }
					self.load();
				});
			};
			setTimeout(poll, 2000);
		});
	};

	Setup.prototype.jobs = function (jobs) {
		var box = el('section', {}, [el('h2', { text: 'Indexing runs' })]);
		if (!jobs.length) {
			box.appendChild(el('p', { text: 'No indexing run yet: indexes are made when a search needs them, or with Index now.' }));
			return box;
		}
		box.appendChild(table(['Set', 'Started', 'Ended', 'How it ended', 'Files', 'Indexed', 'Not well-formed', 'By'],
			jobs.map(function (j) {
				return [j.set, when(j.started), when(j.ended), j.status + (j.errors && j.errors.length ? ': ' + j.errors[0] : ''),
					j.files === null ? '' : n(j.files), j.built === null ? '' : n(j.built), j.not_well_formed === null ? '' : n(j.not_well_formed), j.user];
			})));
		return box;
	};

	/** Elements and their attributes, summed over the files with a current index; ✓ where a value index answers. */
	Setup.prototype.inventory = function (s) {
		var names = Object.keys(s.elements || {}).sort(function (a, b) { return s.elements[b].count - s.elements[a].count; });
		var box = el('details', { class: 'tt-xs-inv' }, [el('summary', {}, [el('strong', { text: s.label + ': elements and attributes' }),
			' (' + n(names.length) + ' element names in ' + n(s.current) + ' indexed files)'])]);
		var rows = [];
		names.forEach(function (name) {
			var e = s.elements[name], atts = (s.attributes || {})[name] || {};
			var keys = Object.keys(atts).sort(function (a, b) { return atts[b].count - atts[a].count; });
			rows.push([el('strong', { text: name }), n(e.count), n(e.files), '', '', '', '']);
			keys.forEach(function (a) {
				rows.push(['', '', '', '@' + a, n(atts[a].count), n(atts[a].files), atts[a].value_index ? '✓' : '–']);
			});
		});
		box.appendChild(el('p', { class: 'tt-xs-note', text: 'A value index answers a search for that attribute\'s values without reading the files (the "' + s.key + '" set\'s index package decides which).' }));
		box.appendChild(table(['Element', 'Count', 'Files', 'Attribute', 'Count', 'Files', 'Value index'], rows, 'tt-xs-invtable'));
		return box;
	};

	function start() {
		var root = document.getElementById('tt-xs-setup');
		if (root && !root.xs) root.xs = new Setup(root);
	}
	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start);
	else start();
})();
