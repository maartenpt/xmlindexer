// The reference answers for scripts/check-queries.php: Saxon-HE evaluates XPath in 1.0 compatibility mode.
//
//   java -cp Saxon-HE.jar:DIR XPathOracle FILE.xml QUERIES.txt [PREFIX=URI …]
//
// Loads FILE once and evaluates every line of QUERIES on the document node. Per query it prints a header
// "#N<TAB>KIND" (nodes, string, number, boolean, error), then the answer in the form of `xmlindexer query --numbers`:
// - an element: its number in document order (0 = the root element);
// - an attribute: its element's number, a tab, name="value";
// - a text node: its parent's number, a tab, the value;
// - a comment: its parent's number (doc at the top), #comment, the value; a PI: the same with #pi and the target;
// - a namespace node: its element's number, #namespace, the prefix, the uri;
// - the document node: doc; a comment or PI: its kind;
// - a string: the value; a number: Java's Double.toString; a boolean: true or false.
// Values are escaped as xmlindexer escapes them (& < " and line breaks and tabs as character references).
import net.sf.saxon.s9api.*;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;

public class XPathOracle {
	static String esc ( String v ) {
		StringBuilder o = new StringBuilder();
		for ( char c : v.toCharArray() ) switch ( c ) {
			case '&': o.append("&amp;"); break;
			case '<': o.append("&lt;"); break;
			case '"': o.append("&quot;"); break;
			case '\n': o.append("&#10;"); break;
			case '\r': o.append("&#13;"); break;
			case '\t': o.append("&#9;"); break;
			default: o.append(c);
		}
		return o.toString();
	}

	static String parent ( Map<XdmNode, Integer> num, XdmNode n ) {
		XdmNode p = n.getParent();
		return p == null || p.getNodeKind() == XdmNodeKind.DOCUMENT ? "doc" : String.valueOf(num.get(p));
	}

	public static void main ( String[] args ) throws Exception {
		Processor proc = new Processor(false);
		XdmNode doc = proc.newDocumentBuilder().build(new File(args[0]));
		Map<XdmNode, Integer> num = new HashMap<>();
		int k = 0;
		for ( XdmSequenceIterator<XdmNode> it = doc.axisIterator(Axis.DESCENDANT); it.hasNext(); ) {
			XdmNode n = it.next();
			if ( n.getNodeKind() == XdmNodeKind.ELEMENT ) num.put(n, k++);
		}
		XPathCompiler xc = proc.newXPathCompiler();
		xc.setBackwardsCompatible(true);
		for ( int i = 2; i < args.length; i++ ) { int eq = args[i].indexOf('='); xc.declareNamespace(args[i].substring(0, eq), args[i].substring(eq + 1)); }
		PrintStream out = new PrintStream(new BufferedOutputStream(new FileOutputStream(FileDescriptor.out)), false, "UTF-8");
		List<String> qs = Files.readAllLines(Paths.get(args[1]), StandardCharsets.UTF_8);
		for ( int q = 0; q < qs.size(); q++ ) {
			StringBuilder b = new StringBuilder();
			String kind = "nodes";
			try {
				XPathSelector s = xc.compile(qs.get(q)).load();
				s.setContextItem(doc);
				XdmValue v = s.evaluate();
				for ( XdmItem it : v ) {
					if ( it instanceof XdmNode ) {
						XdmNode n = (XdmNode)it;
						switch ( n.getNodeKind() ) {
							case ELEMENT: b.append(num.get(n)); break;
							case ATTRIBUTE: b.append(num.get(n.getParent())).append('\t').append(n.getNodeName().toString()).append("=\"").append(esc(n.getStringValue())).append('"'); break;
							case TEXT: b.append(parent(num, n)).append('\t').append(esc(n.getStringValue())); break;
							case COMMENT: b.append(parent(num, n)).append("\t#comment\t").append(esc(n.getStringValue())); break;
							case PROCESSING_INSTRUCTION: b.append(parent(num, n)).append("\t#pi\t").append(n.getNodeName().getLocalName()).append('\t').append(esc(n.getStringValue())); break;
							case NAMESPACE: b.append(num.get(n.getParent())).append("\t#namespace\t").append(n.getNodeName() == null ? "" : n.getNodeName().getLocalName()).append('\t').append(esc(n.getStringValue())); break;
							case DOCUMENT: b.append("doc"); break;
							default: b.append(n.getNodeKind().toString().toLowerCase());
						}
					} else {
						XdmAtomicValue a = (XdmAtomicValue)it;
						String t = a.getPrimitiveTypeName().getLocalName();
						if ( t.equals("boolean") ) { kind = "boolean"; b.append(a.getBooleanValue()); }
						else if ( t.equals("double") || t.equals("decimal") || t.equals("float") || t.equals("integer") ) { kind = "number"; b.append(Double.toString(a.getDoubleValue())); }
						else { kind = "string"; b.append(esc(a.getStringValue())); }
					}
					b.append('\n');
				}
			} catch ( SaxonApiException | RuntimeException e ) {
				kind = "error";
				b = new StringBuilder(String.valueOf(e.getMessage()).replace('\n', ' ')).append('\n');
			}
			out.print("#" + q + "\t" + kind + "\n" + b);
		}
		out.flush();
	}
}
