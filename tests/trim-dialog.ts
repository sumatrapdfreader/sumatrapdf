// View > Trim > Trim Headers and Footers Manually... (CmdTrimHeadersFootersDialog).
// Drives the dialog through the TestTrimDialog control command: it opens at the
// suggestion (4 samples), Clear zeroes it, Suggest brings it back, OK applies
// the trim to every page (zoom unchanged), Cancel leaves the layout alone, and
// Clear + OK gives whole pages again.
// Run: bun tests/trim-dialog.ts [--no-build] [-ng]

import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { buildTrimPdf, parseBoxes } from "./trim-top-bottom.ts";
import { cmdId, runStandalone, SLOW_BUILD_FACTOR, tmpPath } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";

const kTag = "trim-dialog";

function check(cond: boolean, msg: string): void {
  if (!cond) {
    throw new Error(`${kTag}: ${msg}`);
  }
}

export async function testit(): Promise<void> {
  const dir = tmpPath(kTag);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const pdf = join(dir, "doc.pdf");
  writeFileSync(pdf, buildTrimPdf());
  const appdata = join(dir, "appdata");
  mkdirSync(appdata, { recursive: true });

  const { proc, client, frame } = await launchControlled([
    "-appdata",
    appdata,
    "-view",
    "continuous",
    "-zoom",
    "70",
    pdf,
  ]);
  const dog = setTimeout(() => {
    console.error(`${kTag}: hard timeout`);
    proc.kill();
    process.exit(1);
  }, 90000 * SLOW_BUILD_FACTOR);
  try {
    await client.waitForRenderIdle();
    await client.setNotificationsEnabled(false);
    const boxesRaw = async () => String((await client.request(ControlCommand.TestTrim, ["boxes"]))[1] ?? "");
    const dlg = async (op: string, a = "", b = "") =>
      String((await client.request(ControlCommand.TestTrimDialog, [op, a, b]))[1] ?? "");
    const num = (s: string, k: string) => Number(new RegExp(k + "=([-0-9.e]+)").exec(s)![1]);
    const waitOpen = async (open: number) => {
      const deadline = Date.now() + 10000 * SLOW_BUILD_FACTOR;
      while (Date.now() < deadline) {
        if ((await dlg("state")).includes(`open=${open}`)) {
          return;
        }
        await Bun.sleep(100);
      }
      throw new Error(`${kTag}: dialog open=${open} never: ${await dlg("state")}`);
    };
    const openDialog = async () => {
      sendCommand(frame, cmdId("CmdTrimHeadersFootersDialog"));
      await waitOpen(1);
      await Bun.sleep(300);
    };
    const settle = async () => {
      await client.waitForRenderIdle();
      await Bun.sleep(300);
    };

    const b0 = await boxesRaw();
    const p0 = parseBoxes(b0).find((b) => b.page === 4)!;
    check(p0.layout[3] === p0.media[3], "baseline: layout is not the whole page");

    await openDialog();
    let st = await dlg("state");
    check(num(st, "top") > 0 && num(st, "bottom") > 0 && num(st, "samples") === 4, `no suggestion at open: ${st}`);
    await dlg("clear");
    st = await dlg("state");
    check(num(st, "top") === 0 && num(st, "bottom") === 0, `clear did not zero: ${st}`);
    await dlg("suggest");
    st = await dlg("state");
    const top = num(st, "top");
    const bottom = num(st, "bottom");
    check(top > 0 && bottom > 0, `suggest gave nothing: ${st}`);
    await dlg("ok");
    await waitOpen(0);
    await settle();
    const b1 = await boxesRaw();
    const p1 = parseBoxes(b1).find((b) => b.page === 4)!;
    check(
      Math.abs(p1.layout[3] - p1.media[3] * (1 - top - bottom)) < 1.5,
      `OK: page 4 layout ${p1.layout[3]} != media ${p1.media[3]} * (1 - ${top} - ${bottom})`,
    );
    check(p1.zoom === p0.zoom, "OK changed the zoom");

    // Cancel leaves the manual trim as it was
    await openDialog();
    st = await dlg("state");
    check(Math.abs(num(st, "top") - top) < 1e-6, `reopen does not start from the manual trim: ${st}`);
    await dlg("set", "0.3", "0.3");
    await dlg("cancel");
    await waitOpen(0);
    await settle();
    check((await boxesRaw()) === b1, "Cancel changed the layout");

    // Clear + OK: whole pages
    await openDialog();
    await dlg("clear");
    await dlg("ok");
    await waitOpen(0);
    await settle();
    check((await boxesRaw()) === b0, "Clear + OK did not restore whole pages");
    console.log(`${kTag}: OK`);
  } finally {
    clearTimeout(dog);
    client.close();
    await killAndWait(proc);
    rmSync(dir, { recursive: true, force: true });
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
