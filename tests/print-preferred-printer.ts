// Exercise the exact DEVNAMES / DEVMODE pair handed to the classic dialog.
// Stop at initialization so no print jobs or system settings are changed.
import { strict as assert } from "node:assert";
import { existsSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host.ts";
import { makeBlankPdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchSumatra } from "./win-automation.ts";

async function printerFor(preferred: string) {
  const dir = writeAppdata(
    "print-preferred",
    "PrinterUI = classic\nPrinterDefaults [\n PrinterName = " + preferred + "\n]",
  );
  const pdf = join(dir, "test.pdf");
  writeFileSync(pdf, makeBlankPdf(), "latin1");
  const path = join(dir, "print.log");
  const proc = launchSumatra(["-appdata", dir, "-log-to-file", path, "-print-dialog", pdf]);
  try {
    const line = await pollUntil(
      () =>
        (existsSync(path) ? readFileSync(path, "utf8") : "")
          .split("\n")
          .find((l) => l.includes("PrintCurrentFile: PrintDlgEx start")),
      (l) => !!l,
      { error: "classic print dialog did not start" },
    );
    const name = /printer='(.*)'/.exec(line!)?.[1];
    assert.ok(name, line);
    return name;
  } finally {
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const ps = Bun.spawnSync({
    cmd: [
      "powershell",
      "-NoProfile",
      "-Command",
      "[Console]::OutputEncoding = [Text.Encoding]::UTF8; Get-CimInstance Win32_Printer | Where-Object Local | Select-Object Name,Default | ConvertTo-Json -Compress",
    ],
    stdout: "pipe",
  });
  const result = ps.stdout.toString().trim();
  const printers: { Name: string; Default: boolean }[] = result ? [JSON.parse(result)].flat() : [];
  const def = printers.find((p) => p.Default);
  const preferred =
    printers.find((p) => !p.Default && /PDF|XPS/i.test(p.Name)) ?? printers.find((p) => /PDF|XPS/i.test(p.Name));
  if (!def || !preferred) {
    console.log("  skipped: requires a local default printer and a PDF or XPS printer");
    return;
  }
  assert.equal(await printerFor(preferred.Name), preferred.Name);
  assert.equal(await printerFor("SumatraPDF nonexistent test printer"), def.Name);
  assert.equal(await printerFor(""), def.Name);
}

if (import.meta.main) await runStandalone(testit);
