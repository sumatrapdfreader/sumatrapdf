// Change language under live dialogs. Check the same windows and their contents,
// including a typed query, a selected match mode and the generated properties.
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { parseTranslations } from "../cmd/trans-dl.ts";
import { ControlCommand as C } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { cmdId, makeTextPdf, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";
import {
  CB_SETCURSEL,
  enumChildWindows,
  enumWindows,
  getClassName,
  getControlText,
  getWindowLong,
  getWindowPid,
  getWindowText,
  GWL_EXSTYLE,
  isWindowVisible,
  sendMessage,
  sendText,
} from "./winapi.ts";

function children(hwnd: number, cls: string) {
  const found: number[] = [];
  enumChildWindows(hwnd, (h) => {
    if (getClassName(h) === cls) found.push(h);
    return true;
  });
  return found;
}

export async function testit(): Promise<void> {
  if (!IS_WIN) return;
  const catalog = Bun.file(join(ROOT, ".work", "translations.txt"));
  if (!catalog.size) return;
  const { perLang } = parseTranslations(await catalog.text());
  const dir = writeAppdata("issue-6812", "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false");
  const pdf = join(dir, "test.pdf");
  writeFileSync(
    pdf,
    makeTextPdf("abc")
      .toString("latin1")
      .replace(/startxref\s+\d+/, "startxref 999999"),
    "latin1",
  );
  const { client, proc, frame } = await launchControlled(["-appdata", dir, pdf]);
  const dialogs = new Map<string, number>();
  async function open(command: string, title: string) {
    sendCommand(frame, cmdId(command));
    const hwnd = await pollUntil(
      () => {
        let found = 0;
        enumWindows((h) => {
          if (getWindowPid(h) === proc.pid && isWindowVisible(h) && getWindowText(h) === title) found = h;
          return true;
        });
        return found;
      },
      Boolean,
      { error: "missing " + title },
    );
    dialogs.set(title, hwnd);
    return hwnd;
  }
  async function tool(...args: (string | number)[]) {
    return String((await client.request(C.TestToolWindow, args))[1]);
  }
  try {
    await client.waitForRenderIdle();
    const replace = await open("CmdFindReplace", "Find and Replace");
    let query = 0;
    let mode = 0;
    if (USE_NG) {
      await pollUntil(
        () => tool("layout", "pdflayout"),
        (s) => s.includes("value='Any case'"),
      );
      await tool("input", "pdflayout", "char", 97, 0, 0, 0);
    } else {
      query = children(replace, "Edit")[0]!;
      mode = children(replace, "ComboBox").find((h) => getControlText(h) === "Any case")!;
      assert(query && mode);
      sendText(query, "a");
      sendMessage(mode, CB_SETCURSEL, 1, 0);
    }
    const options = await open("CmdOptions", "Settings");
    const props = await open("CmdProperties", "Document Properties");
    await open("CmdShowErrors", "Errors");
    const about = USE_NG ? 0 : await open("CmdHelpAbout", "About SumatraPDF");
    const advanced = USE_NG ? 0 : await open("CmdAdvancedSettings", "Advanced Settings");
    for (const lang of ["cn", "ar", "en"]) {
      const tr = (s: string) => perLang.get(lang)?.get(s) || s;
      const [code, result] = await client.request(C.TestFindUiState, ["language-" + lang]);
      assert.equal(code, 0, String(result));
      for (const [title, h] of dialogs) {
        await pollUntil(
          () => getWindowText(h),
          (s) => s === tr(title),
          {
            error: (s) => `${title} expected ${tr(title)}, got ${s}`,
          },
        );
        assert(isWindowVisible(h));
      }
      if (USE_NG) {
        await pollUntil(
          () => tool("layout", "pdflayout"),
          (s) => s.includes("value='a'") && s.includes("value='" + tr("Any case") + "'"),
          { error: (s) => "Find and Replace: " + s },
        );
        await pollUntil(
          () => tool("layout", "options"),
          (s) => s.includes(tr("Automatic")),
          { error: (s) => "Settings: " + s },
        );
      } else {
        assert.equal(getControlText(query), "a");
        assert.equal(getControlText(mode), tr("Match case"));
        assert.equal(!!(getWindowLong(replace, GWL_EXSTYLE) & 0x400000), lang === "ar");
        const tree = await client.virtTree();
        assert(tree.some((t) => t.hwnd === replace && t.text === tr("Replace with")));
        assert.equal(!!(getWindowLong(about, GWL_EXSTYLE) & 0x400000), lang === "ar");
        for (const label of ["manual", "SumatraPDF manual", "more software by me"]) {
          assert(
            tree.some((t) => t.hwnd === about && t.text === tr(label)),
            tr(label),
          );
        }
        // A combined translation used to put all of 输入更改 inside the keycap.
        const hints = tree.filter((t) => t.hwnd === advanced && t.kind === "virtRichText").map((t) => t.text);
        assert(hints.includes(`${tr("Enter")} ${tr("Change")}`), JSON.stringify(hints));
        assert(hints.includes(`${tr("Del")} ${tr("Reset to Default")}`), JSON.stringify(hints));
        assert(children(options, "ComboBox").some((h) => getControlText(h) === tr("Automatic")));
      }
      const text = USE_NG
        ? String((await client.request(C.TestDocumentProperties, ["text"]))[1])
        : getControlText(children(props, "Edit")[0]!);
      assert(text.includes(tr("File:")), text);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) await runStandalone(testit);
