const xmlns = "http://www.w3.org/2000/xmlns/";
const qualified = node => node.namespaceURI ? node.namespaceURI + "\x1f" + node.localName : node.localName;

export const vecsvg = {
  parse(source) {
    // Reject declarations before the browser can expand user-defined entities.
    if (source.includes("<!DOCTYPE")) return "DOCTYPE";
    const doc = new DOMParser().parseFromString(source, "application/xml");
    if (doc.getElementsByTagNameNS("http://www.mozilla.org/newlayout/xml/parsererror.xml", "parsererror").length)
      return null;
    const events = [];
    const nodes = doc.createTreeWalker(doc, NodeFilter.SHOW_ELEMENT | NodeFilter.SHOW_PROCESSING_INSTRUCTION);
    const parents = [];
    for (let node; (node = nodes.nextNode());) {
      if (node.nodeType === Node.PROCESSING_INSTRUCTION_NODE) {
        if (node.target === "xml-stylesheet") return node.target;
        continue;
      }
      while (parents.length && node.parentElement !== parents.at(-1))
        events.push(qualified(parents.pop()));
      const entry = [qualified(node)];
      for (const attr of node.attributes)
        if (attr.namespaceURI !== xmlns) entry.push(qualified(attr), attr.value);
      events.push(entry);
      parents.push(node);
    }
    while (parents.length) events.push(qualified(parents.pop()));
    return events;
  },
};
