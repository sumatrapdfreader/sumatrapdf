// #6715: ng drew custom toolbar icons (ToolbarSvgIcon) in the theme's text
// color unless each shape said fill="#rrggbb" itself: a color name, rgb(),
// style="", or a color on <svg> or <g> was ignored, so red icons were white.
//
// Each icon here is a square in a color of its own, written a different way.
// The color has to be on the screen.
//
// The menu bar's titles were also brighter in ng: with tabs in the title bar
// the original draws them in the Dark theme's DarkerTextColor.
//
// Run: bun tests/issue-6715.ts [-ng] [--no-build]
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { IS_MAC } from "./host";
import { ROOT, runStandalone, tmpPath } from "./util";
import { captureWindowPixels, sleep } from "./winapi";
import { killAndWait, launchControlled } from "./win-automation";

const SQUARE = `d="M3 3h18v18h-18z"`;

type Icon = { name: string; color: number; root: string; body: string };
const ICONS: Icon[] = [
  { name: "hex", color: 0xfa0102, root: "", body: `<path ${SQUARE} fill="#fa0102"/>` },
  { name: "name", color: 0xff00ff, root: "", body: `<path ${SQUARE} fill="magenta"/>` },
  { name: "rgb()", color: 0x03fa04, root: "", body: `<path ${SQUARE} fill="rgb(3, 250, 4)"/>` },
  { name: "style", color: 0x0506fa, root: "", body: `<path ${SQUARE} style="stroke:none; fill:#0506fa"/>` },
  { name: "on svg", color: 0xfafa07, root: `fill="#fafa07"`, body: `<path ${SQUARE}/>` },
  { name: "on g", color: 0x08fafa, root: "", body: `<g fill="#08fafa"><path ${SQUARE}/></g>` },
  {
    name: "stroke",
    color: 0xfa8009,
    root: `fill="none" stroke="#fa8009" stroke-width="18"`,
    body: `<path d="M3 12h18"/>`,
  },
];

// DarkerTextColor of the Dark theme
const MENU_TEXT = 0x9ca3af;

const SETTINGS = `UiLanguage = en
CheckForUpdates = false
RestoreSession = false
RememberOpenedFiles = false
Theme = Dark
ToolbarSize = 24
ShowMenubar = true
Shortcuts [
${ICONS.map(
  (ic) => `\t[
\t\tCmd = CmdNone
\t\tName = ${ic.name}
\t\tToolbarSvgIcon = <svg xmlns="http://www.w3.org/2000/svg" width="24" height="24" viewBox="0 0 24 24" ${ic.root}>${ic.body}</svg>
\t]`,
).join("\n")}
]
`;

// how many pixels of the window have each color, as 0xRRGGBB
function screenColors(hwnd: number): Map<number, number> {
  const counts = new Map<number, number>();
  const cap = captureWindowPixels(hwnd);
  if (!cap) return counts;
  for (let i = 0; i < cap.data.length; i += 4) {
    const c = (cap.data[i + 2]! << 16) | (cap.data[i + 1]! << 8) | cap.data[i]!;
    counts.set(c, (counts.get(c) ?? 0) + 1);
  }
  return counts;
}

export async function testit(): Promise<void> {
  const dir = tmpPath("issue-6715");
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  writeFileSync(join(dir, "SumatraPDF-settings.txt"), SETTINGS);
  const pdf = join(ROOT, "ext", "a-zlib", "zlib.3.pdf");
  const { proc, client, frame } = await launchControlled(["-appdata", dir, pdf]);
  try {
    await client.waitForRenderIdle();
    let missing: string[] = [];
    // the toolbar paints on its own time
    for (let i = 0; i < 20; i++) {
      const colors = screenColors(frame);
      missing = ICONS.filter((ic) => (colors.get(ic.color) ?? 0) < 50).map((ic) => ic.name);
      // macOS uses the system menu bar: the window draws no titles
      if (!IS_MAC && (colors.get(MENU_TEXT) ?? 0) < 10) missing.push("menu bar titles");
      if (missing.length === 0) break;
      await sleep(100);
    }
    if (missing.length > 0) {
      throw new Error(`issue-6715: not drawn in the right color: ${missing.join(", ")}`);
    }
  } finally {
    client.close();
    await killAndWait(proc);
  }
  console.log("issue-6715: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
