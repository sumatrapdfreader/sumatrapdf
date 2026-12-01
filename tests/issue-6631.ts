import { createHash } from "node:crypto";
import { readFileSync, writeFileSync } from "node:fs";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { days, makeCert, makeCrl, makeTimestampToken, writeEutlCache, writeSignedPdf } from "./pki-chain.ts";
import { EXE, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";

const catalog = "/Type /Catalog /Pages 2 0 R";
const form = "/AcroForm << /SigFlags 3 /Fields [4 0 R] >>";
const crlStore = "/DSS << /CRLs [7 0 R] >>";

function appendRevision(pdf: Buffer, objects: [number, string][], size: number): Buffer {
  const prev = /startxref\s+(\d+)\s+%%EOF\s*$/.exec(pdf.toString("latin1"))![1];
  let body = "";
  let xref = "xref\n";
  for (const [num, obj] of objects) {
    xref += `${num} 1\n${String(pdf.length + body.length).padStart(10, "0")} 00000 n \n`;
    body += `${num} 0 obj\n${obj}\nendobj\n`;
  }
  const trailer = `trailer\n<< /Size ${size} /Root 1 0 R /Prev ${prev} >>\nstartxref\n${pdf.length + body.length}\n%%EOF\n`;
  return Buffer.concat([pdf, Buffer.from(body + xref + trailer, "latin1")]);
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    console.log("SKIP issue-6631: this test uses the Windows EU Trusted List verifier");
    return;
  }
  const root = makeCert({ name: "Test Root", isCa: true });
  const ca = makeCert({ name: "Test CA", issuer: root, isCa: true });
  const signer = makeCert({ name: "Test Signer", issuer: ca });
  const tsaCa = makeCert({ name: "Test Timestamp CA", issuer: root, isCa: true });
  const tsa = makeCert({ name: "Test TSA", issuer: tsaCa, isTsa: true });
  const appdata = writeAppdata("issue-6631-appdata", "RestoreSession = false\nCheckForUpdates = false\n");
  writeEutlCache(appdata, [
    { cert: ca, granted: [{ from: days(-100) }] },
    { cert: tsaCa, kind: "TSA", granted: [{ from: days(-100) }] },
  ]);
  const basePath = tmpPath("issue-6631-signed.pdf");
  const pageContent = "0 0 100 100 re S";
  writeSignedPdf(basePath, {
    signer,
    extraCerts: [ca],
    pageContent,
    timestamp: { tsa, chain: [tsa, tsaCa], time: new Date() },
  });
  const base = readFileSync(basePath);
  const crl = makeCrl({ issuer: ca });
  const crlStream = `<< /Length ${crl.length} >>\nstream\n${crl.toString("latin1")}\nendstream`;
  const lt = appendRevision(
    base,
    [
      [1, `<< ${catalog} ${form} ${crlStore} >>`],
      [7, crlStream],
    ],
    8,
  );
  const dssAndEdit = appendRevision(
    base,
    [
      [1, `<< ${catalog} ${form} ${crlStore} >>`],
      [6, "<< /Length 0 >>\nstream\n\nendstream"],
      [7, crlStream],
    ],
    8,
  );
  const indirectDss = appendRevision(
    lt,
    [
      [1, `<< ${catalog} ${form} /DSS 8 0 R >>`],
      [8, "<< /CRLs [7 0 R] >>"],
    ],
    9,
  );
  const updatedDss = appendRevision(
    indirectDss,
    [
      [8, "<< /CRLs [7 0 R 9 0 R] >>"],
      [9, crlStream],
    ],
    10,
  );

  const placeholder = "0".repeat(16000);
  const initialRange = "0 0000000000 0000000000 0000000000";
  const withTimestamp = (range: string, contents: string, changePage: boolean) => {
    const objects: [number, string][] = [
      [1, `<< ${catalog} /AcroForm << /SigFlags 3 /Fields [4 0 R 8 0 R] >> ${crlStore} >>`],
    ];
    if (changePage) {
      objects.push([6, "<< /Length 0 >>\nstream\n\nendstream"]);
    }
    objects.push(
      [8, "<< /Type /Annot /Subtype /Widget /FT /Sig /T (Timestamp) /Rect [0 0 0 0] /F 3 /P 3 0 R /V 9 0 R >>"],
      [
        9,
        `<< /Type /DocTimeStamp /Filter /Adobe.PPKLite /SubFilter /ETSI.RFC3161 /ByteRange [${range}] /Contents <${contents}> >>`,
      ],
    );
    return appendRevision(lt, objects, 10);
  };
  const timestamped = (changePage: boolean) => {
    const draft = withTimestamp(initialRange, placeholder, changePage);
    const at = draft.indexOf(`<${placeholder}>`, lt.length);
    const after = at + placeholder.length + 2;
    const range = `0 ${[at, after, draft.length - after].map((n) => String(n).padStart(10, "0")).join(" ")}`;
    const sized = withTimestamp(range, placeholder, changePage);
    const stamped = Buffer.concat([sized.subarray(0, at), sized.subarray(after)]);
    const token = makeTimestampToken(tsa, [tsa, tsaCa], createHash("sha256").update(stamped).digest(), new Date());
    if (token.length * 2 > placeholder.length) throw new Error("Timestamp exceeds the placeholder");
    return withTimestamp(range, token.toString("hex").padEnd(placeholder.length, "0"), changePage);
  };

  for (const [name, pdf, valid] of [
    ["dss", lt, true],
    ["updated-dss", updatedDss, true],
    ["dss-and-page-edit", dssAndEdit, false],
    ["timestamp", timestamped(false), true],
    ["timestamp-and-page-edit", timestamped(true), false],
  ] as const) {
    const path = tmpPath(`issue-6631-${name}.pdf`);
    writeFileSync(path, pdf);
    const res = await withControlledSumatra(
      EXE,
      (client) =>
        pollUntil(
          () => client.request(ControlCommand.TestDocumentSignatures),
          ([code]) => code !== 2,
        ),
      ["-appdata", appdata, path],
    );
    const expected = valid ? "Status: Valid signature." : "Status: Validity unknown: the document was changed";
    const [signerText, timestampText] = String(res[1]).split("\n\n");
    if (res[0] !== 0 || !signerText?.includes(expected)) {
      throw new Error(`${name}: expected ${expected}\n${res[1]}`);
    }
    if (name.startsWith("timestamp") && !timestampText?.includes("Status: Valid document timestamp.")) {
      throw new Error(`${name}: expected a valid timestamp independent of the signer verdict\n${res[1]}`);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
