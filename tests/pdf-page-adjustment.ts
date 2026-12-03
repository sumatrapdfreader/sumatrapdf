import { existsSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { assemblePdf, EXE, loadPng, pngPixel, pollUntil, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { pressEnter } from "./win-automation.ts";
import {
  enumWindows,
  findChildWindow,
  getWindowPid,
  getWindowText,
  isWindowVisible,
  sendText,
  VK_RETURN,
} from "./winapi.ts";

function stream(commands: string, attrs = "") {
  return `<< ${attrs} /Length ${commands.length} >>\nstream\n${commands}\nendstream`;
}

function adjustmentPdf() {
  const lines = Array.from({ length: 10 }, (_, i) => `25 ${55 + 12 * i} 145 2 re f`).join("\n");
  return assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /AcroForm << /Fields [8 0 R] >> /Outlines 11 0 R /Names << /Dests << /Names [(Focus) << /D [3 0 R /XYZ 45 190 null] >>] >> >> >>",
    "<< /Type /Pages /Count 4 /Kids [3 0 R 4 0 R 5 0 R 15 0 R] /MediaBox [0 0 200 300] >>",
    "<< /Type /Page /Parent 2 0 R /Contents 6 0 R /Annots [7 0 R 8 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /Contents 9 0 R /Annots [10 0 R 16 0 R] >>",
    "<< /Type /Page /Parent 2 0 R /Contents 13 0 R >>",
    stream("1 0 0 rg 30 175 35 25 re f 1 1 0 rg 120 190 45 45 re f"),
    "<< /Type /Annot /Subtype /Link /Rect [30 175 65 200] /Border [0 0 0] /Dest [4 0 R /Fit] >>",
    "<< /Type /Annot /Subtype /Widget /FT /Btn /Ff 65536 /T (Button) /Rect [103 55 163 75] /AP << /N 14 0 R >> /F 4 >>",
    stream("0 0 1 rg 50 50 30 50 re f"),
    "<< /Type /Annot /Subtype /Link /Rect [50 50 80 100] /Border [0 0 0] /A << /S /GoTo /D [3 0 R /XYZ 45 190 null] >> >>",
    "<< /Type /Outlines /First 12 0 R /Last 12 0 R /Count 1 >>",
    "<< /Title (Adjusted page) /Parent 11 0 R /Dest [3 0 R /XYZ 45 190 null] >>",
    stream(`q 0.994522 0.104528 -0.104528 0.994522 25 0 cm 0 g\n${lines}\nQ`),
    stream("0 1 0 rg 0 0 60 20 re f", "/Type /XObject /Subtype /Form /BBox [0 0 60 20] /Resources << >>"),
    "<< /Type /Page /Parent 2 0 R /MediaBox [-50 -50 250 350] /CropBox [40 22 198 285] /Rotate 90 /UserUnit 2 /Contents 6 0 R >>",
    "<< /Type /Annot /Subtype /Link /Rect [20 110 40 170] /Border [0 0 0] /Dest (Focus) >>",
  ]);
}

async function request(client: ControlClient, cmd: ControlCommand, args: (string | number)[]) {
  const [code, output] = await client.request(cmd, args);
  if (code !== 0) {
    throw new Error(`${ControlCommand[cmd]} failed: ${output}`);
  }
  return String(output ?? "");
}

function assertCoords(actual: number[], expected: number[]) {
  if (actual.length !== expected.length || actual.some((value, i) => Math.abs(value - expected[i]) > 0.03)) {
    throw new Error(`Expected [${expected}], got [${actual}]`);
  }
}

function comparePreviews(before: string, after: string, minGreen: number) {
  const expected = loadPng(before);
  const actual = loadPng(after);
  if (expected.w !== actual.w || expected.h !== actual.h) {
    throw new Error(`Expected a ${expected.w}×${expected.h} page, got ${actual.w}×${actual.h}`);
  }
  let different = 0;
  let green = 0;
  for (let y = 0; y < expected.h; y++) {
    for (let x = 0; x < expected.w; x++) {
      const a = pngPixel(expected, x, y);
      const b = pngPixel(actual, x, y);
      if (a.some((channel, i) => Math.abs(channel - b[i]) > 60)) {
        different++;
      }
      if (b[0] < 20 && b[1] > 220 && b[2] < 20) {
        green++;
      }
    }
  }
  if (different > expected.w * expected.h * 0.01 || green < minGreen) {
    throw new Error(`Preview and saved page differ at ${different} pixels or the green widget is absent (${green})`);
  }
}

async function checkDialog(client: ControlClient, pid: number, output: string) {
  await request(client, ControlCommand.TestInvokeCommand, ["CmdAdjustPdfPages"]);
  if (USE_NG) {
    const window = "pdfadjustpages";
    const layout = () => request(client, ControlCommand.TestToolWindow, ["layout", window]);
    await pollUntil(layout, (tree) => tree.includes("Detect Skew") && tree.includes("Save PDF"), {
      error: "Adjust PDF Pages controls did not appear",
    });
    for (const digit of "90") {
      await request(client, ControlCommand.TestToolWindow, ["input", window, "char", digit.charCodeAt(0)]);
    }
    const button = await pollUntil(
      async () =>
        (await layout()).split("\n").find((line) => line.includes("label='Save PDF'") && !line.includes("disabled=1")),
      Boolean,
      { error: "Adjust PDF Pages controls did not appear" },
    );
    const rect = /rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(button ?? "");
    if (!rect) {
      throw new Error(`Save PDF button has no bounds: ${button}`);
    }
    const [, x, y, w, h] = rect.map(Number);
    await request(client, ControlCommand.TestToolWindow, [
      "input",
      window,
      "click",
      x! + Math.floor(w! / 2),
      y! + Math.floor(h! / 2),
    ]);
    await pollUntil(() => existsSync(output), Boolean, { error: "The dialog did not save the adjusted PDF" });
    const links = await request(client, ControlCommand.TestPageLinks, [output, 1]);
    const coords = /src=([\d.,-]+)/.exec(links)?.[1]?.split(",").map(Number) ?? [];
    assertCoords(coords, [175, 30, 25, 35]);
    return;
  }
  await pollUntil(
    () => {
      let found = false;
      enumWindows((hwnd) => {
        found = getWindowPid(hwnd) === pid && isWindowVisible(hwnd) && getWindowText(hwnd) === "Adjust PDF Pages";
        return !found;
      });
      return found;
    },
    Boolean,
    { error: "Adjust PDF Pages window did not appear" },
  );
}

async function applyMergeAdjustment(client: ControlClient, pid: number) {
  const tool = ControlCommand.TestToolWindow;
  const merge = (action: string, arg = "", n = 0) => request(client, ControlCommand.TestMergePdf, [action, arg, n]);
  await merge("adjustdialog", "0,4");
  if (USE_NG) {
    const window = "mergepdf";
    await pollUntil(
      () => request(client, tool, ["layout", window]),
      (layout) => layout.includes("Adjust Selected Pages") && layout.includes("Detect Skew"),
    );
    for (const digit of "15") {
      await request(client, tool, ["input", window, "char", digit.charCodeAt(0)]);
    }
    await request(client, tool, ["input", window, "key", VK_RETURN]);
  } else {
    const dlg = await pollUntil(() => {
      let dialog = 0;
      enumWindows((hwnd) => {
        if (getWindowPid(hwnd) === pid && isWindowVisible(hwnd) && getWindowText(hwnd) === "Adjust Selected Pages") {
          dialog = hwnd;
        }
        return !dialog;
      });
      return dialog;
    }, Boolean);
    const edit = findChildWindow(dlg, "Edit");
    if (!edit) {
      throw new Error("The Merge PDF adjustment dialog has no angle field");
    }
    sendText(edit, "15");
    await pressEnter(edit);
  }
  await pollUntil(
    () => merge(""),
    (state) => state.includes("0:1@15s") && state.includes("1:1@15s"),
    { error: (state) => `The selected pages did not get the adjustment: ${state}` },
  );
}

export async function testit(): Promise<void> {
  const src = tmpPath("pdf-page-adjustment.pdf");
  const quarter = tmpPath("pdf-page-adjustment-quarter.pdf");
  const angled = tmpPath("pdf-page-adjustment-angled.pdf");
  const trim = tmpPath("pdf-page-adjustment-trim.pdf");
  const preview = tmpPath("pdf-page-adjustment-preview.png");
  const croppedPreview = tmpPath("pdf-page-adjustment-crop-preview.png");
  const actual = tmpPath("pdf-page-adjustment-actual.png");
  const savedByDialog = tmpPath("pdf-page-adjustment.1.pdf");
  const imported = tmpPath("pdf-page-adjustment-imported.pdf");
  const merged = tmpPath("pdf-page-adjustment-merged.pdf");
  const allMerged = tmpPath("pdf-page-adjustment-merged-all.pdf");
  const mergePreview = tmpPath("pdf-page-adjustment-merge-preview.png");
  const fixture = adjustmentPdf();
  writeFileSync(src, fixture);
  writeFileSync(imported, fixture);
  const adjust = ControlCommand.TestPdfAdjustment;
  try {
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        const skew = Number(await request(client, adjust, ["detect", 3]));
        if (Math.abs(skew - 6) > 0.6) {
          throw new Error(`Expected +6° deskew on page 3, found ${skew}°`);
        }
        await request(client, adjust, ["save", "1", "90", 0, 0, quarter]);
        const quarterLinks = await request(client, ControlCommand.TestPageLinks, [quarter, 1]);
        const quarterRect = /src=([\d.,-]+)/.exec(quarterLinks)?.[1];
        assertCoords(quarterRect?.split(",").map(Number) ?? [], [175, 30, 25, 35]);

        await request(client, adjust, ["save", "1", "15", 1, 0, angled]);
        const incoming = await request(client, ControlCommand.TestPageLinks, [angled, 2]);
        const destinations = Array.from(incoming.matchAll(/dest=([\d.,-]+)/g), (match) =>
          match[1]!.split(",").map(Number),
        );
        if (destinations.length !== 2) {
          throw new Error(`Expected one direct and one named destination: ${incoming}`);
        }
        const angle = Math.PI / 12;
        const expected = [155 * Math.cos(angle) + 190 * Math.sin(angle), 155 * Math.sin(angle) + 110 * Math.cos(angle)];
        for (const dest of destinations) {
          assertCoords(dest.slice(0, 2), expected);
        }
        if (!incoming.includes("page=1 src=50,200,30,50")) {
          throw new Error(`The unselected page or its link changed: ${incoming}`);
        }
        const outline = await request(client, ControlCommand.TestGetToc, [angled]);
        if (!outline.includes("Adjusted page|page=1")) {
          throw new Error(`The bookmark was lost: ${outline}`);
        }

        await request(client, adjust, ["preview", "1", "15", 1, 1, preview]);
        await request(client, adjust, ["preview", "4", "15", 1, 1, croppedPreview]);
        await request(client, adjust, ["save", "1,3-4", "15", 1, 1, trim]);
        const [code] = await client.request(adjust, ["save", "1", "90", 0, 0, src]);
        if (code === 0 || readFileSync(src, "latin1") !== fixture) {
          throw new Error("Page adjustment overwrote the source PDF");
        }
        await checkDialog(client, proc.pid, savedByDialog);
      },
      [src],
    );
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        await request(client, adjust, ["preview", "1", "0", 0, 0, actual]);
        comparePreviews(preview, actual, 200);
        await request(client, adjust, ["preview", "4", "0", 0, 0, actual]);
        comparePreviews(croppedPreview, actual, 0);
        const boxes = await request(client, ControlCommand.TestPageBoxes, [1]);
        if (!boxes.includes("crop=")) {
          throw new Error(`Corner trimming failed to set the page bounds: ${boxes}`);
        }
      },
      [trim],
    );
    await withControlledSumatra(
      EXE,
      async (client, proc) => {
        await client.waitForRenderIdle();
        await request(client, adjust, ["preview", "1", "15", 0, 0, mergePreview]);
        const merge = (action: string, arg = "", n = 0) =>
          request(client, ControlCommand.TestMergePdf, [action, arg, n]);
        await merge("open");
        const added = await merge("add", imported, 4);
        if (!added.includes("added=1")) {
          throw new Error(`The second source was not added: ${added}`);
        }
        await applyMergeAdjustment(client, proc.pid);
        const undone = await merge("undo");
        if (undone.includes("@15")) {
          throw new Error(`Undo kept the staged adjustment: ${undone}`);
        }
        const redone = await merge("redo");
        if (!redone.includes("0:1@15s") || !redone.includes("1:1@15s")) {
          throw new Error(`Redo did not restore the staged adjustment: ${redone}`);
        }
        await merge("rotate", "0,4", 90);
        await merge("rotate", "0,4", -90);
        await merge("move", "0,4", 8);
        const saved = await merge("saveselected", merged);
        if (!saved.includes("saved=1")) {
          throw new Error(`Merge PDF did not save the selected pages: ${saved}`);
        }
        const all = await merge("saveas", allMerged);
        if (!all.includes("saved=1")) {
          throw new Error(`Merge PDF did not save all pages: ${all}`);
        }
        const links = await request(client, ControlCommand.TestPageLinks, [allMerged, 1]);
        const angle = Math.PI / 12;
        const expected = [45 * Math.cos(angle) + 190 * Math.sin(angle), 45 * Math.sin(angle) + 110 * Math.cos(angle)];
        const destinations = Array.from(links.matchAll(/page=7 .*?dest=([\d.,-]+)/g), (match) =>
          match[1]!.split(",").map(Number),
        );
        if (destinations.length !== 2) {
          throw new Error(`The links no longer point to the moved page: ${links}`);
        }
        for (const dest of destinations) {
          assertCoords(dest.slice(0, 2), expected);
        }
        if (USE_NG) {
          await client.waitForRenderIdle();
          await merge("open");
          await merge("adjustdialog", "0");
          await pollUntil(
            () => request(client, ControlCommand.TestToolWindow, ["layout", "mergepdf"]),
            (layout) => layout.includes("Adjust Selected Pages"),
          );
          await merge("close");
          await client.waitForRenderIdle();
        }
      },
      [src],
    );
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        for (const page of ["1", "2"]) {
          await request(client, adjust, ["preview", page, "0", 0, 0, actual]);
          comparePreviews(mergePreview, actual, 200);
        }
      },
      [merged],
    );
  } finally {
    for (const path of [
      src,
      quarter,
      angled,
      trim,
      preview,
      croppedPreview,
      actual,
      savedByDialog,
      imported,
      merged,
      allMerged,
      mergePreview,
    ]) {
      rmSync(path, { force: true });
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
