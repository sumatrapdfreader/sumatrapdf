// The UI in a right-to-left language: rows went blank when hovered, a language
// switch left half of the window as it was and dialogs weren't mirrored.
import { strict as assert } from "node:assert";
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand } from "./control.ts";
import { buildChm } from "./issue-2737-make.ts";
import { assemblePdf, cmdId, makePdf, pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import {
  findCanvas,
  isFilterMatchTint,
  killAndWait,
  launchControlled,
  ngInput,
  ngKey,
  paletteSetText,
  paletteState,
  pressKey,
  sendCommand,
  sendCommandSync,
  waitForContextMenu,
  waitFindOpen,
  waitForPalette,
} from "./win-automation.ts";
import {
  captureWindowDCRegionPixels,
  captureWindowPixels,
  clientToScreen,
  enumChildWindows,
  enumWindows,
  findChildWindow,
  getClassName,
  getControlText,
  getCursorPos,
  getDpiForWindow,
  getMenuItemCount,
  getMenuItemId,
  getParentWindow,
  getPopupMenuHandle,
  getWindowLong,
  getWindowPid,
  getWindowRect,
  isWindowVisible,
  packCoords,
  postMessage,
  repaintWindow,
  sendMessage,
  sendText,
  setCursorPos,
  setWindowPos,
  sleep,
  VK_ESCAPE,
  VK_RETURN,
  VK_RIGHT,
  WM_CONTEXTMENU,
  WM_KEYDOWN,
  WM_MOUSEMOVE,
} from "./winapi.ts";

const GWL_EXSTYLE = -20;
const WS_EX_LAYOUTRTL = 0x400000;
const WS_EX_LEFTSCROLLBAR = 0x4000;
const GWL_STYLE = -16;
const ES_RIGHT = 2;
// what an edit control turns WS_EX_LAYOUTRTL into
const kEditRtl = 0x7000;

type App = Awaited<ReturnType<typeof launchControlled>> & { dir: string };

async function open(lang: string, file: string, settings = ""): Promise<App> {
  const dir = writeAppdata(
    "issue-6785",
    `UiLanguage = ${lang}
CheckForUpdates = false
RestoreSession = false
ShowToc = true
AlwaysShowSidebar = true
SidebarDx = 230
${settings}`,
  );
  const app = await launchControlled(["-appdata", dir, file]);
  await app.client.waitForRenderIdle();
  await app.client.setNotificationsEnabled(false);
  setWindowPos(app.frame, 100, 100, 1100, 750);
  await app.client.waitForRenderIdle();
  return { ...app, dir };
}

async function close(app: App) {
  app.client.close();
  await killAndWait(app.proc);
}

const isRtl = (hwnd: number) => (getWindowLong(hwnd, GWL_EXSTYLE) & WS_EX_LAYOUTRTL) !== 0;

function topWindows(app: App): number[] {
  const found: number[] = [];
  enumWindows((h) => {
    const rc = getWindowRect(h);
    const isBig = rc.right - rc.left > 60 && rc.bottom - rc.top > 20;
    if (h !== app.frame && isBig && isWindowVisible(h) && getWindowPid(h) === app.proc.pid) found.push(h);
    return true;
  });
  return found;
}

function edits(root: number): number[] {
  const found: number[] = [];
  enumChildWindows(root, (h) => {
    if (getClassName(h) === "Edit") found.push(h);
    return true;
  });
  return found;
}

// the app reloads the settings file when it changes
async function switchLanguage(app: App, lang: string) {
  const path = join(app.dir, "SumatraPDF-settings.txt");
  writeFileSync(path, readFileSync(path, "utf8").replace(/UiLanguage = .*/, `UiLanguage = ${lang}`));
  await waitSidebar(app, lang === "ar");
}

async function waitSidebar(app: App, onRight: boolean) {
  await pollUntil(
    () => app.client.layout(),
    (l) => {
      // Win32's frame coordinates are mirrored in RTL. GPUI reports physical positions.
      if (!USE_NG) return isRtl(app.frame) === onRight;
      const side = l.items.sidebarTop;
      return side?.visible && side.rect.x > l.items.canvas.rect.x === onRight;
    },
    { error: (l) => `the sidebar should be on the ${onRight ? "right" : "left"}\n${l.raw}` },
  );
}

// the find bar's box, in window coordinates of the screen (original app) or of
// the frame's client area (ng)
async function checkFindBar(app: App, rtl: boolean) {
  if (USE_NG) {
    // Read the bounds measured by GPUI. A window capture can still show the
    // same frame after closing the card on a disconnected desktop.
    const layout = await pollUntil(
      () => app.client.layout(),
      (l) => l.items.findBar?.visible,
      { error: (l) => `the find bar didn't show: ${l.raw}` },
    );
    const box = layout.items.findBar.rect;
    const width = layout.items.frame.rect.dx;
    const onLeft = box.x < width - box.x - box.dx;
    assert.equal(onLeft, rtl, `find bar at ${box.x}..${box.x + box.dx} of ${width}, rtl=${rtl}`);
    await ngKey(app.client, VK_ESCAPE);
    await pollUntil(
      () => app.client.layout(),
      (l) => !l.items.findBar.visible,
      { error: "the find bar didn't close" },
    );
    return;
  }
  const canvas = getWindowRect(findCanvas(app.frame));
  const bar = topWindows(app).find((h) => edits(h).length > 0);
  assert(bar, "the find bar isn't open");
  const buttons = (await app.client.virtTree()).filter((v) => v.hwnd === bar && v.kind === "virtCtrlIconButton");
  assert.equal(buttons.length, 8, "compact Find button count changed with language (#6825)");
  const box = getWindowRect(bar);
  // away from the sidebar
  const onLeft = box.left - canvas.left < canvas.right - box.right;
  assert.equal(onLeft, rtl, `find bar ${JSON.stringify(box)} canvas ${JSON.stringify(canvas)} rtl=${rtl}`);
  assert.equal(isRtl(bar), rtl, "find bar has the wrong direction");
  // the edit starts the row
  const edit = getWindowRect(edits(bar)[0]!);
  assert(edit.left >= box.left && edit.right <= box.right, "the edit is outside of the find bar");
  assert.equal(
    edit.left - box.left > box.right - edit.right,
    rtl,
    `edit ${JSON.stringify(edit)} in ${JSON.stringify(box)}`,
  );
  if (rtl) return;
  for (const h of [...edits(app.frame), ...edits(bar)]) {
    const style = getWindowLong(h, GWL_EXSTYLE) & kEditRtl;
    assert.equal(style, 0, `edit styles 0x${style.toString(16)} left after a switch`);
  }
}

async function openFind(app: App) {
  sendCommandSync(app.frame, cmdId("CmdFindFirst"));
  if (USE_NG) await waitFindOpen(app.client);
  await sleep(300);
}

async function checkSwitch(from: string, to: string) {
  const pdf = tmpPath("issue-6785.pdf");
  writeFileSync(pdf, makePdf(2, 612, 792, 0), "latin1");
  const app = await open(from, pdf, "Scrollbars = smart");
  try {
    await waitSidebar(app, from === "ar");
    for (const lang of [from, to, from]) {
      await openFind(app);
      await switchLanguage(app, lang); // with the find bar open
      await sleep(300);
      await checkFindBar(app, lang === "ar");
      await checkScrollbar(app, lang === "ar");
      if (!USE_NG) checkPageAlignment(app);
    }
  } finally {
    await close(app);
  }
}

// Compare the painted matches. In "150%" the percent sign extends the
// highlight to the right of "150", even inside an Arabic command name.
async function checkZoomPercentage() {
  const pdf = tmpPath("issue-6785-zoom.pdf");
  writeFileSync(pdf, makePdf(2, 612, 792, 0), "latin1");
  const app = await open("ar", pdf, "Theme = Light");
  try {
    sendCommand(app.frame, cmdId("CmdCommandPalette"));
    const handles = await waitForPalette(app.client, app.frame);
    assert(handles.palette, "missing Command Palette");
    const match = async (query: string, widerThan: number) => {
      await paletteSetText(app.client, handles, query);
      await pollUntil(
        () => paletteState(app.client),
        (s) => s.cmd === cmdId("CmdZoom150") && s.queryLen === query.length,
      );
      return pollUntil(
        () => {
          const shot = captureWindowPixels(handles.palette);
          let left = Infinity;
          let right = -1;
          if (shot) {
            const { data, w } = shot;
            for (let i = 0; i < data.length; i += 4) {
              if (!isFilterMatchTint(data[i + 2]!, data[i + 1]!, data[i]!)) continue;
              const x = (i / 4) % w;
              left = Math.min(left, x);
              right = Math.max(right, x);
            }
          }
          return { left, right };
        },
        (r) => r.right - r.left > widerThan,
        { error: () => `missing zoom highlight for ${query}` },
      );
    };
    const digits = await match(">150", 0);
    const full = await match(">150%", digits.right - digits.left);
    assert(Math.abs(full.left - digits.left) <= 1 && full.right > digits.right, "percent sign precedes 150");
  } finally {
    await close(app);
  }
}

async function openDialog(app: App, cmd: string): Promise<number> {
  const before = new Set(topWindows(app));
  sendCommand(app.frame, cmdId(cmd));
  const dlg = await pollUntil(
    async () => topWindows(app).find((h) => !before.has(h)) ?? 0,
    (h) => h !== 0,
    { error: () => `${cmd} opened no window` },
  );
  await sleep(500);
  return dlg;
}

// The field follows the UI alignment, but RTL reading would put the trailing
// hyphen of an open-ended range before the first digit.
function checkRangeStyle(edit: number, rtl: boolean) {
  assert.equal(getWindowLong(edit, GWL_EXSTYLE) & kEditRtl, 0, "page range should read left to right");
  assert.equal(!!(getWindowLong(edit, GWL_STYLE) & ES_RIGHT), rtl, "page range alignment");
}

// Check the actual one-pixel frame. Forcing a repaint here would hide the bug.
function hasRangeBorder(edit: number) {
  const { w, h, data } = capture(edit);
  const rgb = (x: number, y: number) => {
    const i = (y * w + x) * 4;
    return data[i]! | (data[i + 1]! << 8) | (data[i + 2]! << 16);
  };
  const x = Math.floor(w / 2);
  const y = Math.floor(h / 2);
  const edge = rgb(x, 0);
  return edge !== rgb(x, 2) && [rgb(x, h - 1), rgb(0, y), rgb(w - 1, y)].every((c) => c === edge);
}

async function checkPageRanges(docked: boolean) {
  const pdf = tmpPath("issue-6785-range.pdf");
  writeFileSync(pdf, makePdf(11, 612, 792, 0), "latin1");
  const app = await open("ar", pdf, docked ? "SearchUI = sidebar" : "SearchUI = floating");
  try {
    const before = new Set(edits(app.frame));
    await openFind(app);
    const find = docked ? app.frame : topWindows(app).find((h) => edits(h).length > 0);
    assert(find, "missing Find window");
    const pages = edits(find).find((h) => !before.has(h) && getClassName(getParentWindow(h)) !== "ComboBox");
    assert(pages, "missing Find page range");
    checkRangeStyle(pages, true);
    assert.equal(getControlText(pages), "");
    sendText(pages, "2,5-7,10-");
    for (const lang of ["en", "cn", "ar", "fa", "fr", "ar"]) {
      const [code, result] = await app.client.request(ControlCommand.TestFindUiState, ["language-" + lang]);
      assert.equal(code, 0, String(result));
      checkRangeStyle(pages, lang === "ar" || lang === "fa");
      assert.equal(getControlText(pages), "2,5-7,10-");
      await pollUntil(() => hasRangeBorder(pages), Boolean, { error: `${lang}: missing Find page range border` });
      if (!docked && lang === "en") {
        // Force the header to wrap and unwrap without repainting the edit ourselves (#6825).
        for (const width of [320, 840]) {
          setWindowPos(find, 100, 100, width, 420);
          await pollUntil(() => hasRangeBorder(pages), Boolean, { error: `missing page range border at ${width}px` });
        }
      }
    }
    if (docked) return;
    const replace = await openDialog(app, "CmdFindReplace");
    const range = edits(replace).find((h) => getControlText(h) === "1-11");
    assert(range, "missing Find and Replace page range");
    checkRangeStyle(range, true);
  } finally {
    await close(app);
  }
}

// What the screen shows. PrintWindow flips a right-to-left window's picture.
function capture(hwnd: number): { w: number; h: number; data: Uint8Array } {
  if (USE_NG) return captureWindowPixels(hwnd, "window")!;
  const rc = getWindowRect(hwnd);
  const w = rc.right - rc.left;
  const h = rc.bottom - rc.top;
  return { w, h, data: captureWindowDCRegionPixels(hwnd, 0, 0, w, h)! };
}

async function checkScrollbar(app: App, rtl: boolean) {
  if (USE_NG) {
    const c = (await app.client.layout()).items.canvas.rect;
    const move = (x: number) => ngInput(app.client, ["move", x, c.y + 180, 0, 0]);
    await move(c.x + 120);
    await move(rtl ? c.x + 6 : c.x + c.dx - 6);
    // SmartThick means the hover band moved with the scrollbar.
    await pollUntil(
      async () => String((await app.client.request(ControlCommand.TestUiState, []))[1]),
      (s) => s.includes("sbV=3/"),
      { error: (s) => `no thick scrollbar on hover, rtl=${rtl}: ${s}` },
    );
    return;
  }
  const canvas = findCanvas(app.frame);
  assert(!isRtl(canvas), "the document itself must stay unmirrored");
  assert.equal(!!(getWindowLong(canvas, GWL_EXSTYLE) & WS_EX_LEFTSCROLLBAR), rtl);
  const c = getWindowRect(canvas);
  let vertical = 0;
  enumWindows((h) => {
    if (getWindowPid(h) === app.proc.pid && getClassName(h) === "SUMATRA_OVERLAY_SCROLLBAR") {
      const r = getWindowRect(h);
      if (r.bottom - r.top > r.right - r.left) vertical = h;
    }
    return true;
  });
  assert(vertical, "no vertical scrollbar");
  const bar = getWindowRect(vertical);
  assert.equal(rtl ? bar.left : bar.right, rtl ? c.left : c.right, "overlay scrollbar is on the wrong side");
}

// The page edit should have breathing room on both sides.
function checkPageSpacing(app: App) {
  const tb = findChildWindow(app.frame, "SUMATRA_VIRT_TOOLBAR");
  const edit = edits(tb).find((h) => isWindowVisible(h));
  assert(edit, "page number edit missing");
  const box = getWindowRect(edit);
  const bar = getWindowRect(tb);
  // waitForRenderIdle checks document tiles. Paint the resized toolbar before sampling its labels.
  repaintWindow(tb);
  const { w, data } = capture(tb);
  const dpi = getDpiForWindow(tb);
  for (const side of [-1, 1]) {
    const edge = (side === -1 ? box.left - 1 : box.right) - bar.left;
    let gap = 0;
    outer: for (; gap < (30 * dpi) / 96; gap++) {
      const x = edge + side * gap;
      for (let y = box.top - bar.top; y < box.bottom - bar.top; y++) {
        const at = (y * w + x) * 4;
        if (data[at]! + data[at + 1]! + data[at + 2]! < 480) break outer;
      }
    }
    const dips = (gap * 96) / dpi;
    assert(dips >= 7 && dips <= 18, `page edit gap on side ${side} is ${dips} dip`);
  }
}

// A single digit should sit next to the total, including after a language
// switch. ES_RIGHT alone doesn't tell us where Windows draws it (#6806).
function checkPageAlignment(app: App) {
  const tb = findChildWindow(app.frame, "SUMATRA_VIRT_TOOLBAR");
  const edit = edits(tb).find((h) => isWindowVisible(h));
  assert(edit, "page number edit missing");
  const box = getWindowRect(edit);
  const EM_POSFROMCHAR = 0x00d6;
  const x = Number(sendMessage(edit, EM_POSFROMCHAR, 0, 0)) & 0xffff;
  assert(
    x >= (box.right - box.left) / 2 && x < box.right - box.left,
    `page number starts at ${x} in ${JSON.stringify(box)}`,
  );
  return edit;
}

async function checkPageReadingOrder(app: App, rtl: boolean) {
  const edit = checkPageAlignment(app);
  const MN_SELECTITEM = 0x01e5;
  const EM_SETSEL = 0x00b1;
  const EM_GETSEL = 0x00b0;
  for (const readingRtl of [!rtl, rtl]) {
    postMessage(edit, WM_CONTEXTMENU, edit, -1);
    const popup = await waitForContextMenu(2000, app.proc.pid);
    assert(popup, "page number context menu missing");
    const menu = getPopupMenuHandle(popup);
    // The Windows edit control's reading-order command, independent of OS language.
    const pos = Array.from({ length: getMenuItemCount(menu) }, (_, i) => i).find(
      (i) => getMenuItemId(menu, i) === 0x8000,
    );
    assert(pos !== undefined, "reading-order command missing");
    postMessage(popup, MN_SELECTITEM, pos, 0);
    await pressKey(popup, VK_RETURN);
    checkPageAlignment(app);
    const start = readingRtl ? 1 : 0;
    sendMessage(edit, EM_SETSEL, start, start);
    sendMessage(edit, WM_KEYDOWN, VK_RIGHT, 0);
    assert.equal(Number(sendMessage(edit, EM_GETSEL, 0, 0)) & 0xffff, 1 - start, "caret direction");
  }
}

// The label mirrors, but [3350] / 3370 (1 / 21) stays in LTR order. A switch
// between languages of the same direction used to clear the total (#6806).
async function checkPageTotals() {
  const pdf = tmpPath("issue-6806.pdf");
  const kids = Array.from({ length: 21 }, (_, i) => `${i + 3} 0 R`);
  const doc = assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R /PageLabels << /Nums [0 << /S /D /St 3350 >>] >> >>",
    `<< /Type /Pages /Count 21 /Kids [${kids.join(" ")}] >>`,
    ...kids.map(() => "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] >>"),
  ]);
  writeFileSync(pdf, doc, "latin1");
  const app = await open("en", pdf);
  try {
    for (const lang of ["de", "ar", "he", "en"]) {
      const [code, result] = await app.client.request(ControlCommand.TestFindUiState, ["language-" + lang]);
      assert.equal(code, 0, String(result));
      const tb = findChildWindow(app.frame, "SUMATRA_VIRT_TOOLBAR");
      const edit = await pollUntil(() => edits(tb).find((h) => isWindowVisible(h)) ?? 0, Boolean, {
        error: `${lang}: missing page edit`,
      });
      assert.equal(getControlText(edit), "3350");
      const controls = (await app.client.virtTree()).filter((t) => t.hwnd === tb);
      const total = controls.find((t) => t.text.trim() === "/ 3370 (1 / 21)");
      assert(total, `${lang}: missing page total ${JSON.stringify(controls)}`);
      const right = getWindowRect(edit).right - getWindowRect(tb).left;
      assert.equal(total.rect.x, right, `${lang}: total should immediately follow the edit`);
    }
  } finally {
    await close(app);
  }
}

async function checkViewPopup(app: App) {
  const tb = findChildWindow(app.frame, "SUMATRA_VIRT_TOOLBAR");
  const raw = String((await app.client.request(ControlCommand.TestToolbarButtons, []))[1]);
  const cmd = cmdId("CmdZoomFitWidthAndContinuous");
  const m = raw.match(new RegExp(`^idx=\\d+ cmd=${cmd} hidden=0 rect=(\\d+),(\\d+),(\\d+),(\\d+)`, "m"));
  assert(m, "Fit Width button missing");
  // Toolbar button bounds are measured from the physical left, even in RTL.
  const rect = getWindowRect(tb);
  const x = rect.left + Math.floor((+m[1]! + +m[3]!) / 2);
  const y = rect.top + Math.floor((+m[2]! + +m[4]!) / 2);
  const popup = () => topWindows(app).find((h) => getClassName(h) === "SumatraConfigureViewDropdown");
  setCursorPos(240, 480);
  await sleep(100);
  const origin = clientToScreen(tb, 0, 0);
  let shown: number | undefined;
  let since = 0;
  await pollUntil(
    () => {
      const pt = getCursorPos();
      if (pt.x !== x || pt.y !== y) {
        // A real mouse move can dismiss the popup. Start a fresh uninterrupted hover.
        shown = undefined;
        setCursorPos(x, y);
        sendMessage(tb, WM_MOUSEMOVE, 0, packCoords(Math.abs(x - origin.x), y - origin.y));
        return false;
      }
      const h = popup();
      if (shown) {
        assert.equal(h, shown, "popup flickered with the cursor still over the button");
        return Date.now() - since >= 700;
      }
      if (h) {
        const box = getWindowRect(h);
        assert(Math.abs((box.left + box.right) / 2 - x) <= 1, "popup isn't centered on its button");
        shown = h;
        since = Date.now();
      }
      return false;
    },
    Boolean,
    { error: "no stable Fit Width popup" },
  );
  setCursorPos(240, 480);
  await pollUntil(() => !popup(), Boolean, { error: () => "popup stayed open" });
}

// the filled default button is last in the row: at the right, or at the left
// in a right-to-left language
async function checkDialog(lang: string) {
  const pdf = tmpPath("issue-6785.pdf");
  writeFileSync(pdf, makePdf(2, 612, 792, 0), "latin1");
  const app = await open(lang, pdf, "Scrollbars = windows\nDefaultZoom = 200");
  try {
    if (!USE_NG) {
      const canvas = findCanvas(app.frame);
      const origin = clientToScreen(canvas, 0, 0);
      assert.equal(origin.x > getWindowRect(canvas).left, lang === "ar", "native scrollbar is on the wrong side");
      checkPageSpacing(app);
      await checkPageReadingOrder(app, lang === "ar");
      await checkViewPopup(app);
    }
    for (const cmd of ["CmdOptions", "CmdCustomizeToolbar"]) {
      const dlg = await openDialog(app, cmd);
      if (!USE_NG && cmd === "CmdOptions") {
        const zoom = edits(dlg).find((e) => getClassName(getParentWindow(e)) === "ComboBox");
        assert(zoom, "no editable zoom combo");
        assert.equal(!!(getWindowLong(zoom, GWL_STYLE) & ES_RIGHT), lang === "ar", "zoom edit alignment");
      }
      const { w, h, data } = capture(dlg);
      let sum = 0;
      let n = 0;
      for (let y = h - 50; y < h - 10; y++) {
        for (let x = 12; x < w - 12; x++) {
          const at = (y * w + x) * 4;
          if (data[at]! + data[at + 1]! + data[at + 2]! < 90) {
            sum += x;
            n++;
          }
        }
      }
      assert(n > 200, `${cmd}: no filled button`);
      assert.equal(sum / n < w / 2, lang === "ar", `${cmd}: the default button is on the wrong side, lang=${lang}`);
    }
  } finally {
    await close(app);
  }
}

// hovering a row repainted the mirrored place and left the row blank
async function checkHover() {
  const pdf = tmpPath("issue-6785.pdf");
  writeFileSync(pdf, makePdf(2, 612, 792, 0), "latin1");
  const app = await open("ar", pdf);
  try {
    const dlg = await openDialog(app, "CmdCustomizeToolbar");
    const box = getWindowRect(dlg);
    const width = box.right - box.left;
    const height = box.bottom - box.top;
    // the client x of a right-to-left window grows to the left
    const origin = clientToScreen(dlg, 0, 0);
    for (let y = box.top + 60; y < box.bottom - 10; y += 22) {
      for (const at of [0.1, 0.25, 0.4, 0.5, 0.6, 0.8]) {
        const x = box.left + Math.round(width * at);
        setCursorPos(x, y);
        sendMessage(dlg, WM_MOUSEMOVE, 0, packCoords(origin.x - x, y - origin.y));
        await sleep(20);
      }
    }
    await sleep(200);
    // what is on the screen against a full repaint
    const shown = capture(dlg).data;
    repaintWindow(dlg);
    await sleep(200);
    const fresh = capture(dlg).data;
    let nDiff = 0;
    for (let y = 60; y < height - 10; y++) {
      for (let x = 12; x < width - 12; x++) {
        const i = (y * width + x) * 4;
        if (Math.abs(shown[i]! - fresh[i]!) > 48) nDiff++;
      }
    }
    assert(nDiff < 100, `${nDiff} pixels weren't repainted after hovering`);
  } finally {
    await close(app);
  }
}

// WebView2 lays out its own windows, so they stay left-to-right
async function checkBrowser(app: App, width: number) {
  setWindowPos(app.frame, 100, 100, width, 650);
  await sleep(500);
  const rc = getWindowRect(findCanvas(app.frame));
  let nBrowser = 0;
  enumChildWindows(app.frame, (h) => {
    if (!getClassName(h).startsWith("Chrome_")) return true;
    nBrowser++;
    assert(!isRtl(h), `${getClassName(h)} was made right-to-left`);
    if (!isWindowVisible(h)) return true;
    const r = getWindowRect(h);
    const fits = r.left >= rc.left - 2 && r.right <= rc.right + 2 && r.right - r.left > (rc.right - rc.left) / 2;
    assert(fits, `browser ${JSON.stringify(r)} canvas ${JSON.stringify(rc)}`);
    return true;
  });
  assert(nBrowser > 0, "no browser window");
}

async function checkChm(from: string, to: string) {
  const chm = tmpPath("issue-6785.chm");
  writeFileSync(chm, buildChm(true));
  const app = await open(from, chm);
  try {
    await waitSidebar(app, from === "ar");
    await checkBrowser(app, 1000);
    const dlg = await openDialog(app, "CmdChangeLanguage");
    const filter = edits(dlg)[0]!;
    sendText(filter, to === "ar" ? "Arabic" : "English");
    await sleep(200);
    postMessage(filter, WM_KEYDOWN, VK_RETURN, 0);
    await waitSidebar(app, to === "ar");
    await checkBrowser(app, 900);
  } finally {
    await close(app);
  }
}

export async function testit(): Promise<void> {
  await checkZoomPercentage();
  await checkSwitch("ar", "en");
  await checkSwitch("en", "ar");
  await checkDialog("en");
  await checkDialog("ar");
  if (USE_NG) return;
  await checkPageTotals();
  await checkPageRanges(false);
  await checkPageRanges(true);
  await checkHover();
  await checkChm("en", "ar");
  await checkChm("ar", "en");
}

if (import.meta.main) await runStandalone(testit);
