// #6789: switching tabs suspends Find, including the floating results list.
// Run: bun tests/issue-6789.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { writeFileSync } from "node:fs";
import { ControlCommand } from "./control.ts";
import { assemblePdf, pollUntil, runStandalone, tmpPath, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";

export function pdf(name: string, lines: string[]): string {
  const path = tmpPath(`issue-6789-${name}.pdf`);
  const pages = lines.map((_, i) => `${4 + i * 2} 0 R`);
  const data = assemblePdf([
    "<< /Type /Catalog /Pages 2 0 R >>",
    `<< /Type /Pages /Count ${pages.length} /Kids [${pages.join(" ")}] >>`,
    "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    ...lines.flatMap((line, i) => {
      const stream = `BT /F1 18 Tf 50 700 Td (${line}) Tj ET`;
      return [
        `<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Resources << /Font << /F1 3 0 R >> >> /Contents ${5 + i * 2} 0 R >>`,
        `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`,
      ];
    }),
  ]);
  writeFileSync(path, data, "latin1");
  return path;
}

async function check(mode: "compact" | "dialog" | "sidebar", isolated: boolean) {
  const floating = mode !== "compact";
  const dir = writeAppdata(
    "issue-6789",
    `SearchUIFloating = ${floating}\nSearchUISidebar = ${mode === "sidebar"}\nFindHistoryPerTab = ${isolated}`,
  );
  const a = pdf("a", ["alpha", "alpha", "alpha third"]);
  const b = pdf("b", ["beta", "beta", floating ? "beta" : "other"]);
  const { proc, client } = await launchControlled(["-appdata", dir, "-view", "single page", "-zoom", "fitpage", a, b]);
  try {
    await client.waitForRenderIdle();
    const { count } = await client.selectTab();
    assert(count >= 2);
    async function ui(action = "state") {
      const [code, text] = await client.request(ControlCommand.TestFindUiState, [action]);
      assert.equal(code, 0, String(text));
      return String(text).trim();
    }
    const history = async () => String((await client.request(ControlCommand.TestFindHistory, []))[1] ?? "").trim();
    const command = async (name: string) => {
      const [code, msg] = await client.request(ControlCommand.TestInvokeCommand, [name]);
      assert.equal(code, 0, String(msg));
    };
    async function expect(term: string, matches: number, page: number, index = page - 1) {
      const s = await pollUntil(
        () => ui(),
        (s) => s.includes(`matches=${matches} hitPage=${page} busy=0`) && s.endsWith(`term=${term}`),
        { error: (s) => `expected ${term} on page ${page}, got ${s}` },
      );
      assert(s.includes(floating ? "compact=0 floating=1" : "compact=1 floating=0"), s);
      assert(s.includes(`index=${index} `), s);
    }

    await client.selectTab(count - 2);
    await ui("search:alpha");
    await expect("alpha", 3, 1);
    await command("CmdFindNext");
    await expect("alpha", 3, 2);
    assert.equal(await ui("status"), "2 / 3");
    await client.selectTab(count - 1);
    assert.match(await ui(), /compact=0 floating=0 firstTextLen=0 matches=0 hitPage=0/);
    assert.equal(await history(), isolated ? "" : "alpha");
    // #6815: even with no matches, the reused label could show the other tab's count.
    const shown = await ui("show-all");
    assert(shown.includes(floating ? "compact=0 floating=1" : "compact=1 floating=0"), shown);
    assert(shown.includes(`sidebar=${Number(mode === "sidebar")}`), shown);
    assert.equal(await ui("status"), "", `${mode} carried the count into a fresh tab`);
    if (floating) {
      await ui("pages:1-2");
    }
    await ui("search:beta");
    await expect("beta", 2, 1);
    await command("CmdFindToggleMatchCase");
    const beta = await pollUntil(
      () => ui(),
      (s) => s.includes("case=1") && s.includes("busy=0"),
    );
    if (floating) assert.match(beta, /range=1-2 /);
    await client.selectTab(count - 2);
    await expect("alpha", 3, 2);
    assert.equal(await ui("status"), "2 / 3");
    assert.match(await ui(), /case=0/);
    assert.equal(await history(), isolated ? "alpha" : "beta\nalpha");
    if (floating) {
      const [code, info] = await client.request(ControlCommand.TestFindWindowContents, []);
      assert.equal(code, 0, String(info));
      assert.match(String(info), /term=alpha n=3 snippets=3/);
    }
    await command("CmdFindNext");
    await expect("alpha", 3, 3);
    await ui("hide-first");
    await client.selectTab(count - 1);
    assert.equal(await ui(), beta);
    await client.selectTab(count - 2);
    assert.match(await ui(), /compact=0 floating=0 firstTextLen=5 matches=0 hitPage=0/);
    await ui("show-all");
    assert.equal(await ui("status"), "", `${mode} carried the count into a reopened search`);
    // Leave before the typing delay expires. Only A should run this search.
    await ui("type:third");
    await client.selectTab(count - 1);
    assert.equal(await ui(), beta);
    await client.selectTab(count - 2);
    await expect("third", 1, 3, 0);
    await command("CmdClose");
    assert.equal(await ui(), beta);
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

export async function testit(): Promise<void> {
  await check("compact", false);
  await check("dialog", true);
  await check("sidebar", false);
}

if (import.meta.main) await runStandalone(testit);
