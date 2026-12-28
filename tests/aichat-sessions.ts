// The AI chat session combo is filled off the UI thread: opening the Codex
// panel lists a fake $CODEX_HOME's sessions for the document's dir and
// auto-selects the most recent one.
import { copyFileSync, existsSync, readFileSync, mkdirSync, rmSync, utimesSync, writeFileSync } from "node:fs";
import { delimiter, join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { compileC, hasMsvc } from "./msvc.ts";
import { EXE, ROOT, USE_NG, cmdId, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { FRAME_CLASS, sendCommandSync } from "./win-automation.ts";
import {
  ES_MULTILINE,
  GWL_STYLE,
  VK_RETURN,
  WM_KEYDOWN,
  MK_LBUTTON,
  WM_MOUSEMOVE,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  enumChildWindows,
  getClassName,
  getParentWindow,
  getWindowLong,
  isWindowEnabled,
  isWindowVisible,
  sendMessage,
  sendText,
  waitForTopWindow,
} from "./winapi.ts";

const OLD_ID = "019a0000-0000-7000-8000-000000000001";
const NEW_ID = "019a0000-0000-7000-8000-000000000002";

// a rollout's first line is its session_meta: the session's id and cwd
function writeRollout(codexHome: string, id: string, cwd: string, mtime: Date) {
  const day = join(codexHome, "sessions", "2026", "11", "23");
  mkdirSync(day, { recursive: true });
  const path = join(day, `rollout-2026-11-23T10-00-00-${id}.jsonl`);
  const meta = { type: "session_meta", payload: { id, cwd } };
  writeFileSync(path, JSON.stringify(meta) + "\n");
  utimesSync(path, mtime, mtime);
}

export async function testit(): Promise<void> {
  if (process.platform !== "win32") return;
  if (!hasMsvc()) {
    console.log("aichat-sessions: skipped, vcvarsall.bat is not installed (needed for the mock codex.exe)");
    return;
  }
  const dir = tmpPath("aichat-sessions");
  rmSync(dir, { recursive: true, force: true });
  const docDir = join(dir, "doc");
  mkdirSync(docDir, { recursive: true });
  const pdf = join(docDir, "doc.pdf");
  copyFileSync(join(ROOT, "ext/a-zlib/zlib.3.pdf"), pdf);

  // a mock codex.exe on PATH so the panel opens
  compileC(join(ROOT, "tests/codex-provider.c"), join(dir, "codex.exe"), "aichat-sessions");

  writeRollout(dir, OLD_ID, docDir, new Date("2026-01-01T00:00:00Z"));
  writeRollout(dir, NEW_ID, docDir, new Date("2026-02-01T00:00:00Z"));
  writeRollout(dir, "019a0000-0000-7000-8000-000000000003", join(dir, "elsewhere"), new Date());
  const history = [
    { session_id: OLD_ID, ts: 1, text: "older fake session" },
    { session_id: NEW_ID, ts: 2, text: "newer fake session" },
  ];
  writeFileSync(join(dir, "history.jsonl"), history.map((h) => JSON.stringify(h)).join("\n") + "\n");

  const appdata = writeAppdata("aichat-sessions-settings", "");
  await withControlledSumatra(
    EXE,
    async (client, proc) => {
      const frame = await waitForTopWindow(proc.pid!, FRAME_CLASS);
      await client.waitForRenderIdle();
      sendCommandSync(frame, cmdId("CmdAIChatWithOpenAICodex"));
      const expected = "pending=0 sel=1\n+ New Session\nnewer fake session\nolder fake session\n";
      await pollUntil(
        async () => String((await client.request(ControlCommand.TestAIChatSessions))[1]),
        (s) => s === expected,
        { timeoutMs: 15000, error: (s) => `session combo:\n${s}\nexpected:\n${expected}` },
      );
      if (!USE_NG) {
        let input = 0;
        enumChildWindows(frame, (hwnd) => {
          if (
            isWindowVisible(hwnd) &&
            /edit/i.test(getClassName(hwnd)) &&
            getWindowLong(hwnd, GWL_STYLE) & ES_MULTILINE
          )
            input = hwnd;
          return true;
        });
        if (!input) throw new Error("Missing Codex input");
        const send = (prompt: string) => {
          sendText(input, prompt);
          sendMessage(input, WM_KEYDOWN, VK_RETURN, 0);
        };
        send("codex-stop-test");
        const running = join(docDir, "running.txt");
        const pids = await pollUntil(
          async () => (existsSync(running) ? readFileSync(running, "utf8").split(" ").map(Number) : []),
          (ids) => ids.length === 2 && ids.every((id) => id > 0),
        );
        if (isWindowEnabled(input)) throw new Error("Input stayed enabled during a Codex turn");
        const layout = String((await client.request(ControlCommand.TestLayout, ["get"]))[1]);
        const stop = /layout path=aiChat\S* kind=virtCtrlButton visibility=0 rect=(-?\d+),(-?\d+),(\d+),(\d+)/.exec(
          layout,
        );
        if (!stop) throw new Error("Stop button missing during a Codex turn");
        const panel = getParentWindow(input);
        const x = +stop[1]! + Math.floor(+stop[3]! / 2);
        const y = +stop[2]! + Math.floor(+stop[4]! / 2);
        const point = (y << 16) | (x & 0xffff);
        sendMessage(panel, WM_MOUSEMOVE, 0, point);
        sendMessage(panel, WM_LBUTTONDOWN, MK_LBUTTON, point);
        sendMessage(panel, WM_LBUTTONUP, 0, point);
        if (!isWindowEnabled(input)) throw new Error("Stop did not re-enable the Codex input");
        send("codex-after-stop");
        const resumed = join(docDir, "resumed.txt");
        await pollUntil(
          async () => existsSync(resumed) && readFileSync(resumed, "utf8"),
          (id) => id === NEW_ID,
          { error: "Codex did not resume the same session after Stop" },
        );
        for (const pid of pids) {
          await pollUntil(
            async () => {
              try {
                process.kill(pid, 0);
                return false;
              } catch {
                return true;
              }
            },
            (exited) => exited,
            { timeoutMs: 2000, error: "Stop left Codex or its tool running" },
          );
        }
      }
      await client.quit();
    },
    ["-appdata", appdata, pdf],
    {
      env: {
        ...process.env,
        CODEX_CLI_PATH: join(dir, "codex.exe"),
        PATH: dir + delimiter + process.env.PATH,
        CODEX_HOME: dir,
      },
    },
  );
}

if (import.meta.main) await runStandalone(testit);
