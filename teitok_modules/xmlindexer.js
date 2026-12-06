/*
 * XML search page (xmlindexer.php, TEITOK action xmlindexer): the form, the coverage of the answer, and the three views of the
 * "elements" result type (flexicorp docs/Result-Elements.md): hits (elements as written, with links back), files
 * (counts or values per file) and values (attributes or text, grouped). Admins also see the index state per
 * set, with an Index button for large uploads, and the files that could not be read.
 */
(function () {
	'use strict';

	var SIZE = 50;
	var EXAMPLES = [
		{ label: 'Files with tei_ element names', xpath: "//*[starts-with(local-name(), 'tei_')]", view: 'files' },
		{ label: 'Values of an attribute', xpath: '//tok/@upos', view: 'values' },
		{ label: 'Elements without an id', xpath: '//s[not(@id)]', view: 'hits' }
	];

	function el(tag, attrs, kids) {
		var e = document.createElement(tag);
		Object.keys(attrs || {}).forEach(function (k) {
			if (k === 'text') e.textContent = attrs[k];
			else if (k === 'on') Object.keys(attrs.on).forEach(function (ev) { e.addEventListener(ev, attrs.on[ev]); });
			else if (attrs[k] !== null && attrs[k] !== undefined && attrs[k] !== false) e.setAttribute(k, attrs[k] === true ? '' : attrs[k]);
		});
		(kids || []).forEach(function (k) { if (k) e.appendChild(typeof k === 'string' ? document.createTextNode(k) : k); });
		return e;
	}

	function enc(v) { return encodeURIComponent(v); }

	/** A mark on a hit or file outside the corpus (users with an account search those too). */
	function outside(row) {
		return row.in_corpus === false ? el('span', { class: 'tt-xs-outside', title: 'This file is not part of the corpus: visitors do not see it', text: 'not in corpus' }) : null;
	}

	/** The links back to TEITOK for one hit: [label, url] pairs. */
	function links(hit, account) {
		var l = hit.link || {}, out = [];
		if (l.kind === 'teitok') {
			// a CQL span: all its tokens (the text view highlights every id in jmp)
			var jmp = hit.tokens && hit.tokens.length ? hit.tokens.join(' ') : l.id;
			out.push(['View file', 'index.php?action=file&cid=' + enc(l.doc) + (jmp ? '&jmp=' + enc(jmp) : '')]);
			// the raw editor (users with an account): the whole file (full=1), so the file's line numbers hold there;
			// line and col (characters) for an editor that can jump to them
			if (account) out.push(['Raw XML (line ' + hit.line + ')', 'index.php?action=rawedit&cid=' + enc(l.doc) + '&full=1&line=' + hit.line
				+ (hit.column_chars ? '&col=' + hit.column_chars : '')]);
		} else if (l.kind === 'psdx') {
			out.push(['Tree', 'index.php?action=psdx&cid=' + enc(l.tree_doc || l.doc) + (l.sentence ? '&sentence=' + enc(l.sentence) : '')
				+ (l.tree ? '&treeid=' + enc(l.tree) : '') + (l.node ? '&jmp=' + enc(l.node) : '')]);
			// the words under this tree node in the xml file (eLeaf @tokid), highlighted in the text view
			if (l.doc && l.tokens && l.tokens.length) out.push(['View file', 'index.php?action=file&cid=' + enc(l.doc) + '&jmp=' + enc(l.tokens.join(' '))]);
		} else if (l.kind === 'spans') {
			// TEITOK's stand-off spans (annotation.php): the tokens in the text, and the span in the annotation editor
			if (l.tokens && l.tokens.length) out.push(['View file', 'index.php?action=file&cid=' + enc(l.doc) + '&jmp=' + enc(l.tokens.join(' '))]);
			if (account && l.span) out.push(['Annotation', 'index.php?action=annotation&annotation=' + enc(l.annotation) + '&cid=' + enc(l.doc)
				+ '&act=redit&sid=' + enc(l.span)]);
		}
		// links the project's settings declare for this element (<link element label url/>)
		(hit.links || []).forEach(function (x) { if (account || !x.account) out.push([x.label, x.url]); });
		return out;
	}

	function XmlSearch(root) {
		this.root = root;
		this.boot = JSON.parse(root.getAttribute('data-boot') || '{}');
		this.admin = this.boot.role === 'admin';
		this.status = null;
		this.last = null;
		this.build();
		this.loadStatus();
		if (this.boot.xpath) this.run(0);
	}

	XmlSearch.prototype.api = function (body) {
		var self = this, headers = { 'Content-Type': 'application/json' };
		if (body.op === 'reindex') headers['X-XmlSearch-Token'] = self.boot.token;
		return fetch(self.boot.api + encodeURIComponent(body.op), { method: 'POST', credentials: 'same-origin', headers: headers, body: JSON.stringify(body) })
			.then(function (r) { return r.json(); })
			.catch(function () { return { ok: false, errors: ['The server did not answer.'] }; });
	};

	XmlSearch.prototype.build = function () {
		var self = this, b = this.boot;
		this.setSel = el('select', { 'aria-label': 'Files to search', on: { change: function () { self.showSet(); } } });
		this.langSel = el('select', { 'aria-label': 'Query language' }, [el('option', { value: 'xpath', text: 'XPath' })]);
		if (this.admin) {
			this.langSel.appendChild(el('option', { value: 'lookup', text: 'Lookup (admins)' }));
			this.langSel.appendChild(el('option', { value: 'cql', text: 'CQL (admins)' }));
		}
		this.langSel.addEventListener('change', function () {
			self.query.placeholder = self.langSel.value === 'cql' ? '[lemma="have"] [upos="NOUN"]' : self.langSel.value === 'lookup' ? '#w-12' : '//p[@id]';
		});
		this.query = el('textarea', { rows: 2, spellcheck: 'false', placeholder: '//p[@id]', 'aria-label': 'XPath query' });
		this.query.value = b.xpath || '';
		this.query.addEventListener('keydown', function (ev) {
			if (ev.key === 'Enter' && !ev.shiftKey) { ev.preventDefault(); self.run(0); }
		});
		this.viewSel = el('select', { 'aria-label': 'Show' }, [
			el('option', { value: 'hits', text: 'Elements' }),
			el('option', { value: 'files', text: 'Per file' }),
			el('option', { value: 'values', text: 'Values' })]);
		this.viewSel.value = ['hits', 'files', 'values'].indexOf(b.view) >= 0 ? b.view : 'hits';
		this.folder = el('input', { type: 'text', size: 14, placeholder: 'the whole set', 'aria-label': 'Sub-folder of the set',
			title: 'A sub-folder of the set, to search only there' });
		this.withZero = el('input', { type: 'checkbox' });
		this.rare = el('input', { type: 'checkbox' });
		var examples = el('div', { class: 'tt-xs-examples' }, [el('span', { text: 'Examples: ' })].concat(EXAMPLES.map(function (x) {
			return el('button', { type: 'button', class: 'tt-xs-link', text: x.label, on: { click: function () {
				self.query.value = x.xpath; self.viewSel.value = x.view; self.langSel.value = 'xpath'; self.run(0);
			} } });
		})));
		this.form = el('form', { class: 'tt-xs-form', on: { submit: function (ev) { ev.preventDefault(); self.run(0); } } }, [
			el('div', { class: 'tt-xs-row' }, [el('label', {}, ['Search ', this.setSel]), el('label', {}, ['sub-folder ', this.folder]),
				el('label', {}, ['as ', this.langSel])]),
			this.query,
			el('div', { class: 'tt-xs-row' }, [el('label', {}, ['Show ', this.viewSel]),
				el('label', { title: 'Per file: also the files without a match' }, [this.withZero, ' files without a match']),
				el('label', { title: 'Values: the rarest first' }, [this.rare, ' rarest first']),
				el('button', { type: 'submit', class: 'tt-xs-go', text: 'Search' })]),
			examples
		]);
		this.setInfo = el('div', { class: 'tt-xs-setinfo' });
		this.out = el('div', { class: 'tt-xs-out', 'aria-live': 'polite' });
		this.root.appendChild(this.form);
		this.root.appendChild(this.setInfo);
		this.root.appendChild(this.out);
	};

	XmlSearch.prototype.loadStatus = function () {
		var self = this;
		return this.api({ op: 'status' }).then(function (r) {
			if (!r.ok) { self.message(self.setInfo, r); return; }
			self.status = r.result;
			var keep = self.setSel.value || self.boot.set;
			self.setSel.textContent = '';
			(r.result.sets || []).forEach(function (s) {
				self.setSel.appendChild(el('option', { value: s.key, text: s.label + ' (' + s.files + ' files)' }));
			});
			if (keep) self.setSel.value = keep;
			self.showSet();
		});
	};

	XmlSearch.prototype.currentSet = function () {
		var key = this.setSel.value;
		return ((this.status && this.status.sets) || []).filter(function (s) { return s.key === key; })[0] || null;
	};

	/** The chosen set's index state; for admins with the Index button and the files that could not be read. */
	XmlSearch.prototype.showSet = function () {
		var self = this, s = this.currentSet(), box = this.setInfo;
		box.textContent = '';
		if (!s) return;
		var ready = s.current === s.files;
		var line = el('p', {}, [s.folder + '/' + s.pattern + ': ' + s.files + ' files, ' + s.current + ' indexed'
			+ (s.stale ? ', ' + s.stale + ' changed since' : '') + (s.missing ? ', ' + s.missing + ' not yet' : '')
			+ (s.refused.length ? ', ' + s.refused.length + ' not well-formed' : '') + '.'
			+ (!ready && !this.admin ? ' Files without an index are indexed when you search.' : '')]);
		box.appendChild(line);
		if (this.admin) {
			if (this.status && !this.status.available) box.appendChild(el('p', { class: 'tt-xs-warn', text: this.status.reason || 'xmlindexer is not installed.' }));
			var btn = el('button', { type: 'button', text: ready ? 'Check and index again' : 'Index now', on: { click: function () { self.reindex(btn); } } });
			btn.title = 'Checks every file and indexes those without a current index, without a time limit (for large uploads).';
			line.appendChild(document.createTextNode(' '));
			line.appendChild(btn);
			this.reindexBtn = btn;
			line.appendChild(document.createTextNode(' '));
			line.appendChild(el('a', { href: 'index.php?action=xmlindexer&act=setup', text: 'Corpus and indexes in detail' }));
			if (s.refused.length) box.appendChild(this.problems('Not well-formed', s.refused));
			this.pollReindex(false);
		}
	};

	XmlSearch.prototype.problems = function (title, list) {
		return el('details', { class: 'tt-xs-problems' }, [el('summary', { text: title + ' (' + list.length + ')' }),
			el('ul', {}, list.map(function (p) {
				return el('li', {}, [el('code', { text: p.file || '' }), (p.line ? ' line ' + p.line + ', column ' + p.column : '') + ': ' + (p.message || '')]);
			}))]);
	};

	XmlSearch.prototype.reindex = function (btn) {
		var self = this;
		btn.disabled = true;
		this.api({ op: 'reindex', set: this.setSel.value }).then(function (r) {
			if (!r.ok) { btn.disabled = false; self.message(self.setInfo, r); return; }
			self.pollReindex(true);
		});
	};

	/** Follow a running reindex: the coverage counts are its progress. */
	XmlSearch.prototype.pollReindex = function (started) {
		var self = this, key = this.setSel.value;
		this.api({ op: 'reindex_state', set: key }).then(function (r) {
			if (!r.ok || key !== self.setSel.value) return;
			var btn = self.reindexBtn;
			if (r.running) {
				if (btn) { btn.disabled = true; btn.textContent = 'Indexing…'; }
				clearTimeout(self.pollTimer);
				self.pollTimer = setTimeout(function () { self.loadStatus(); }, 3000);
			} else if (started || (btn && btn.disabled)) {
				self.loadStatus();
			} else if (r.last && r.last.result && btn) {
				var x = r.last.result;
				var at = r.ended || r.started ? ' (' + new Date(r.ended || r.started).toLocaleString() + ')' : '';
				btn.parentNode.insertBefore(document.createTextNode(' Last indexing' + at + ': ' + x.built + ' built, '
					+ x.not_well_formed.length + ' not well-formed' + (x.undeclared_prefix.length ? ', ' + x.undeclared_prefix.length + ' with an undeclared prefix' : '') + '.'), btn.nextSibling);
				if (x.undeclared_prefix.length) self.setInfo.appendChild(self.problems('Undeclared prefix (searched without namespaces)', x.undeclared_prefix));
			}
		});
	};

	XmlSearch.prototype.params = function (start) {
		return { op: 'query', set: this.setSel.value || this.boot.set, xpath: this.query.value, query_language: this.langSel.value,
			view: this.viewSel.value, start: start, size: SIZE, folder: this.folder.value.trim(),
			with_zero: this.withZero.checked, order: this.rare.checked ? 'rare' : '' };
	};

	XmlSearch.prototype.run = function (start) {
		var self = this, p = this.params(start);
		if (!p.xpath.trim()) return;
		this.out.textContent = '';
		this.out.appendChild(el('p', { class: 'tt-xs-busy', text: 'Searching…' }));
		var t0 = Date.now();
		this.api(p).then(function (r) {
			self.out.textContent = '';
			if (!r.ok) { self.message(self.out, r); return; }
			self.last = p;
			var res = r.result;
			self.lastRes = res;
			self.lastTime = (Date.now() - t0) / 1000;
			self.coverage(res.coverage);
			self.corpusNote(res.corpus);
			if (res.view === 'files') self.files(res);
			else if (res.view === 'values') self.values(res);
			else self.hits(res);
			self.out.appendChild(el('p', { class: 'tt-xs-time', text: ((Date.now() - t0) / 1000).toFixed(1) + ' s' }));
			if (self.admin && res.coverage && res.coverage.built) self.loadStatus();
		});
	};

	/** For users with an account: how many of the searched files are outside the corpus (visitors search only it). */
	XmlSearch.prototype.corpusNote = function (c) {
		if (!c || !(c.out || c.unknown)) return;
		this.out.appendChild(el('p', { class: 'tt-xs-corpusnote', text: 'Searched all files: ' + c.out + ' of them are outside the corpus'
			+ (c.unknown ? ' and ' + c.unknown + ' not decided yet' : '') + ' (marked below). Visitors search only the corpus.' }));
	};

	XmlSearch.prototype.message = function (box, r) {
		box.appendChild(el('div', { class: 'tt-xs-error' }, (r.errors || ['Something went wrong.']).map(function (m) { return el('p', { text: m }); })));
	};

	/** What was not searched, before the results. */
	XmlSearch.prototype.coverage = function (c) {
		if (!c || c.complete) return;
		var box = el('div', { class: 'tt-xs-coverage' }, [el('p', { text: 'Searched ' + c.searched + ' of ' + c.files + ' files.' })]);
		if (c.refused && c.refused.length) box.appendChild(this.problems('Not well-formed', c.refused));
		if (c.errors && c.errors.length) box.appendChild(this.problems('The query failed on', c.errors));
		if (c.not_reached && c.not_reached.length) {
			box.appendChild(this.problems('Not indexed in time' + (this.admin ? ' (use Index now, or search again)' : ' (search again)'),
				c.not_reached.map(function (f) { return { file: f }; })));
		}
		if (c.unindexed && c.unindexed.length) box.appendChild(this.problems('Could not be indexed', c.unindexed.map(function (f) { return { file: f }; })));
		this.out.appendChild(box);
	};

	XmlSearch.prototype.pager = function (res) {
		var self = this, end = Math.min(res.total, res.start + res.hits.length);
		var bar = el('div', { class: 'tt-xs-pager' }, [el('span', { text: res.total ? (res.start + 1) + '–' + end + ' of ' + res.total : 'No elements found.' })]);
		if (res.start > 0) bar.appendChild(el('button', { type: 'button', text: '‹ Previous', on: { click: function () { self.run(Math.max(0, res.start - SIZE)); } } }));
		if (end < res.total) bar.appendChild(el('button', { type: 'button', text: 'Next ›', on: { click: function () { self.run(end); } } }));
		if (res.hits.length) {
			var mode = this.mode();
			bar.appendChild(el('span', { class: 'tt-xs-mode' }, ['Show ', ['raw', 'Raw XML'], ['text', 'As text']].map(function (m) {
				if (typeof m === 'string') return el('span', { text: m });
				return el('button', { type: 'button', class: 'tt-xs-modebtn' + (mode === m[0] ? ' tt-xs-on' : ''), 'aria-pressed': mode === m[0] ? 'true' : 'false',
					text: m[1], on: { click: function () { self.setMode(m[0]); } } });
			})));
		}
		return bar;
	};

	/** How hits show: 'raw' (the XML as written) or 'text' (the XML in the page, styled by the project's xmlstyles.css). */
	XmlSearch.prototype.mode = function () {
		try { return localStorage.getItem('tt-xs-mode') === 'text' ? 'text' : 'raw'; } catch (e) { return 'raw'; }
	};

	XmlSearch.prototype.setMode = function (m) {
		try { localStorage.setItem('tt-xs-mode', m); } catch (e) { /* private window: for this page only */ }
		this.modeNow = m;
		if (!this.lastRes || this.lastRes.view !== 'hits') return;
		this.out.textContent = '';
		this.coverage(this.lastRes.coverage);
		this.hits(this.lastRes);
		this.out.appendChild(el('p', { class: 'tt-xs-time', text: this.lastTime.toFixed(1) + ' s' }));
	};

	/** The element as TEITOK's text view has it: the XML put into the page as it is (text.php does the same,
	 *  after writing <x/> as <x></x>, which HTML does not close). */
	function asText(h) {
		var box = el('div', { class: 'tt-xs-render' });
		box.innerHTML = (h.xml || '').replace(/<([^> ]+)([^>]*)\/>/g, '<$1$2></$1>');
		if (h.xml_cut) box.appendChild(el('span', { class: 'tt-xs-more', text: ' …' }));
		return box;
	}

	XmlSearch.prototype.hits = function (res) {
		var self = this, text = (this.modeNow || this.mode()) === 'text';
		this.out.appendChild(this.pager(res));
		if (!res.hits.length) return;
		var tbody = el('tbody');
		var lastDoc = null;
		res.hits.forEach(function (h) {
			if (h.stale) {
				tbody.appendChild(el('tr', {}, [el('td', { text: h.doc }), el('td', { colspan: 2, text: 'The file changed since the search: search again.' })]));
				return;
			}
			var where = el('td', { class: 'tt-xs-where' }, [h.doc !== lastDoc ? el('strong', { text: h.doc }) : null, el('br'),
				el('span', { class: 'tt-xs-line', text: 'line ' + h.line }), outside(h)]);
			lastDoc = h.doc;
			var xml = el('td', { class: 'tt-xs-xml' }, [
				h.match ? el('div', { class: 'tt-xs-match' }, [el('code', { text: h.match })]) : null,
				el('div', { class: 'tt-xs-path' }, [el('button', { type: 'button', class: 'tt-xs-link tt-xs-pathlink', title: 'Search for this element: ' + (h.xpath || ''),
					text: h.id_path || h.path, on: { click: function () { self.query.value = h.xpath || '/' + h.path; self.query.focus(); } } })]),
				text ? asText(h) : el('code', { class: 'tt-xs-tag', text: h.start_tag + (h.start_tag_cut ? '…' : '') }),
				text || h.empty ? null : el('code', { class: 'tt-xs-body', text: h.excerpt + (h.excerpt_cut ? ' …' : '') })]);
			var go = el('td', { class: 'tt-xs-go-to' }, links(h, self.boot.role !== 'visitor').map(function (l) { return el('a', { href: l[1], target: '_blank', text: l[0] }); }));
			tbody.appendChild(el('tr', {}, [where, xml, go]));
		});
		var table = el('table', { class: 'tt-xs-hits' }, [tbody]);
		// TEITOK's xmlstyles.css is written for #mtxt (the text view's container); this page has no other
		this.out.appendChild(text ? el('div', { id: 'mtxt', class: 'tt-xs-mtxt' }, [table]) : table);
		if (res.total > res.hits.length) this.out.appendChild(this.pager(res));
	};

	XmlSearch.prototype.files = function (res) {
		var numeric = res.answer === 'nodes';
		var rows = res.rows || [];
		this.out.appendChild(el('p', { text: numeric
			? rows.filter(function (r) { return r.count > 0; }).length + ' files with a match, ' + (res.total || 0) + ' matches'
				+ (this.withZero.checked ? ' (' + rows.length + ' files listed)' : '') + '.'
			: 'The query gives ' + res.answer + ' per file.' }));
		if (!rows.length) return;
		var tbody = el('tbody', {}, rows.map(function (r) {
			return el('tr', {}, [el('td', {}, [el('a', { href: 'index.php?action=file&cid=' + enc(r.doc), target: '_blank', text: r.doc }), outside(r)]),
				el('td', { class: numeric ? 'tt-xs-num' : '', text: numeric ? String(r.count) : String(r.value) })]);
		}));
		this.out.appendChild(el('table', { class: 'tt-xs-table' }, [
			el('thead', {}, [el('tr', {}, [el('th', { text: 'Document' }), el('th', { text: numeric ? 'Matches' : 'Value' })])]), tbody]));
	};

	XmlSearch.prototype.values = function (res) {
		var self = this;
		this.out.appendChild(el('p', { text: res.total + ' matches, ' + res.distinct + ' different' + (res.cut ? ' (the first ' + res.rows.length + ' shown)' : '') + '.' }));
		var tbody = el('tbody', {}, res.rows.map(function (r) {
			var show = el('button', { type: 'button', class: 'tt-xs-link', text: 'show', on: { click: function () {
				self.query.value = self.focusQuery(r);
				self.viewSel.value = 'hits';
				self.run(0);
			} } });
			return el('tr', {}, [el('td', { text: r.name || '(text)' }), el('td', {}, [el('code', { text: r.value })]),
				el('td', { class: 'tt-xs-num', text: String(r.count) }), el('td', { class: 'tt-xs-num', text: String(r.files) }), el('td', {}, [show])]);
		}));
		this.out.appendChild(el('table', { class: 'tt-xs-table' }, [
			el('thead', {}, [el('tr', {}, ['Name', 'Value', 'Count', 'Files', ''].map(function (t) { return el('th', { text: t }); }))]), tbody]));
	};

	/** A new query (shown in the box, for the user to see and change) for the elements that have one value. */
	XmlSearch.prototype.focusQuery = function (r) {
		var q = this.last ? this.last.xpath.trim() : '';
		var lit = r.value.indexOf("'") < 0 ? "'" + r.value + "'" : '"' + r.value + '"';
		if (r.name) {
			var m = q.match(/^(.*)\/@([\w:.-]+)$/);
			if (m && m[2] === r.name) return m[1] + '[@' + r.name + ' = ' + lit + ']';
			return '//*[@' + r.name + ' = ' + lit + ']';
		}
		var t = q.match(/^(.*)\/text\(\)$/);
		return (t ? t[1] : '//*') + '[text() = ' + lit + ']';
	};

	function start() {
		var root = document.getElementById('tt-xs');
		if (root && !root.xs) root.xs = new XmlSearch(root);
	}
	if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', start);
	else start();
})();
