// PageInfoLocation = bottom-overlay: the page info bar covered the bottom of
// notifications in the lower corners. They sit above it, and move when the bar
// is hidden and shown again.
//
// Run: bun tests/notif-over-page-info-bar.ts [--no-build] [-ng]
import { writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { cmdId, makePdf, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand } from "./win-automation.ts";
import { captureWindowPixels } from "./winapi.ts";

const name = "notif-over-page-info-bar";

type Rc = { x: number; y: number; dx: number; dy: number };

async function waitBar(client: ControlClient, shown: boolean): Promise<Rc> {
  const re = shown ? /place=overlay .*bar=([\d,-]+)/ : /place=none .*bar=(none)/;
  const raw = await pollUntil(
    async () => String((await client.request(ControlCommand.TestPageInfoBar, []))[1] ?? ""),
    (s) => re.test(s),
    { error: (s) => `${name}: overlay bar shown=${shown}: ${s}` },
  );
  const [x, y, dx, dy] = re.exec(raw)![1]!.split(",").map(Number);
  return { x: x!, y: y!, dx: dx!, dy: dy! };
}

async function waitHint(client: ControlClient, shown: boolean): Promise<void> {
  await pollUntil(
    async () => String((await client.request(ControlCommand.TestDisplayMode, ["next-file-hint"]))[1] ?? "").trim(),
    (m) => m.includes("b.pdf") === shown,
    { error: (m) => `${name}: next-file hint shown=${shown}: '${m}'` },
  );
}

// the right half of the bar's width, from y0 to y1 relative to the bar's top
function pixels(frame: number, bar: Rc, y0: number, y1: number): string {
  const cap = captureWindowPixels(frame);
  if (!cap) {
    throw new Error(`${name}: could not capture the window`);
  }
  const rows: string[] = [];
  const half = Math.floor(bar.dx / 2);
  for (let y = bar.y + y0; y < bar.y + y1; y++) {
    const start = (y * cap.w + bar.x + half) * 4;
    rows.push(Buffer.from(cap.data.slice(start, start + half * 4)).toString("base64"));
  }
  return rows.join("\n");
}

export async function testit(): Promise<void> {
  const dir = writeAppdata(name, "PageInfoLocation = bottom-overlay\nDefaultZoom = 50\nReuseInstance = false\n");
  for (const f of ["a.pdf", "b.pdf"]) {
    writeFileSync(join(dir, f), makePdf(1, 612, 0, 0), "latin1");
  }
  const { proc, client, frame } = await launchControlled(["-appdata", dir, join(dir, "a.pdf")]);
  try {
    await client.waitForRenderIdle();
    const bar = await waitBar(client, true);
    // the bar is 22 points, the notification's margin 8
    const k = bar.dy / 22;
    // the bar and part of the gap above it, and where the hint is
    const barAndGap = () => pixels(frame, bar, -Math.floor(5 * k), bar.dy - 1);
    const above = () => pixels(frame, bar, -Math.floor(30 * k), -Math.floor(12 * k));

    // the hint can already be up on a one-page document
    sendCommand(frame, cmdId("CmdGoToPrevPage"));
    await waitHint(client, false);
    await client.waitForRenderIdle();
    const barWithout = barAndGap();
    const aboveWithout = above();

    sendCommand(frame, cmdId("CmdGoToNextPage"));
    await waitHint(client, true);
    const checkAbove = async (when: string) => {
      await pollUntil(
        () => above() !== aboveWithout && barAndGap() === barWithout,
        (ok) => ok,
        { error: () => `${name}: ${when}: the notification is not above the page info bar` },
      );
    };
    await checkAbove("shown");

    // without the bar it goes down to the edge of the canvas
    sendCommand(frame, cmdId("CmdTogglePageInfo"));
    await waitBar(client, false);
    await pollUntil(
      () =>
        pixels(frame, bar, -Math.floor(5 * k), 0) !==
        barWithout
          .split("\n")
          .slice(0, Math.floor(5 * k))
          .join("\n"),
      (moved) => moved,
      { error: () => `${name}: the notification did not move down when the bar was hidden` },
    );
    sendCommand(frame, cmdId("CmdTogglePageInfo"));
    await waitBar(client, true);
    await checkAbove("bar shown again");
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
