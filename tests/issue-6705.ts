// #6705: Alt + the underlined letter of a menu bar title.
//
// Translations used keys of their own script (Ф in Файл, Arabic letters),
// which a Latin keyboard can't type, and some Arabic and Kurdish titles end
// in "&", which with the English key added made "(" the key: "ملف&(&F)".
// Every title now has an ASCII letter as its key, its own or the English
// title's in parentheses, and Alt + that letter opens it.
//
// Orig also left the underlines of the menu bar used with tabs on for good
// after the first Alt press; a native menu bar hides them again.
//
// Run: bun tests/issue-6705.ts [-ng] [--no-build]

import { dlopen, FFIType, ptr } from "bun:ffi";
import { join } from "node:path";
import { type ControlClient, ControlCommand } from "./control.ts";
import { IS_MAC, IS_WIN } from "./host.ts";
import { pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import {
  findChildByClass,
  killAndWait,
  launchControlled,
  openContextMenu,
  waitForContextMenu,
} from "./win-automation.ts";
import { getMenuItemText, getPopupMenuHandle, getSubMenu, getWindowRect, postMessage, sendMessage } from "./winapi.ts";

const name = "issue-6705";
const PDF = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
const LANGS = ["ru", "ar", "ku", "fa", "hi", "el", "he", "ta", "ml", "ne", "th", "pa", "si", "my"];
const BASE = "CheckForUpdates = false\nRestoreSession = false\nShowMenubar = true\n";

const VK_MENU = 0x12;
const kModAlt = 4;
const WM_SYSKEYDOWN = 0x0104;
const WM_SYSCOMMAND = 0x0112;
const SC_KEYMENU = 0xf100;
const WM_ACTIVATE = 0x0006;
const WM_QUERYUISTATE = 0x0129;
const UISF_HIDEACCEL = 2;
const WM_KEYDOWN = 0x0100;
const VK_ESCAPE = 0x1b;

const u32 = IS_WIN
  ? dlopen("user32.dll", {
      GetMenu: { args: [FFIType.ptr], returns: FFIType.u64 },
      GetMenuItemCount: { args: [FFIType.u64], returns: FFIType.i32 },
      GetMenuStringW: {
        args: [FFIType.u64, FFIType.u32, FFIType.ptr, FFIType.i32, FFIType.u32],
        returns: FFIType.i32,
      },
    })
  : null;

// the menu bar titles of a native menu bar, with their '&'
function nativeTitles(menu: bigint): string[] {
  const out: string[] = [];
  const n = u32!.symbols.GetMenuItemCount(menu);
  for (let i = 0; i < n; i++) {
    const buf = new Uint16Array(256);
    const len = u32!.symbols.GetMenuStringW(menu, i, ptr(buf), 256, 0x400);
    out.push(Buffer.from(buf.buffer, 0, len * 2).toString("utf16le"));
  }
  return out;
}

// The parenthesized text in these labels is part of the translation (#6735).
async function checkHebrewMenus(frame: number, pid: number, menu: bigint, titles: string[], fails: string[]) {
  const settings = titles.findIndex((t) => t.includes("\u200e(&S)\u200e"));
  const sub = getSubMenu(menu, settings);
  if (!sub || !nativeTitles(sub).some((t) => t.includes("\u200e(Change Language)\u200e..."))) {
    fails.push("he: missing direction marks around Change Language");
  }
  const canvas = findChildByClass(frame, "SUMATRA_PDF_CANVAS");
  const r = getWindowRect(canvas);
  openContextMenu(canvas, Math.floor((r.left + r.right) / 2), Math.floor((r.top + r.bottom) / 2));
  const popup = await waitForContextMenu(3000, pid);
  if (!popup) {
    fails.push("he: no canvas context menu");
    return;
  }
  const labels = nativeTitles(getPopupMenuHandle(popup));
  postMessage(popup, WM_KEYDOWN, VK_ESCAPE, 0);
  if (!labels.some((t) => t.includes("\u200e(OCR)\u200e"))) {
    fails.push("he: missing direction marks around OCR");
  }
}

// what is wrong with the keys of these titles, "" if nothing
function badKeys(titles: string[]): string {
  const keys: string[] = [];
  for (const t of titles) {
    const m = /&([^&])/.exec(t.replace(/&&/g, ""));
    if (!m || !/[A-Za-z]/.test(m[1]!)) {
      return `'${t}' has no ASCII letter as its key`;
    }
    keys.push(m[1]!.toLowerCase());
  }
  return new Set(keys).size === keys.length ? "" : `keys repeat: ${keys.join(" ")}`;
}

async function uiState(client: ControlClient): Promise<string> {
  return String((await client.request(ControlCommand.TestUiState, []))[1] ?? "");
}

async function input(client: ControlClient, args: (string | number)[]): Promise<void> {
  const res = String((await client.request(ControlCommand.TestInput, args))[1] ?? "");
  if (!res.startsWith("OK")) {
    throw new Error(`${name}: input ${JSON.stringify(args)}: ${res}`);
  }
}

// ng: Alt + F opens the first menu, Alt + E the second (Edit, for a PDF), Alt + V the third
async function checkNgKeys(lang: string, fails: string[]): Promise<void> {
  const dir = writeAppdata(`${name}-${lang}`, `UiLanguage = ${lang}\n${BASE}`);
  const { proc, client } = await launchControlled(["-appdata", dir, PDF]);
  try {
    await client.waitForRenderIdle();
    for (const [key, idx] of [
      ["F", 0],
      ["E", 1],
      ["V", 2],
    ] as const) {
      await input(client, ["key", key.charCodeAt(0), kModAlt]);
      try {
        await pollUntil(
          () => uiState(client),
          (s) => new RegExp(`\\bmenu=${idx}\\b`).test(s),
          { timeoutMs: 3000, error: (s) => `${lang}: Alt + ${key} didn't open menu ${idx}: ${s}` },
        );
      } catch (e) {
        fails.push(String((e as Error).message));
      }
      await input(client, ["key", VK_ESCAPE, 0]);
      await input(client, ["key", VK_ESCAPE, 0]);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

// orig: the native menu bar's titles, and Alt + F with tabs opens File
async function checkOrigKeys(lang: string, fails: string[]): Promise<void> {
  const dir = writeAppdata(`${name}-${lang}`, `UiLanguage = ${lang}\n${BASE}UseTabs = false\n`);
  const native = await launchControlled(["-appdata", dir, PDF]);
  try {
    await native.client.waitForRenderIdle();
    const menu = BigInt(u32!.symbols.GetMenu(native.frame as unknown as Parameters<typeof u32.symbols.GetMenu>[0]));
    const titles = nativeTitles(menu);
    if (lang === "he") await checkHebrewMenus(native.frame, native.proc.pid, menu, titles, fails);
    const bad = badKeys(titles);
    for (const title of titles) {
      // #6735: the opening parenthesis must start a separate font run.
      if (lang === "he") {
        if (/\(&[a-z]\)/i.test(title) && !/\u200e\(&[a-z]\)\u200e$/i.test(title)) {
          fails.push("he: missing direction marks around access key");
        }
      } else if (/(?<!\u200b)\(&[a-z]\)$/i.test(title)) fails.push(`${lang}: missing separator in '${title}'`);
      if (/\([a-z]\)\s*\(&[a-z]\)$/i.test(title.replace(/[\u200b\u200e]/g, "")))
        fails.push(`${lang}: two access keys in '${title}'`);
    }
    if (bad) {
      fails.push(`${lang}: ${bad}`);
    }
  } finally {
    native.client.close();
    await killAndWait(native.proc);
  }
  if (lang !== "ru" && lang !== "he") {
    return;
  }
  const tabsDir = writeAppdata(`${name}-${lang}-tabs`, `UiLanguage = ${lang}\n${BASE}ShowMenubarWithTabs = true\n`);
  const { proc, client, frame } = await launchControlled(["-appdata", tabsDir, PDF]);
  try {
    await client.waitForRenderIdle();
    // the cues come on with Alt...
    sendMessage(frame, WM_SYSKEYDOWN, VK_MENU, 0x20000000);
    const shown = Number(sendMessage(frame, WM_QUERYUISTATE, 0, 0));
    if (shown & UISF_HIDEACCEL) {
      fails.push("Alt didn't show the underlines of the menu bar with tabs");
    }
    // ...and go when the window does (Alt + Tab), not stay for good
    sendMessage(frame, WM_ACTIVATE, 0, 0);
    const hidden = Number(sendMessage(frame, WM_QUERYUISTATE, 0, 0));
    if (!(hidden & UISF_HIDEACCEL)) {
      fails.push("the underlines of the menu bar with tabs stayed after deactivation");
    }
    // Alt + F: the system command that carries the typed letter
    postMessage(frame, WM_SYSCOMMAND, SC_KEYMENU, "f".charCodeAt(0));
    const popup = await waitForContextMenu(3000, proc.pid);
    if (!popup) {
      fails.push(`${lang}: Alt + F opened no menu`);
    } else {
      const first = getMenuItemText(getPopupMenuHandle(popup), 0);
      if (first !== (lang === "he" ? "חלון חדש" : "Новое окно")) {
        fails.push(`${lang}: Alt + F opened a menu starting with '${first}', not File`);
      }
      postMessage(popup, WM_KEYDOWN, VK_ESCAPE, 0);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  if (IS_MAC) {
    console.log(`SKIP ${name}: the menu bar is the system's on macOS`);
    return;
  }
  const fails: string[] = [];
  for (const lang of USE_NG ? ["ru", "ar"] : LANGS) {
    if (USE_NG) {
      await checkNgKeys(lang, fails);
    } else {
      await checkOrigKeys(lang, fails);
    }
  }
  if (fails.length > 0) {
    throw new Error(`${name}:\n  ${fails.join("\n  ")}`);
  }
  console.log(`${name}: OK`);
}

if (import.meta.main) {
  await runStandalone(testit);
}
