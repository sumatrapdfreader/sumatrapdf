import { createHash } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { appendPdfRevision, days, makeCert, makeTimestampToken, writeEutlCache, writeSignedPdf } from "./pki-chain.ts";
import { EXE, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";

const placeholder = "0".repeat(16000);
const emptyRange = "0 0000000000 0000000000 0000000000";

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    console.log("SKIP issue-6639: this test uses the Windows EU Trusted List verifier");
    return;
  }
  const root = makeCert({ name: "Test Root", isCa: true });
  const ca = makeCert({ name: "Test CA", issuer: root, isCa: true });
  const signer = makeCert({ name: "Test Signer", issuer: ca });
  const tsaCa = makeCert({ name: "Test Timestamp CA", issuer: root, isCa: true });
  const tsa = makeCert({ name: "Test TSA", issuer: tsaCa, isTsa: true });
  const appdata = writeAppdata("issue-6639-appdata", "RestoreSession = false\nCheckForUpdates = false\n");
  writeEutlCache(appdata, [
    { cert: ca, granted: [{ from: days(-100) }] },
    { cert: tsaCa, kind: "TSA", granted: [{ from: days(-100) }] },
  ]);
  const basePath = tmpPath("issue-6639-signed.pdf");
  writeSignedPdf(basePath, { signer, extraCerts: [ca] });
  const base = readFileSync(basePath);

  function addTimestamp(annots: string, pageBox = "300", widgetPage = 3, extensions = "") {
    function revision(range: string, contents: string) {
      return appendPdfRevision(
        base,
        [
          [1, `<< /Type /Catalog /Pages 2 0 R /AcroForm << /SigFlags 3 /Fields [4 0 R 6 0 R] >> ${extensions} >>`],
          [3, `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${pageBox} 300] /Annots [${annots}] >>`],
          [
            6,
            `<< /Type /Annot /Subtype /Widget /FT /Sig /T (Timestamp) /Rect [0 0 0 0] /P ${widgetPage} 0 R /V 7 0 R >>`,
          ],
          [
            7,
            `<< /Type /DocTimeStamp /Filter /Adobe.PPKLite /SubFilter /ETSI.RFC3161 /ByteRange [${range}] /Contents <${contents}> >>`,
          ],
        ],
        8,
      );
    }

    const draft = revision(emptyRange, placeholder);
    const start = draft.indexOf(`<${placeholder}>`, base.length);
    const end = start + placeholder.length + 2;
    const range = `0 ${[start, end, draft.length - end].map((n) => String(n).padStart(10, "0")).join(" ")}`;
    const sized = revision(range, placeholder);
    const hash = createHash("sha256").update(sized.subarray(0, start)).update(sized.subarray(end)).digest();
    const token = makeTimestampToken(tsa, [tsa, tsaCa], hash, new Date());
    if (token.length * 2 > placeholder.length) throw new Error("Timestamp exceeds the placeholder");
    return revision(range, token.toString("hex").padEnd(placeholder.length, "0"));
  }

  // Universign adds an ESIC level 1 dictionary with the optional Type (#6810).
  const typed = "/Type /DeveloperExtensions";
  function extended(prefix: string, level: number, extra = "", pageBox = "300") {
    const ext = `/Extensions << /${prefix} << ${extra} /BaseVersion /1.7 /ExtensionLevel ${level} >> >>`;
    return addTimestamp("4 0 R 6 0 R", pageBox, 3, ext);
  }

  for (const [name, pdf, valid] of [
    ["widget", addTimestamp("4 0 R 6 0 R"), true],
    ["universign", extended("ESIC", 1, typed), true],
    ["esic-1", extended("ESIC", 1), true],
    ["esic-2", extended("ESIC", 2), true],
    ["esic-2-typed", extended("ESIC", 2, typed), true],
    ["adbe-8", extended("ADBE", 8, typed), true],
    ["adbe-bad-level", extended("ADBE", 1, typed), false],
    ["esic-bad-level", extended("ESIC", 3), false],
    ["esic-fractional-level", extended("ESIC", 1.5), false],
    ["esic-bad-type", extended("ESIC", 2, "/Type /Other"), false],
    ["esic-extra-key", extended("ESIC", 1, typed + " /Extra 1"), false],
    ["esic-page-edit", extended("ESIC", 1, typed, "500"), false],
    ["removed-annotation", addTimestamp("6 0 R"), false],
    ["extra-annotation", addTimestamp("4 0 R 6 0 R << /Subtype /Text /Rect [0 0 50 50] >>"), false],
    ["duplicate-widget", addTimestamp("4 0 R 6 0 R 6 0 R"), false],
    ["page-edit", addTimestamp("4 0 R 6 0 R", "500"), false],
    ["large-page-edit", addTimestamp("4 0 R 6 0 R", "4294967596"), false],
    ["wrong-page", addTimestamp("4 0 R 6 0 R", "300", 2), false],
  ] as const) {
    const file = tmpPath(`issue-6639-${name}.pdf`);
    writeFileSync(file, pdf);
    const res = await withControlledSumatra(
      EXE,
      (client) =>
        pollUntil(
          () => client.request(ControlCommand.TestDocumentSignatures),
          ([code]) => code !== 2,
        ),
      ["-appdata", appdata, file],
    );
    const [signerText, timestampText] = String(res[1]).split("\n\n");
    const expected = valid ? "Status: Valid signature." : "Status: Validity unknown: the document was changed";
    if (
      res[0] !== 0 ||
      !signerText?.includes(expected) ||
      !timestampText?.includes("Status: Valid document timestamp.")
    ) {
      throw new Error(`${name}: expected ${expected} and a valid timestamp\n${res[1]}`);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
