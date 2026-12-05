// Runs the real Win32 crash handler with a local crash collector and upload server.
import assert from "node:assert/strict";
import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_WIN } from "./host.ts";
import { pollUntil, ROOT, runStandalone, tmpPath, USE_NG } from "./util.ts";
import { clickAt, killAndWait, launchControlled } from "./win-automation.ts";
import {
  enumWindows,
  findChildWindow,
  getClientRect,
  getWindowText,
  postMessage,
  sendMessage,
  WM_CLOSE,
} from "./winapi.ts";

const CRASH_PORT = 9321;
const CRASH_ID = "test-crash-attachments";
const TITLE = "SumatraPDF crashed";
const LVM_GETITEMCOUNT = 0x1004;
const LVM_GETITEMSTATE = 0x102c;
const STATE_IMAGE_MASK = 0xf000;
const UNCHECKED = 0x1000;
const CHECKED = 0x2000;

function crashDialog(): number {
  let dialog = 0;
  enumWindows((hwnd) => {
    if (getWindowText(hwnd) === TITLE && findChildWindow(hwnd, "SysListView32")) {
      dialog = hwnd;
      return false;
    }
    return true;
  });
  return dialog;
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) {
    console.log("SKIP ad-hoc-crash-files: requires the original Windows debug build");
    return;
  }
  assert.equal(crashDialog(), 0, "A crash attachment dialog is already open");
  const uploaded: Array<{ name: string | null; group: string | null; body: Buffer }> = [];
  let crashUploads = 0;
  let acceptCrash = true;
  const server = Bun.serve({
    hostname: "127.0.0.1",
    port: CRASH_PORT,
    async fetch(req) {
      const url = new URL(req.url);
      if (req.method === "POST" && url.pathname === "/app/sumatrapdf/uploadminidump") {
        const body = Buffer.from(await req.arrayBuffer());
        assert.equal(body.toString("ascii", 0, 4), "MDMP");
        crashUploads++;
        return acceptCrash ? new Response(CRASH_ID + "\n") : new Response("Upload failed", { status: 500 });
      }
      if (req.method === "POST" && url.pathname === "/api/upload") {
        assert.equal(req.headers.get("authorization"), "Bearer local-crash-files-test");
        uploaded.push({
          name: url.searchParams.get("name"),
          group: req.headers.get("x-group-id"),
          body: Buffer.from(await req.arrayBuffer()),
        });
        return new Response("uploadId: crash-files-test\n");
      }
      return new Response(null, { status: 404 });
    },
  });

  const dir = tmpPath("crash-files");
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), "CheckForUpdates = false\nUiLanguage = en\n");
  const pdfA = join(ROOT, "tests", "issue-2423.pdf");
  const pdfB = join(ROOT, "tests", "issue-1189.pdf");
  async function crash(files: string[]): Promise<void> {
    const { proc, client } = await launchControlled([
      "-appdata",
      dir,
      "-lang",
      "en",
      "-sendmeafile-url",
      server.url.origin,
      "-sendmeafile-api-key",
      "local-crash-files-test",
      ...files,
    ]);
    try {
      if (files.length > 0) {
        await client.waitForRenderIdle();
      }
      client.crashMe();
      await pollUntil(
        () => proc.exitCode,
        (code) => code !== null,
        {
          timeoutMs: 20000,
          error: "SumatraPDF did not exit after the test crash",
        },
      );
      assert.equal(proc.exitCode, 1);
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
  const dialogReady = () => pollUntil(crashDialog, Boolean, { error: "The crash attachment dialog did not appear" });

  try {
    await crash([pdfA, pdfB]);
    const dialog = await dialogReady();
    const list = findChildWindow(dialog, "SysListView32");
    assert.equal(Number(sendMessage(list, LVM_GETITEMCOUNT, 0, 0)), 2);
    const checked = (row: number) => Number(sendMessage(list, LVM_GETITEMSTATE, row, STATE_IMAGE_MASK));
    assert.deepEqual([checked(0), checked(1)], [UNCHECKED, UNCHECKED]);
    const rect = getClientRect(dialog);
    const clickUpload = () => clickAt(dialog, rect.right - 45, rect.bottom - 26);
    await clickUpload();
    assert.equal(uploaded.length, 0, "Upload is disabled without a selection");
    await clickAt(list, 10, 8);
    assert.deepEqual([checked(0), checked(1)], [CHECKED, UNCHECKED]);
    await clickUpload();
    await pollUntil(
      () => uploaded.length,
      (count) => count === 2,
      { error: "The selected file was not uploaded" },
    );
    await pollUntil(crashDialog, (hwnd) => !hwnd, { error: "The completed upload dialog stayed open" });
    assert.equal(uploaded[0]!.name, `crash-${CRASH_ID}.dmp`);
    assert.equal(uploaded[0]!.body.toString("ascii", 0, 4), "MDMP");
    assert.equal(uploaded[1]!.name, "issue-1189.pdf");
    assert.deepEqual(uploaded[1]!.body, readFileSync(pdfB));
    assert.match(uploaded[0]!.group ?? "", /^[0-9]{8}$/);
    assert.equal(uploaded[1]!.group, uploaded[0]!.group);

    await crash([pdfA]);
    postMessage(await dialogReady(), WM_CLOSE, 0, 0);
    await pollUntil(crashDialog, (hwnd) => !hwnd);
    assert.equal(uploaded.length, 2, "Cancel sent attachments");

    await crash([]);
    assert.equal(crashDialog(), 0, "A crash without open files showed the attachment dialog");
    acceptCrash = false;
    await crash([pdfA]);
    assert.equal(crashDialog(), 0, "A failed crash report showed the attachment dialog");
    assert.equal(crashUploads, 4);
    assert.equal(uploaded.length, 2);
  } finally {
    const dialog = crashDialog();
    if (dialog) {
      postMessage(dialog, WM_CLOSE, 0, 0);
    }
    server.stop(true);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
