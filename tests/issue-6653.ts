import { createHash } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import {
  appendPdfRevision,
  days,
  makeCert,
  makeCrl,
  makePdfSignature,
  makeTimestampToken,
  writeEutlCache,
  writeSignedPdf,
} from "./pki-chain.ts";
import { EXE, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";

type PdfObject = [number, string];

const placeholder = "0".repeat(16000);
const originalField =
  "<< /Type /Annot /Subtype /Widget /FT /Sig /T (Signature1) /Rect [0 0 0 0] /F 4 /P 3 0 R /V 5 0 R >>";

function catalog(fields: number[], dss: number): string {
  const refs = fields.map((n) => `${n} 0 R`).join(" ");
  return `<< /Type /Catalog /Pages 2 0 R /AcroForm << /SigFlags 3 /Fields [${refs}] >> /DSS ${dss} 0 R >>`;
}

function stream(bytes: Buffer): string {
  return `<< /Length ${bytes.length} >>\nstream\n${bytes.toString("latin1")}\nendstream`;
}

function addSignature(
  pdf: Buffer,
  previous: number[],
  field: number,
  dss: number,
  timestamp: boolean,
  sign: (bytes: Buffer) => Buffer,
  pageWidth = 300,
): Buffer {
  const fields = [...previous, field];
  const annots = fields.map((n) => `${n} 0 R`).join(" ");
  const subFilter = timestamp
    ? "/Type /DocTimeStamp /SubFilter /ETSI.RFC3161"
    : "/Type /Sig /SubFilter /ETSI.CAdES.detached";
  const rect = timestamp ? "0 0 0 0" : "10 10 60 40";
  const objects: PdfObject[] = [
    [1, catalog(fields, dss)],
    [3, `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 ${pageWidth} 300] /Annots [${annots}] >>`],
    [4, originalField],
    [
      field,
      `<< /Type /Annot /Subtype /Widget /FT /Sig /T (Signature${field}) /Rect [${rect}] /P 3 0 R /V ${field + 1} 0 R >>`,
    ],
  ];
  const revision = (range: string) =>
    appendPdfRevision(
      pdf,
      [
        ...objects,
        [field + 1, `<< ${subFilter} /Filter /Adobe.PPKLite /ByteRange [${range}] /Contents <${placeholder}> >>`],
      ],
      field + 2,
    );
  const draft = revision("0 0000000000 0000000000 0000000000");
  const at = draft.indexOf(`<${placeholder}>`, pdf.length);
  const after = at + placeholder.length + 2;
  const range = [at, after, draft.length - after].map((n) => String(n).padStart(10, "0")).join(" ");
  const sized = revision(`0 ${range}`);
  const cms = sign(Buffer.concat([sized.subarray(0, at), sized.subarray(after)])).toString("hex");
  if (cms.length > placeholder.length) throw new Error("Signature exceeds placeholder");
  sized.write(cms, at + 1, "latin1");
  return sized;
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    console.log("SKIP issue-6653: this test uses the Windows EU Trusted List verifier");
    return;
  }
  const root = makeCert({ name: "Test Root", isCa: true });
  const ca = makeCert({ name: "Test CA", issuer: root, isCa: true });
  const tsaCa = makeCert({ name: "Test Timestamp CA", issuer: root, isCa: true });
  const signer = makeCert({ name: "First Signer", issuer: ca });
  const second = makeCert({ name: "Second Signer", issuer: ca });
  const tsa = makeCert({ name: "Test TSA", issuer: tsaCa, isTsa: true });
  const time = new Date();
  const appdata = writeAppdata("issue-6653-appdata", "RestoreSession = false\nCheckForUpdates = false\n");
  writeEutlCache(appdata, [
    { cert: ca, granted: [{ from: days(-100) }] },
    { cert: tsaCa, kind: "TSA", granted: [{ from: days(-100) }] },
  ]);
  const basePath = tmpPath("issue-6653-signed.pdf");
  writeSignedPdf(basePath, { signer, extraCerts: [ca] });
  const base = readFileSync(basePath);
  const crl = makeCrl({ issuer: ca });
  const dss = "<< /CRLs [7 0 R] >>";
  const withDss = appendPdfRevision(
    base,
    [
      [1, catalog([4], 6)],
      [6, dss],
      [7, stream(crl)],
    ],
    8,
  );
  const stamp = (bytes: Buffer) =>
    makeTimestampToken(tsa, [tsa, tsaCa], createHash("sha256").update(bytes).digest(), time);
  const approve = (bytes: Buffer) => makePdfSignature(bytes, { signer: second, extraCerts: [ca], signingTime: time });
  const stamped = addSignature(withDss, [4], 8, 6, true, stamp);
  const renewDss = (crlBytes: Buffer) =>
    appendPdfRevision(
      stamped,
      [
        [1, catalog([4, 8], 10)],
        [10, dss],
        [7, stream(crlBytes)],
      ],
      11,
    );
  const renewed = renewDss(crl);
  const approved = addSignature(renewed, [4, 8], 11, 10, false, approve);
  const latest = addSignature(approved, [4, 8, 11], 13, 10, true, stamp);
  const withEdit = addSignature(renewed, [4, 8], 11, 10, false, approve, 400);
  const otherCrl = makeCrl({ issuer: ca, nextUpdate: days(31) });
  const lockedPath = tmpPath("issue-6653-locked-base.pdf");
  writeSignedPdf(lockedPath, { signer, extraCerts: [ca], certify: 1 });
  const lockedWithDss = appendPdfRevision(
    readFileSync(lockedPath),
    [
      [1, catalog([4], 6)],
      [6, dss],
      [7, stream(crl)],
    ],
    8,
  );
  const lockedStamped = addSignature(lockedWithDss, [4], 8, 6, true, stamp);
  for (const [name, pdf, expected] of [
    ["renewed-timestamp", addSignature(renewed, [4, 8], 11, 10, true, stamp), ["valid"]],
    ["second-approval", latest, ["valid", "valid"]],
    ["approval-and-page-edit", withEdit, ["changed", "valid"]],
    ["changed-validation-stream", addSignature(renewDss(otherCrl), [4, 8], 11, 10, true, stamp), ["changed"]],
    ["no-changes-timestamp", lockedStamped, ["valid"]],
    ["no-changes-approval", addSignature(lockedStamped, [4, 8], 10, 6, false, approve), ["changed", "valid"]],
  ] as const) {
    const path = tmpPath(`issue-6653-${name}.pdf`);
    writeFileSync(path, pdf);
    const [code, text] = await withControlledSumatra(
      EXE,
      (client) =>
        pollUntil(
          () => client.request(ControlCommand.TestDocumentSignatures),
          ([code]) => code !== 2,
        ),
      ["-appdata", appdata, path],
    );
    const entries = String(text).split("\n\n");
    const signatures = entries.filter((entry) => entry.includes("User certificate:"));
    const timestamps = entries.filter((entry) => entry.includes("(document timestamp)"));
    if (code !== 0 || signatures.length !== expected.length) {
      throw new Error(`${name}: expected ${expected.length} approval signatures\n${text}`);
    }
    if (timestamps.length === 0 || timestamps.some((entry) => !entry.includes("Status: Valid document timestamp."))) {
      throw new Error(`${name}: expected valid document timestamps\n${text}`);
    }
    for (const [i, state] of expected.entries()) {
      const want =
        state === "valid" ? "Status: Valid signature." : "Status: Validity unknown: the document was changed";
      if (!signatures[i]?.includes(want)) throw new Error(`${name}: signature ${i + 1} should say ${want}\n${text}`);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
