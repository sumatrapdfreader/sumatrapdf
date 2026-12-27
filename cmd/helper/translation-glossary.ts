// Use the UI's own short labels as terminology hints in every language.
// Explicit choices take priority when the existing translations disagree.
const labels = [
  "Annotations",
  "Bookmarks",
  "Favorites",
  "Layers",
  "Signatures",
  "Thumbnails",
  "Free Text",
  "Stamp",
  "Highlight",
  "Zoom",
  "Ink",
  "Caret",
  "Squiggly",
];

const preferred: Record<string, Record<string, string>> = {
  cn: {
    Annotations: "批注",
    Comments: "评论",
    "Free Text": "自由文本",
    Stamp: "图章",
    Redact: "标记密文",
    Redactions: "密文标记",
  },
  tw: {
    Annotations: "註解",
    Comments: "留言",
    "Free Text": "自由文字",
    Stamp: "印章",
    Redact: "標記密文",
    Redactions: "密文標記",
  },
  ja: { Annotations: "注釈", Comments: "コメント", Ink: "インク", Redact: "墨消し", Redactions: "墨消し" },
  fr: { Annotations: "annotations", Redact: "caviarder", Redactions: "caviardages" },
  de: { Redact: "schwärzen", Redactions: "Schwärzungen" },
  it: { Redact: "oscura", Redactions: "oscuramenti" },
  es: { "Free Text": "texto libre" },
};

export function plainLabel(s: string): string {
  // A suffix can be before or after an ellipsis. Keep a literal && distinct.
  return s
    .normalize("NFKC")
    .trim()
    .replace(/^\.\.\.\s*|\s*\.\.\.$/g, "")
    .replace(/\s*\(&?[a-z0-9]\)$/i, "")
    .replace(/\s*\.\.\.$/, "")
    .replace(/&&|&/g, (m) => (m === "&&" ? "&" : ""))
    .trim();
}

function mentions(english: string, label: string): boolean {
  const stem = label.endsWith("s") ? label.slice(0, -1) : label;
  return new RegExp("\\b" + stem + "s?\\b", "i").test(english);
}

export function glossaryPrompt(lang: string, strings: string[], translations: Map<string, string>): string {
  const terms = new Map<string, string>();
  for (const label of labels) {
    const value = plainLabel(translations.get(label) ?? "");
    // Only short phrases, never markup, formatting directives or free-form messages.
    if (/^[\p{L}\p{M}][\p{L}\p{M} '\u2019-]{0,48}$/u.test(value)) terms.set(label, value);
  }
  for (const [label, value] of Object.entries(preferred[lang] ?? {})) terms.set(label, value);
  const input = strings.filter((s) => !/^(?:User )?Comment:$/i.test(s)).join("\n");
  const hints = [...terms].filter(([label]) => mentions(input, label));
  if (!hints.length) return "";
  return (
    "Use these SumatraPDF terms consistently for the same concepts. Adapt number, case and inflection to the sentence. An annotation is a PDF object. A comment is its message.\n" +
    JSON.stringify(Object.fromEntries(hints)) +
    "\n"
  );
}

// Check literal terms only in contexts that don't need grammatical inflection.
// For other languages compare equivalent labels, not words within sentences.
export function termIssue(lang: string, english: string, translated: string): string | undefined {
  if (lang !== "cn" && lang !== "tw" && lang !== "ja") return;
  const source = plainLabel(english);
  const target = plainLabel(translated);
  // "Comment:" and "User Comment:" are document metadata, not annotation actions.
  if (/^(?:User )?Comment:$/i.test(source)) return;
  for (const label of ["Annotations", "Comments"]) {
    const term = preferred[lang]![label]!;
    if (mentions(source, label) && !target.includes(term)) return term;
  }
}
