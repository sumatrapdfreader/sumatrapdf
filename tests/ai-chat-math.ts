// Exercise the real chat WebView2 DOM without calling an AI provider.
import assert from "node:assert/strict";
import { join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control";
import { IS_WIN } from "./host";
import { EXE, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util";

const reply = [
  "Inline $x^2$, $2x+1$ and \\(\\sqrt{y}\\).",
  "$$\\frac{a}{b}$$",
  "\\[\\begin{matrix}1&2\\\\3&4\\end{matrix}\\]",
  "$$\na\n+ b\n\n+ c\n$$",
  "Prices $5-$10 and $HOME/$USER. Escaped \\$x\\$.",
  "Code `` $x$ ` `` and [link](https://example.org/$abc$).",
  "[p. 7](#page=7) and `[p. 8](#page=8)`",
  "Bare https://example.org/$abc$ and $5 and $10.",
  "```tex\n$x$\n```",
  "~~~\n\\(x\\)\n~~~",
  "    $$x$$",
  "<script>alert(1)</script> [bad](javascript:alert(1))",
  "[notes](file:///C:/Work/My%20Notes.md) [chart](out/plot.png) [report](C:/Work/report.pdf)",
  "Invalid $\\frac{a}{$ end",
].join("\n\n");

function checkMath(html: string, count: number) {
  assert.equal(html.match(/<math\b/g)?.length ?? 0, count, html);
}

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  for (const theme of ["Light", "Dark"]) {
    const dir = writeAppdata("chat-math-" + theme, "Theme = " + theme);
    await withControlledSumatra(
      EXE,
      async (client) => {
        await client.waitForRenderIdle();
        const replay = (...args: string[]) => client.request(ControlCommand.TestAIChatReplay, args);
        async function snapshot(marker: string) {
          return pollUntil(
            async () => {
              const [code, data] = await replay("", "", "dom");
              if (code === 2) return "";
              assert.equal(code, 0);
              const [html, css] = JSON.parse(String(data));
              assert.ok(css, "Temml stylesheet missing");
              return String(html);
            },
            (html) => html.includes(marker),
            { error: (last) => "Waiting for " + marker + " in " + last },
          );
        }
        assert.equal((await replay("Math", reply))[0], 0);
        const html = await snapshot("end</p>");
        checkMath(html, 6);
        assert.ok(html.includes('<a href="#page=7">p. 7</a>'), html);
        assert.ok(html.includes("<code>[p. 8](#page=8)</code>"), html);
        for (const tag of ["msup", "msqrt", "mfrac", "mtable"]) assert.ok(html.includes("<" + tag), html);
        assert.equal(html.match(/class="math-display"/g)?.length, 3);
        assert.ok(html.includes("Prices $5-$10 and $HOME/$USER. Escaped $x$."));
        assert.equal(html.split('href="https://example.org/$abc$"').length - 1, 2);
        assert.ok(html.includes("<code>$x$ `</code>"));
        assert.ok(html.includes("$\\frac{a}{$"));
        assert.ok(html.includes("&lt;script&gt;"));
        assert.doesNotMatch(html, /<script|href="javascript:/i);
        for (const href of ["file:///C:/Work/My%20Notes.md", "out/plot.png", "C:/Work/report.pdf"]) {
          assert.ok(html.includes('href="' + href + '"'), html);
        }

        assert.equal((await replay("Stream", "\\(\\frac{1}", "stream"))[0], 0);
        checkMath(await snapshot("\\(\\frac{1}"), 0);
        assert.equal((await replay("", "{2}\\) then $x", "stream"))[0], 0);
        checkMath(await snapshot("then $x"), 1);
        assert.equal((await replay("", "^2$ done", "finish"))[0], 0);
        checkMath(await snapshot("done"), 2);
      },
      ["-appdata", dir, join(ROOT, "ext", "a-zlib", "zlib.3.pdf")],
    );
  }
}

if (import.meta.main) await runStandalone(testit);
