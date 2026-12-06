// xmlindexer — CQL-light: `query --lang=cql`, the hits written per file
//   one token per hit (a query of one token, once): as other element queries (the element, --offsets, --numbers,
//   --elements, --count);
//   longer hits: the tokens' XML on one line, joined by a space; --offsets: from the first token's start to the last
//   one's end; --numbers: the first and the last token's numbers; --count: how many; --elements refuses them.
#include "cql.hpp"
#include <algorithm>
#include <functional>
#include <iostream>
#include <memory>

using namespace std;

namespace xmlindexer {

int query_cql ( const CqlQuery &q, const vector<string> &files, const vector<string> &tokens, const string &mode, u64 limit, bool explain,
	const function<unique_ptr<Index> ( const string &, string & )> &open ) {
	int rc = 0;
	bool many = files.size() > 1;
	if ( mode == "elements" && !q.single() ) { cerr << "xmlindexer: the query gives spans of tokens, not elements\n"; return 2; };
	for ( const string &f : files ) {
		string err;
		unique_ptr<Index> ixp = open(f, err);
		if ( !ixp ) { cerr << "xmlindexer: " << err << "\n"; rc = 1; continue; };
		const Index &ix = *ixp;
		vector<CqlMatch> hits;
		vector<string> ex;
		vector<u64> toks;
		if ( !run_cql(ix, q, tokens, limit, hits, err, explain ? &ex : nullptr, &toks) ) { cerr << "xmlindexer: " << f << ": " << err << "\n"; rc = 1; continue; };
		for ( auto &l : ex ) cerr << ( many ? f + ": " : string() ) << l << "\n";
		if ( mode == "count" ) { if ( many ) cout << f << "\t"; cout << hits.size() << "\n"; continue; };
		for ( const CqlMatch &m : hits ) {
			if ( many ) cout << f << ":";
			if ( mode == "offsets" ) cout << ix.start[m.first] << "\t" << ix.end_of(m.last) << "\n";
			else if ( mode == "numbers" || mode == "elements" ) cout << m.first << ( q.single() ? string() : "\t" + to_string(m.last) ) << "\n";
			else if ( q.single() ) cout << ix.element(m.first) << "\n";
			else {
				// the tokens from first to last
				string line;
				for ( auto it = lower_bound(toks.begin(), toks.end(), m.first); it != toks.end() && *it <= m.last; ++it ) {
					if ( !line.empty() ) line += " ";
					line.append(ix.element(*it));
				};
				cout << line << "\n";
			};
		};
	};
	return rc;
}

}
