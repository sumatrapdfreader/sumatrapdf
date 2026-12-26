import { Socket, createConnection } from "node:net";
import { IS_MAC, IS_WIN } from "./host.ts";
import { macControlRequest, registerControlPath } from "./mac-control.ts";
import { ensureModifierKeysUp, killAndWait, testWindowPos } from "./winapi.ts";
import { processReuseWanted } from "./process-reuse.ts";
import { drainProcStderr, EXE, SLOW_BUILD_FACTOR } from "./util.ts";

export enum ControlCommand {
  Ping = 1,
  Quit = 2,
  TestSynctex = 10,
  TestSearch = 11,
  TestDest = 12,
  TestNamedDest = 13,
  TestChm = 14,
  TestSelectionTranslate = 15,
  TestTripleClickLineSelect = 16,
  TestContextMenuSelection = 17,
  TestGoToFindMatch = 18,
  // IDs 19-21 unused (reserved on the -dbg-control wire protocol; do not renumber).
  // Assign new test commands starting at 23.
  TestInverseSearch = 22,
  TestImageResizeArrowKey = 23,
  TestFindResultPageColumnClip = 24,
  TestScrollToLink = 26,
  TestPageInfoOverlay = 28,
  TestGetToc = 29,
  TestPageLinks = 30,
  TestWindowStateDuringLoad = 31,
  TestTocNavigate = 32,
  TestMarkdownTocNavigate = 33,
  TestFavoriteNav = 34,
  TestToolbarButtons = 35,
  TestKeyboardLinkFollow = 36,
  TestFindResultsOrder = 37,
  TestClickClearsSelection = 38,
  TestRectSelectionDrag = 39,
  TestSelectTextKeyboard = 40,
  TestAIChat = 41,
  TestAIChatReplay = 42,
  TestMarkdownFollowLink = 43,
  TestHomeListRows = 44,
  TestPageComments = 45,
  TestAdvSettingsRows = 46,
  TestDestZoomNav = 47,
  TestAnnotEditorLayout = 48,
  TestDisplayMode = 49,
  TestSidebarLayout = 50,
  TestCadEnhanceColors = 51,
  TestFindPageRange = 52,
  TestDocumentFontList = 53,
  WaitRenderIdle = 54,
  SetNotificationsEnabled = 55,
  TestHomeSelection = 56,
  TestImageRenderEdges = 57,
  TestInsertImage = 58,
  TestRenderPageColors = 59,
  TestListSigningCerts = 60,
  TestSignDocument = 61,
  TestGetPolicies = 62,
  TestPageBoxes = 63,
  TestDocumentSignatures = 64,
  TestCommandPalette = 65,
  TestFindHistory = 66,
  TestImageResizeEdges = 67,
  TestLinkDestHighlight = 68,
  TestConvertToImages = 69,
  TestLayout = 70,
  TestDpi = 71,
  TestSelectionVars = 72,
  TestSelectionToolbar = 73,
  TestMarkupAnnots = 74,
  TestCmykImageSave = 75,
  TestFindWindowContents = 77,
  TestFindUiState = 78,
  TestRenderViewPrint = 79,
  TestReadAloudPlaybackBar = 80,
  TestRotatedTextMouseDrag = 81,
  TestChapterInfo = 82,
  TestGoToLocation = 83,
  TestTocSidebarNav = 84,
  TestSelectionSurvivesRenumber = 85,
  TestConvertToPdf = 86,
  TestInvokeCommand = 87,
  TestCurrentTab = 88,
  TestCommandVisibility = 89,
  TestExtractPages = 90,
  TestAnnotFilter = 91,
  TestCanvasFlags = 92,
  CrashMe = 93,
  TestDocumentProperties = 94,
  TestHiddenTabGoToPage = 95,
  TestSaveSelectionAsImage = 96,
  TestReadingAutoScroll = 97,
  TestReadingBar = 98,
  TestSeedTextSelection = 99,
  TestTtsEngineCrash = 100,
  StopPerfLog = 102,
  WaitSessionRestored = 103,
  TestNavFiles = 104,
  TestSaveFileAs = 105,
  TestImageOrientation = 106,
  TestTtsPumpOnSpeak = 107,
  TestRenderSelections = 108,
  TestToggleFormButton = 109,
  ResolveUnsavedChanges = 110,
  TestRefHover = 111,
  TestPageInfo = 112,
  TestSidebarThumbnails = 113,
  TestFrameNcStrips = 114,
  TestMergePdf = 115,
  TestWheelWhileClosing = 116,
  // ng only: the menu model. "history" is the recent-file rows as "id=N text=...".
  TestMainMenu = 117,
  // ng only. Orig's 101/102 are StartPerfLog/StopPerfLog; ng reused those
  // numbers, so this input command is 121 there.
  TestInput = 121,
  // ng only: frame state, including the in-frame notification text.
  TestUiState = 122,
  // ng only. Must stay 125: ng's wire id, and 127 is TestContextMenuAt.
  TestToolWindow = 125,
  // ng only: page context menu at a canvas point.
  TestContextMenuAt = 127,
  // the installer's KillProcWithId on a process id: asks a SumatraPDF to quit,
  // terminates whatever is left
  TestQuitProcess = 130,
  // Rename File (F2) to a path, without its dialog
  TestRenameFile = 131,
  // ng only: open a file through the drop handler.
  TestOpenFiles = 132,
  // holds background chapter layout (1) or lets it run (0)
  TestChapterLayoutHold = 133,
  // the path the next Save As takes, without its dialog
  TestSaveFileName = 134,
  // places the signature being placed at a canvas point (pixels), as a click does
  TestPlaceSignature = 135,
  // orig: Run PDF Script's drawn buttons: examples, pick <idx>, add, remove, run
  TestPdfScript = 136,
  // orig: visible virtual controls, or the control under a client point
  TestVirtTree = 137,
  // orig: [brightness, contrast] applies them to the current file as the
  // Brightness / Contrast dialog's OK does; returns the current values
  TestPageAdjust = 138,
  // orig: urls the current markdown document's browser view was served
  TestMarkdownServed = 139,
  TestTemporaryFile = 140,
  // orig: [x, y] frame client point the auto-hide sidebar takes as the cursor; x < 0 clears
  TestSidebarCursor = 141,
  // [destPath, pageSizeIdx, fontSize]: Convert EPUB to PDF without its dialog
  TestConvertEpubToPdf = 142,
  // [path, pageNo]: image element rects of a page
  TestPageImages = 143,
  // the first window's page and scroll position
  TestScrollState = 144,
  TestDrawRectSelection = 145,
  TestEutlUpdate = 146,
  TestFetchRevocation = 147,
  TestSignatureStatus = 148,
  TestTabWidths = 149,
  TestOpenFromUrl = 150,
  TestMigrateTab = 151,
  TestLayers = 152,
  TestSelectWordEdges = 153,
  TestWordCount = 154,
  TestPageInfoText = 155,
  TestPageInfoBar = 156,
  TestSelectedText = 157,
  TestTocRows = 158,
  TestMeasurement = 159,
  TestImageReplace = 160,
  // ng only: performance snapshot (cmd/port-perf.ts)
  TestPerfStats = 161,
  // ng only: the state of the canvas overlays
  TestOverlayState = 162,
  // [timeoutMs]: blocks until the home page painted after startup
  WaitHomePainted = 163,
  // [idx]: select tab idx; idx < 0 only reports the current tab and count
  TestSelectTab = 164,
  // [definition]: does "CmdToggleX on" parse, and the command's on/off state
  TestToggleCmd = 165,
  // page 1 pixels a Clone() of the current document renders differently
  TestCloneRender = 166,
  // does the document have load errors, does the Errors notification show
  TestDocErrors = 167,
  // [pageNo, idx, value]: pick value in the idx-th combo / list box
  TestSetFormChoice = 168,
  // [action, a, b, c]: "drop" from to groupPos, "move" dir, "select" idx, or
  // "" for the state; answers with the strip groups and tabs
  TestStripGroups = 169,
  // ng only (macOS): [path, mode]: a PNG of the first window as drawn
  TestCaptureWindow = 170,
  // [ms]: every document open waits this long first, like a sleeping drive
  TestLoadDelay = 171,
  // ng: a line per frame and tool window (hwnd= class= pid= visible= rect=
  // [owner= name=] title=), or with "target", <hwnd> aims the requests that follow at
  // that frame (0: the first)
  TestWindows = 172,
  // [path, value]: sets a setting the way the palette's "= settings" rows do
  TestSetSetting = 173,
  // [action, word]: "word <w>" screen center of a word on page 1, "state" the
  // touch selection handles
  TestTouchSel = 174,
  // ["status"] or ["hooks", stallMs, delayMs, pathMatch, relistMs]: content
  // hashes of history files, one "status=<state> path=<path>" line each; the
  // hooks also set how soon SumatraPDF Web files are listed again
  TestContentHash = 175,
  // [paths, a line each]: the files the next multi-file Open takes, without its dialog
  TestOpenFileNames = 176,
  // orig: the next "Unsaved changes" prompt fails as if TaskDialogIndirect had
  TestFailSavePrompt = 177,
  // orig: ["closepaint"] closes the open tab groups dialog with a paint before its end
  TestTabGroups = 178,
  // "pending=<0|1> sel=<n>", then the AI chat session combo's items, a line each
  TestAIChatSessions = 179,
  // orig: ["force"] paints Windows 10's top frame edge on any Windows; "edge=<rows> color=<rrggbb>"
  TestFrameTopEdge = 180,
  TestDocumentText = 181,
  TestPdfAdjustment = 182,
  TestIssueReport = 183,
  TestCustomizeToolbar = 184,
  TestManageStamps = 195,
  TestCommentEdit = 196,
  TestCommentHover = 197,
  TestAnnotMark = 198,
  TestTocEditBookmark = 189,
  TestCtrlDoubleClickWords = 199,
  TestTranslateTip = 200,
  // [op]: boxes | scan | wait: the trim modes' page boxes and the scan state
  TestTrim = 201,
  // [op, a, b]: the trim dialog: state | set top bottom | suggest | clear | ok | cancel
  TestTrimDialog = 202,
  // [op, page, idx, a, b]: the content editor: list page | move page idx dx dy |
  // scale page idx sx sy | delete page idx | settext page idx utf8 | mode on|off |
  // select page idx | selrect | state
  TestContentEdit = 203,
  TestFindInFiles = 204,
  TestSplitView = 205,
}

export type ControlArg = number | string | Uint8Array | ControlArg[];

export type HomeSelection = {
  ready: boolean;
  sel: number;
  entries: number;
  searchFocus: boolean;
  searchBox: boolean;
  search: number[];
  outline: number[];
  outlineFull: number[];
  path: string;
  listView: boolean;
  listIcon: number[];
  thumbsArea: number[];
  lastCaption: number[];
  // "<isPromo>,<index>" of the tip shown, and its band
  tip: string;
  tipRect: number[];
  // a vertical scrollbar is shown for the entries
  vbar: boolean;
  // header row: brand (empty when hidden), Open icon + text, view-mode icons;
  // and the tip's wrap rect
  logo: number[];
  open: number[];
  views: number[];
  tipText: number[];
  raw: string;
};

export type ChapterInfo = {
  chapter: number;
  page: number;
  chapterCount: number;
  chapterPageCount: number;
  pageCount: number;
  hasChapters: boolean;
  laidOut: number;
  chapterUi: boolean;
};

export type LayoutRect = { x: number; y: number; dx: number; dy: number };

export type VirtCtrlInfo = {
  className: string;
  hwnd: number;
  kind: string;
  // "-" when the control has no name
  name: string;
  rect: LayoutRect;
  text: string;
};

const virtLineRe =
  /^virt class=(\S+) hwnd=(-?\d+) kind=(\S+) name=(\S+) rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+) text=(.*)$/;

function parseVirtLine(line: string): VirtCtrlInfo {
  const m = virtLineRe.exec(line);
  if (!m) {
    throw new Error(`TestVirtTree: could not parse '${line}'`);
  }
  return {
    className: m[1],
    hwnd: parseInt(m[2], 10),
    kind: m[3],
    name: m[4],
    rect: {
      x: parseInt(m[5], 10),
      y: parseInt(m[6], 10),
      dx: parseInt(m[7], 10),
      dy: parseInt(m[8], 10),
    },
    text: m[9],
  };
}

export type LayoutItem = {
  visible: boolean;
  rect: LayoutRect;
};

export type LayoutNode = LayoutItem & {
  path: string;
  kind: string;
  visibility: number;
};

export type LayoutInfo = {
  count: number;
  watching: boolean;
  items: Record<string, LayoutItem>;
  nodes: LayoutNode[];
  raw: string;
};

const enum ArgType {
  End = 0,
  Int32 = 1,
  Bytes = 2,
  String = 3,
  List = 4,
}

function appendU16(out: number[], v: number): void {
  out.push(v & 0xff, (v >>> 8) & 0xff);
}

function appendU32(out: number[], v: number): void {
  out.push(v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff);
}

function appendBytes(out: number[], bytes: Uint8Array): void {
  for (const b of bytes) {
    out.push(b);
  }
}

function encodeArg(out: number[], arg: ControlArg): void {
  if (typeof arg === "number") {
    appendU16(out, ArgType.Int32);
    appendU32(out, arg | 0);
    return;
  }
  if (typeof arg === "string") {
    const bytes = new TextEncoder().encode(arg);
    appendU16(out, ArgType.String);
    appendU32(out, bytes.length);
    appendBytes(out, bytes);
    out.push(0);
    return;
  }
  if (Array.isArray(arg)) {
    appendU16(out, ArgType.List);
    appendU16(out, arg.length);
    for (const el of arg) {
      encodeArg(out, el);
    }
    return;
  }
  appendU16(out, ArgType.Bytes);
  appendU32(out, arg.byteLength);
  appendBytes(out, arg);
}

function encodeRequest(cmd: number, id: number, args: ControlArg[]): Buffer {
  const payload: number[] = [];
  appendU16(payload, cmd);
  appendU16(payload, id);
  for (const arg of args) {
    encodeArg(payload, arg);
  }
  appendU16(payload, ArgType.End);

  const packet: number[] = [];
  appendU32(packet, payload.length);
  packet.push(...payload);
  return Buffer.from(packet);
}

class PacketReader {
  pos = 0;

  constructor(readonly data: Buffer) {}

  u16(): number {
    const v = this.data.readUInt16LE(this.pos);
    this.pos += 2;
    return v;
  }

  u32(): number {
    const v = this.data.readUInt32LE(this.pos);
    this.pos += 4;
    return v;
  }

  i32(): number {
    const v = this.data.readInt32LE(this.pos);
    this.pos += 4;
    return v;
  }

  bytes(len: number): Buffer {
    const v = this.data.subarray(this.pos, this.pos + len);
    this.pos += len;
    return v;
  }
}

function decodeArg(r: PacketReader): ControlArg | undefined {
  const type = r.u16();
  if (type === ArgType.End) {
    return undefined;
  }
  if (type === ArgType.Int32) {
    return r.i32();
  }
  if (type === ArgType.Bytes) {
    return r.bytes(r.u32());
  }
  if (type === ArgType.String) {
    const len = r.u32();
    const bytes = r.bytes(len);
    const zero = r.bytes(1)[0];
    if (zero !== 0) {
      throw new Error("invalid control string terminator");
    }
    return new TextDecoder().decode(bytes);
  }
  if (type === ArgType.List) {
    const n = r.u16();
    const list: ControlArg[] = [];
    for (let i = 0; i < n; i++) {
      const arg = decodeArg(r);
      if (arg === undefined) {
        throw new Error("unexpected end marker in control list");
      }
      list.push(arg);
    }
    return list;
  }
  throw new Error(`unknown control argument type ${type}`);
}

// A named pipe on Windows; elsewhere a unix domain socket, <name> being its
// path or, without a "/", /tmp/<name>.sock (see SumatraControl.cpp).
function pipePath(pipeName: string): string {
  if (!IS_WIN) {
    return pipeName.includes("/") ? pipeName : `/tmp/${pipeName}.sock`;
  }
  return pipeName.startsWith("\\\\.\\pipe\\") ? pipeName : `\\\\.\\pipe\\${pipeName}`;
}

async function readExactly(socket: Socket, len: number): Promise<Buffer> {
  const chunks: Buffer[] = [];
  let total = 0;
  while (total < len) {
    const chunk = socket.read(len - total) as Buffer | null;
    // Bun can return an empty buffer when nothing is readable yet. Treating
    // that as data spins and never flushes the request we just wrote.
    if (chunk && chunk.length > 0) {
      chunks.push(chunk);
      total += chunk.length;
      continue;
    }
    await waitForReadable(socket);
  }
  return Buffer.concat(chunks, total);
}

function waitForReadable(socket: Socket): Promise<void> {
  // if the pipe already closed (e.g. the app died on a debug report), the
  // close/end events fired in the past and will never fire again -- reject
  // instead of waiting forever
  if (socket.destroyed || socket.readableEnded) {
    return Promise.reject(new Error("control pipe closed while reading"));
  }
  return new Promise((resolve, reject) => {
    const cleanup = () => {
      socket.off("readable", onReadable);
      socket.off("end", onEnd);
      socket.off("close", onClose);
      socket.off("error", onError);
    };
    const onReadable = () => {
      cleanup();
      resolve();
    };
    const onEnd = () => {
      cleanup();
      reject(new Error("control pipe closed while reading"));
    };
    const onClose = () => {
      cleanup();
      reject(new Error("control pipe closed while reading"));
    };
    const onError = (err: Error) => {
      cleanup();
      reject(err);
    };
    socket.once("readable", onReadable);
    socket.once("end", onEnd);
    socket.once("close", onClose);
    socket.once("error", onError);
  });
}

// EventEmitter requires a listener or Bun prints EPIPE when the app closes the pipe
function swallowSocketError(_e: Error): void {}

function connectSocket(path: string): Promise<Socket> {
  return new Promise((resolve, reject) => {
    const socket = createConnection(path);
    const cleanup = () => {
      socket.off("connect", onConnect);
      socket.off("error", onError);
    };
    const onConnect = () => {
      cleanup();
      socket.on("error", swallowSocketError);
      resolve(socket);
    };
    const onError = (err: Error) => {
      cleanup();
      socket.destroy();
      reject(err);
    };
    socket.once("connect", onConnect);
    socket.once("error", onError);
  });
}

function cleanEnv(env: Record<string, string | undefined> | undefined): Record<string, string> | undefined {
  if (!env) {
    return undefined;
  }
  // Windows env names are case-insensitive: { ...process.env, PATH } keeps the
  // original "Path" too, and the child may read the stale one. Last key wins.
  const isWin = process.platform === "win32";
  const res: Record<string, string> = {};
  for (const [key, value] of Object.entries(env)) {
    if (isWin) {
      for (const k of Object.keys(res)) {
        if (k.toLowerCase() === key.toLowerCase()) {
          delete res[k];
        }
      }
    }
    if (value !== undefined) {
      res[key] = value;
    }
  }
  return res;
}

export class ControlClient {
  private nextId = 1;
  // A shared process stays up. quit() releases its documents and drops the pipe.
  detachOnQuit = false;
  beforeDetach: (() => Promise<void>) | null = null;

  constructor(readonly socket: Socket) {
    socket.on("error", swallowSocketError);
  }

  static async connect(pipeName: string, timeoutMs = 10000 * SLOW_BUILD_FACTOR): Promise<ControlClient> {
    const path = pipePath(pipeName);
    const deadline = Date.now() + timeoutMs;
    let lastErr: unknown;
    while (Date.now() < deadline) {
      try {
        const socket = await connectSocket(path);
        registerControlPath(path);
        return new ControlClient(socket);
      } catch (e) {
        lastErr = e;
        await new Promise((resolve) => setTimeout(resolve, 50));
      }
    }
    throw new Error(`failed to connect to Sumatra control pipe ${path}: ${lastErr}`);
  }

  async request(cmd: ControlCommand, args: ControlArg[] = []): Promise<ControlArg[]> {
    // The node socket's read loop spins on macOS once a second connection is
    // also talking. Window messages already use that connection; use it here too.
    if (IS_MAC) {
      return macControlRequest(cmd, args);
    }
    if (this.socket.destroyed) {
      throw new Error("control pipe closed");
    }
    const id = this.nextId++ & 0xffff;
    this.socket.write(encodeRequest(cmd, id, args));

    try {
      const sizeBuf = await readExactly(this.socket, 4);
      const size = sizeBuf.readUInt32LE(0);
      const payload = await readExactly(this.socket, size);
      const r = new PacketReader(payload);
      const responseId = r.u16();
      if (responseId !== id) {
        throw new Error(`control response id mismatch: got ${responseId}, expected ${id}`);
      }
      const result: ControlArg[] = [];
      for (;;) {
        const arg = decodeArg(r);
        if (arg === undefined) {
          break;
        }
        result.push(arg);
      }
      return result;
    } catch (e) {
      const msg = String((e as Error)?.message ?? e);
      if (/EPIPE|control pipe closed/i.test(msg)) {
        throw new Error(`SumatraPDF exited while waiting for control response (${msg})`);
      }
      throw e;
    }
  }

  // Discards unsaved changes in every tab first, so quitting never waits on
  // the "Unsaved changes" prompt. Call resolveUnsavedChanges("save") before
  // to keep them.
  async quit(): Promise<void> {
    if (this.detachOnQuit) {
      try {
        if (this.beforeDetach) {
          await this.beforeDetach();
        }
      } finally {
        this.close();
      }
      return;
    }
    try {
      await this.request(ControlCommand.Quit);
    } finally {
      this.close();
    }
  }

  // Answers the "Unsaved changes" prompt up front, so a later tab close, file
  // switch or quit does not show it: "discard" / "save" apply to every tab,
  // "save-as" writes the current tab's document to `path`.
  async resolveUnsavedChanges(action: "discard" | "save" | "save-as", path?: string): Promise<void> {
    const args: ControlArg[] = action === "save-as" ? [action, path ?? ""] : [action];
    const res = await this.request(ControlCommand.ResolveUnsavedChanges, args);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`ResolveUnsavedChanges failed: ${raw || code}`);
    }
  }

  // Fire-and-forget: the process dies in the crash handler, so there is no reply.
  crashMe(): void {
    const id = this.nextId++ & 0xffff;
    this.socket.write(encodeRequest(ControlCommand.CrashMe, id, []));
  }

  // Block until the visible page is cached at the resolution a capture would
  // see — not the low-res preview Paint() blits while tiles are still coming.
  // timeoutMs is forwarded to the app (default 15s there too).
  async waitForRenderIdle(timeoutMs = 15000): Promise<string> {
    // scaled, so a test that asks for "30s" gets 30s of debug-build rendering
    const res = await this.request(ControlCommand.WaitRenderIdle, [timeoutMs * SLOW_BUILD_FACTOR]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const info = String(res[1] ?? "");
    if (code !== 0) {
      throw new Error(`WaitRenderIdle failed: ${info || code}`);
    }
    return info;
  }

  async waitForHomePainted(timeoutMs = 15000): Promise<string> {
    const res = await this.request(ControlCommand.WaitHomePainted, [timeoutMs * SLOW_BUILD_FACTOR]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const info = String(res[1] ?? "");
    if (code !== 0) {
      throw new Error(`WaitHomePainted failed: ${info || code}`);
    }
    return info;
  }

  // Selects tab idx (none when idx < 0) and reports the selected tab and count.
  async selectTab(idx = -1): Promise<{ idx: number; count: number }> {
    const res = await this.request(ControlCommand.TestSelectTab, [idx]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const info = String(res[1] ?? "");
    if (code !== 0) {
      throw new Error(`TestSelectTab failed: ${info || code}`);
    }
    const m = /idx=(-?\d+) count=(\d+)/.exec(info);
    if (!m) {
      throw new Error(`TestSelectTab: unexpected result '${info}'`);
    }
    return { idx: parseInt(m[1]!, 10), count: parseInt(m[2]!, 10) };
  }

  async waitForSessionRestored(timeoutMs = 15000): Promise<string> {
    const res = await this.request(ControlCommand.WaitSessionRestored, [timeoutMs * SLOW_BUILD_FACTOR]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const info = String(res[1] ?? "");
    if (code !== 0) {
      throw new Error(`WaitSessionRestored failed: ${info || code}`);
    }
    return info;
  }

  // What the home page's keyboard navigation is doing: the selected entry, how
  // many entries the search box currently leaves, and whether it has the focus.
  // Wait on this after sending a key rather than sleeping.
  async homeSelection(mode?: "list" | "thumbnails", winIdx = 0): Promise<HomeSelection> {
    // a window index follows the view-mode string when that is present, and
    // is the only argument otherwise. Window 0 is the historical request.
    const args: (string | number)[] = [];
    if (mode) {
      args.push(mode);
      if (winIdx) {
        args.push(winIdx);
      }
    } else if (winIdx) {
      args.push(winIdx);
    }
    const res = await this.request(ControlCommand.TestHomeSelection, args);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      return {
        ready: false,
        sel: -1,
        entries: 0,
        searchFocus: false,
        searchBox: false,
        search: [0, 0, 0, 0],
        outline: [0, 0, 0, 0],
        outlineFull: [0, 0, 0, 0],
        path: "",
        listView: false,
        listIcon: [0, 0, 0, 0],
        thumbsArea: [0, 0, 0, 0],
        lastCaption: [0, 0, 0, 0],
        tip: "",
        tipRect: [0, 0, 0, 0],
        vbar: false,
        logo: [0, 0, 0, 0],
        open: [0, 0, 0, 0],
        views: [0, 0, 0, 0],
        tipText: [0, 0, 0, 0],
        raw,
      };
    }
    const m =
      /OK sel=(-?\d+) entries=(\d+) searchFocus=(\d) searchBox=(\d) search=(-?\d+),(-?\d+),(-?\d+),(-?\d+) outline=(-?\d+),(-?\d+),(-?\d+),(-?\d+) outlineFull=(-?\d+),(-?\d+),(-?\d+),(-?\d+) path=(.*) listView=(\d) listIcon=(-?\d+),(-?\d+),(-?\d+),(-?\d+) thumbsArea=(-?\d+),(-?\d+),(-?\d+),(-?\d+) lastCaption=(-?\d+),(-?\d+),(-?\d+),(-?\d+) tip=(\d,-?\d+) tipRect=(-?\d+),(-?\d+),(-?\d+),(-?\d+) vbar=(\d) logo=(-?\d+),(-?\d+),(-?\d+),(-?\d+) open=(-?\d+),(-?\d+),(-?\d+),(-?\d+) views=(-?\d+),(-?\d+),(-?\d+),(-?\d+) tipText=(-?\d+),(-?\d+),(-?\d+),(-?\d+)$/.exec(
        raw.split("\n", 1)[0]!,
      );
    if (!m) {
      throw new Error(`homeSelection: could not parse '${raw}'`);
    }
    return {
      ready: true,
      sel: parseInt(m[1], 10),
      entries: parseInt(m[2], 10),
      searchFocus: m[3] === "1",
      searchBox: m[4] === "1",
      search: [parseInt(m[5], 10), parseInt(m[6], 10), parseInt(m[7], 10), parseInt(m[8], 10)],
      outline: [parseInt(m[9], 10), parseInt(m[10], 10), parseInt(m[11], 10), parseInt(m[12], 10)],
      outlineFull: [parseInt(m[13], 10), parseInt(m[14], 10), parseInt(m[15], 10), parseInt(m[16], 10)],
      path: m[17].trim(),
      listView: m[18] === "1",
      listIcon: [parseInt(m[19], 10), parseInt(m[20], 10), parseInt(m[21], 10), parseInt(m[22], 10)],
      thumbsArea: [parseInt(m[23], 10), parseInt(m[24], 10), parseInt(m[25], 10), parseInt(m[26], 10)],
      lastCaption: [parseInt(m[27], 10), parseInt(m[28], 10), parseInt(m[29], 10), parseInt(m[30], 10)],
      tip: m[31],
      tipRect: [parseInt(m[32], 10), parseInt(m[33], 10), parseInt(m[34], 10), parseInt(m[35], 10)],
      vbar: m[36] === "1",
      logo: m.slice(37, 41).map((v) => parseInt(v, 10)),
      open: m.slice(41, 45).map((v) => parseInt(v, 10)),
      views: m.slice(45, 49).map((v) => parseInt(v, 10)),
      tipText: m.slice(49, 53).map((v) => parseInt(v, 10)),
      raw,
    };
  }

  // Snapshot the frame's HWND geometry and every node in its layout trees.
  // "start"/"reset" also installs gAfterLayout so count measures subsequent
  // completed relayouts; "stop" removes the probe.
  async layout(action: "get" | "start" | "reset" | "stop" = "get"): Promise<LayoutInfo> {
    const res = await this.request(ControlCommand.TestLayout, [action]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestLayout failed: ${raw || code}`);
    }
    const lines = raw.split("\n");
    const header = /^OK count=(\d+) watching=(\d)$/.exec(lines[0] ?? "");
    if (!header) {
      throw new Error(`TestLayout: could not parse '${raw}'`);
    }
    const rect = (m: RegExpExecArray, at: number): LayoutRect => ({
      x: parseInt(m[at], 10),
      y: parseInt(m[at + 1], 10),
      dx: parseInt(m[at + 2], 10),
      dy: parseInt(m[at + 3], 10),
    });
    const items: Record<string, LayoutItem> = {};
    const nodes: LayoutNode[] = [];
    for (const line of lines.slice(1)) {
      let m = /^item name=(\S+) visible=(\d) rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)$/.exec(line);
      if (m) {
        items[m[1]] = { visible: m[2] === "1", rect: rect(m, 3) };
        continue;
      }
      m = /^layout path=(\S+) kind=(\S+) visibility=(\d+) rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)$/.exec(line);
      if (m) {
        nodes.push({ path: m[1], kind: m[2], visibility: parseInt(m[3], 10), visible: m[3] === "0", rect: rect(m, 4) });
      }
    }
    return {
      count: parseInt(header[1], 10),
      watching: header[2] === "1",
      items,
      nodes,
      raw,
    };
  }

  // Visible virtual controls. className limits the dump to one window class.
  async virtTree(className = ""): Promise<VirtCtrlInfo[]> {
    const res = await this.request(ControlCommand.TestVirtTree, className ? [className] : []);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "");
    if (code !== 0) {
      throw new Error(`TestVirtTree failed: ${raw.trim() || code}`);
    }
    const rows: VirtCtrlInfo[] = [];
    for (const line of raw.split("\n")) {
      if (!line || line === "NONE") {
        continue;
      }
      rows.push(parseVirtLine(line));
    }
    return rows;
  }

  // Notifications are drawn over the document and linger for ~2s, so a test
  // that reads pixels would have to wait them out. Turning them off also takes
  // down any that are already showing.
  async setNotificationsEnabled(enabled: boolean): Promise<void> {
    const res = await this.request(ControlCommand.SetNotificationsEnabled, [enabled ? 1 : 0]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    if (code !== 0) {
      throw new Error(`SetNotificationsEnabled failed: ${String(res[1] ?? code)}`);
    }
  }

  // Current chapter/page and chapter table state of the front window's doc.
  async chapterInfo(): Promise<ChapterInfo> {
    const res = await this.request(ControlCommand.TestChapterInfo);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestChapterInfo failed: ${raw || code}`);
    }
    const m =
      /^OK chapter=(\d+) page=(\d+) chapterCount=(\d+) chapterPageCount=(\d+) pageCount=(\d+) hasChapters=(\d+) laidOut=(\d+) chapterUi=(\d+)$/.exec(
        raw,
      );
    if (!m) {
      throw new Error(`chapterInfo: could not parse '${raw}'`);
    }
    return {
      chapter: parseInt(m[1], 10),
      page: parseInt(m[2], 10),
      chapterCount: parseInt(m[3], 10),
      chapterPageCount: parseInt(m[4], 10),
      pageCount: parseInt(m[5], 10),
      hasChapters: m[6] === "1",
      laidOut: parseInt(m[7], 10),
      chapterUi: m[8] === "1",
    };
  }

  // Navigate to {chapter, page} (clamped) and report where it landed.
  async goToLocation(chapter: number, page: number): Promise<{ chapter: number; page: number }> {
    const res = await this.request(ControlCommand.TestGoToLocation, [chapter, page]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestGoToLocation failed: ${raw || code}`);
    }
    const m = /^OK chapter=(\d+) page=(\d+)$/.exec(raw);
    if (!m) {
      throw new Error(`goToLocation: could not parse '${raw}'`);
    }
    return { chapter: parseInt(m[1], 10), page: parseInt(m[2], 10) };
  }

  // Starts navigating to the destNo-th (1-based) TOC destination via the same
  // deferred path (GoToTocItem -> NewGoToTocLinkData -> SnapshotDestForDeferredNav
  // -> uitask) a real Bookmarks-sidebar click uses. Returns once the uitask is
  // queued, not once it has run -- poll chapterInfo()/CurrentPageNo afterward.
  async tocSidebarNav(destNo: number): Promise<void> {
    const res = await this.request(ControlCommand.TestTocSidebarNav, [destNo]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestTocSidebarNav failed: ${raw || code}`);
    }
  }

  // Creates a rectangular selection and a glyph-level text selection on page
  // 1, lays out `layoutChapter` (triggering SyncWithEngineLayout /
  // PagesRenumbered), and reports whether both survived instead of being
  // wiped (see C9 in the location-chapters plan).
  async hiddenTabGoToPage(): Promise<void> {
    const res = await this.request(ControlCommand.TestHiddenTabGoToPage, []);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestHiddenTabGoToPage failed: ${raw || code}`);
    }
  }

  // Rename File (F2) of the current document to dstPath, without the dialog
  async setChapterLayoutHold(hold: boolean): Promise<void> {
    const res = await this.request(ControlCommand.TestChapterLayoutHold, [hold ? 1 : 0]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    if (code !== 0) {
      throw new Error(`TestChapterLayoutHold failed: ${String(res[1] ?? "").trim() || code}`);
    }
  }

  async renameFile(dstPath: string): Promise<void> {
    const res = await this.request(ControlCommand.TestRenameFile, [dstPath]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    if (code !== 0) {
      throw new Error(`TestRenameFile failed: ${String(res[1] ?? "").trim() || code}`);
    }
  }

  // stops another process the way the installer does; true once it is gone
  async quitProcess(pid: number): Promise<boolean> {
    const res = await this.request(ControlCommand.TestQuitProcess, [pid]);
    return typeof res[0] === "number" && res[0] === 0;
  }

  async selectionSurvivesRenumber(
    layoutChapter: number,
  ): Promise<{ survived: boolean; pageNo: number; textSurvived: boolean }> {
    const res = await this.request(ControlCommand.TestSelectionSurvivesRenumber, [layoutChapter]);
    const raw = String(res[1] ?? "").trim();
    const m = /^OK survived=1 pageNo=(-?\d+)$/m.exec(raw);
    const textSurvived = /^textSurvived=1 /m.test(raw);
    if (m) {
      return { survived: true, pageNo: parseInt(m[1], 10), textSurvived };
    }
    return { survived: false, pageNo: -1, textSurvived };
  }

  // Toggles the idx-th (0-based) checkbox / radio widget on pageNo of the
  // current tab, as a click on it would.
  async toggleFormButton(pageNo: number, idx: number): Promise<{ toggled: boolean; before: string; after: string }> {
    const res = await this.request(ControlCommand.TestToggleFormButton, [pageNo, idx]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestToggleFormButton failed: ${raw || code}`);
    }
    const m = /^OK toggled=(\d) before='(.*)' after='(.*)' buttons=\d+$/.exec(raw);
    if (!m) {
      throw new Error(`toggleFormButton: could not parse '${raw}'`);
    }
    return { toggled: m[1] === "1", before: m[2]!, after: m[3]! };
  }

  // Seeds a glyph-level (quad) text selection on `pageNo` of the current tab
  // and reports the flat page numbers it holds. A rectangle selection is
  // null-guarded when painted; only a quad one reaches CvtToScreen unguarded.
  async seedTextSelection(pageNo: number): Promise<{ parts: number; quads: number; first: number; last: number }> {
    const res = await this.request(ControlCommand.TestSeedTextSelection, [pageNo]);
    const code = typeof res[0] === "number" ? res[0] : -1;
    const raw = String(res[1] ?? "").trim();
    if (code !== 0) {
      throw new Error(`TestSeedTextSelection failed: ${raw || code}`);
    }
    const m = /^OK parts=(\d+) quads=(\d+) first=(\d+) last=(\d+) pageCount=(\d+)$/.exec(raw);
    if (!m) {
      throw new Error(`seedTextSelection: could not parse '${raw}'`);
    }
    return {
      parts: parseInt(m[1], 10),
      quads: parseInt(m[2], 10),
      first: parseInt(m[3], 10),
      last: parseInt(m[4], 10),
    };
  }

  close(): void {
    if (this.socket.destroyed) {
      return;
    }
    this.socket.destroy();
  }
}

export function uniquePipeName(prefix = "sumatra-control"): string {
  return `${prefix}-${process.pid}-${Date.now()}-${Math.floor(Math.random() * 0x100000000).toString(16)}`;
}

// exit code SumatraPDF uses when a debug report (ReportIf) fires in a
// -for-testing run; must match kDebugReportTestExitCode in src/base/CrashHandler.cpp
export const DEBUG_REPORT_EXIT_CODE = 105;

// One process for the tests that only reopen a document. A launch that needs
// its own process ends that session first.
async function runReusedSumatra<T>(
  fn: (client: ControlClient, proc: Bun.Subprocess) => Promise<T>,
  extraArgs: string[],
  options: { defaultWindowPos?: boolean },
): Promise<T> {
  const { launchControlled } = await import("./win-automation.ts");
  const launched = await launchControlled(extraArgs, { defaultWindowPos: options.defaultWindowPos });
  let result: T | undefined;
  let fnErr: unknown;
  let fnOk = false;
  try {
    result = await fn(launched.client, launched.proc);
    fnOk = true;
  } catch (e) {
    fnErr = e;
  } finally {
    try {
      await launched.client.quit();
    } catch (e) {
      if (!launched.client.detachOnQuit) {
        await killAndWait(launched.proc);
      } else {
        console.error(`shared session release: ${(e as Error)?.message ?? e}`);
      }
    }
  }
  if (!fnOk) {
    throw fnErr;
  }
  if (launched.client.detachOnQuit) {
    return result as T;
  }
  const quitMs = 30_000 * SLOW_BUILD_FACTOR;
  const exitCode = await Promise.race([
    launched.proc.exited,
    new Promise<"timeout">((resolve) => setTimeout(() => resolve("timeout"), quitMs)),
  ]);
  if (exitCode === "timeout") {
    await killAndWait(launched.proc);
    throw new Error(`SumatraPDF did not exit within ${quitMs / 1000}s of Quit`);
  }
  if (exitCode !== 0) {
    const what = exitCode === DEBUG_REPORT_EXIT_CODE ? "debug report (ReportIf) fired" : `exit code ${exitCode}`;
    throw new Error(`SumatraPDF: ${what}`);
  }
  return result as T;
}

// fn also gets the spawned process so a test can combine control commands with
// real window messages (its pid is what finds the app's windows)
export async function withControlledSumatra<T>(
  exe: string,
  fn: (client: ControlClient, proc: Bun.Subprocess) => Promise<T>,
  extraArgs: string[] = [],
  options: {
    cwd?: string;
    env?: Record<string, string | undefined>;
    connectTimeoutMs?: number;
    // let the app place its window, for a test about the window's own size or
    // state (fullscreen, maximized, a remembered position)
    defaultWindowPos?: boolean;
  } = {},
): Promise<T> {
  const pipeName = uniquePipeName();
  // a window on the right half of the screen, out of the way: see
  // tests/winapi.ts testWindowPos()
  let posArgs: string[] = [];
  if (!options.defaultWindowPos && !extraArgs.includes("-window-pos")) {
    const p = testWindowPos();
    posArgs = ["-window-pos", `${p.dx}x${p.dy}@${p.x}x${p.y}`];
  }
  // stderr is piped: on a debug report the app writes the report text there
  // before terminating, and we surface it in the failure below. Drain it
  // immediately so a verbose ASan dump cannot fill the pipe and stall exit.
  // tests post keys and clicks directly; a held modifier would chord them
  await ensureModifierKeysUp();
  if (processReuseWanted()) {
    const { canReuseLaunch, endSharedControlledSession, hasSharedSession } = await import("./win-automation.ts");
    const join =
      !options.cwd &&
      exe === EXE &&
      canReuseLaunch(extraArgs, { defaultWindowPos: options.defaultWindowPos, env: options.env });
    if (!join && hasSharedSession()) {
      await endSharedControlledSession();
    }
    if (join) {
      return await runReusedSumatra(fn, extraArgs, options);
    }
  }
  const proc = Bun.spawn([exe, "-for-testing", ...posArgs, "-dbg-control", pipeName, ...extraArgs], {
    stdout: "ignore",
    stderr: "pipe",
    cwd: options.cwd,
    env: cleanEnv(options.env),
  });
  const stderrPromise = drainProcStderr(proc.stderr);
  let client: ControlClient | undefined;
  let killed = false;
  let result: T | undefined;
  let fnErr: unknown;
  let fnOk = false;
  try {
    client = await ControlClient.connect(pipeName, options.connectTimeoutMs ?? 10_000 * SLOW_BUILD_FACTOR);
    result = await fn(client, proc);
    fnOk = true;
  } catch (e) {
    fnErr = e;
  } finally {
    if (client) {
      try {
        await client.quit();
      } catch {
        await killAndWait(proc);
        killed = true;
      }
      client.close();
    } else {
      await killAndWait(proc);
      killed = true;
    }
  }
  // quit is graceful (CmdExit) and could in theory be blocked by a dialog;
  // don't let a test hang forever waiting for the process to go away
  const quitMs = 30_000 * SLOW_BUILD_FACTOR;
  let exitTimer: ReturnType<typeof setTimeout> | undefined;
  const exitCode = await Promise.race([
    proc.exited,
    new Promise<"timeout">((resolve) => {
      exitTimer = setTimeout(() => resolve("timeout"), quitMs);
    }),
  ]);
  clearTimeout(exitTimer);
  if (exitCode === "timeout") {
    await killAndWait(proc);
  }
  const stderrText = (await stderrPromise).trim();
  if (exitCode === "timeout") {
    const details = stderrText ? `\n${stderrText}` : "";
    throw new Error(`SumatraPDF did not exit within ${quitMs / 1000}s of Quit${details}`);
  }
  if (!fnOk) {
    if (stderrText) {
      console.error(stderrText);
    }
    throw fnErr;
  }
  // a debug report (ReportIf) or crash during the run / shutdown must fail the test
  if (!killed && exitCode !== 0) {
    const what = exitCode === DEBUG_REPORT_EXIT_CODE ? "debug report (ReportIf) fired" : `exit code ${exitCode}`;
    const details = stderrText ? `\n${stderrText}` : "";
    throw new Error(`SumatraPDF: ${what}${details}`);
  }
  return result as T;
}

export async function runControlCommand(
  exe: string,
  cmd: ControlCommand,
  args: ControlArg[] = [],
  extraArgs: string[] = [],
): Promise<ControlArg[]> {
  return await withControlledSumatra(exe, (client) => client.request(cmd, args), extraArgs);
}

if (import.meta.main) {
  const [exe, cmdName, ...args] = process.argv.slice(2);
  if (!exe || !cmdName) {
    console.log("Usage: bun tests/control.ts <SumatraPDF.exe> <ping|test-search> [args...]");
    process.exit(1);
  }
  const cmd = cmdName === "ping" ? ControlCommand.Ping : cmdName === "test-search" ? ControlCommand.TestSearch : 0;
  if (!cmd) {
    throw new Error(`unknown command: ${cmdName}`);
  }
  const res = await runControlCommand(exe, cmd, args);
  console.log(JSON.stringify(res));
}

// Polls the home page until it is ready and `pred` holds; `what` names the failure.
export async function waitForHome(
  client: ControlClient,
  pred: (h: HomeSelection) => boolean,
  what: string,
  timeoutMs = 8000,
): Promise<HomeSelection> {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const last = await client.homeSelection();
    if (last.ready && pred(last)) {
      return last;
    }
    if (Date.now() > deadline) {
      throw new Error(`${what} (last: ${last.raw})`);
    }
    await new Promise((r) => setTimeout(r, 50));
  }
}
