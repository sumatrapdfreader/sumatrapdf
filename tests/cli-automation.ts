// Exercise both stdin protocols through the shipped executable.
// Run: bun tests/cli-automation.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { existsSync, mkdirSync, mkdtempSync, readFileSync, symlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { pathToFileURL } from "node:url";
import { makePdf as makeForm } from "./form-js-no-stderr.ts";
import { EXE, makeTextPdf, pollUntil, readZip, runStandalone, tmpPath } from "./util.ts";

function run(args: string[], input: unknown[], exit = 0) {
  const lines = input.map((v) => (typeof v === "string" ? v : JSON.stringify(v)));
  const child = Bun.spawnSync([EXE, "cli", ...args], {
    stdin: Buffer.from(lines.join("\n") + "\n"),
    stdout: "pipe",
    stderr: "pipe",
  });
  assert.equal(child.exitCode, exit, child.stdout.toString() + child.stderr.toString());
  return child.stdout
    .toString()
    .trim()
    .split(/\r?\n/)
    .map((line) => JSON.parse(line));
}

function request(id: number | string, method: string, params = {}) {
  return { jsonrpc: "2.0", id, method, params };
}

function call(id: number, name: string, args: object) {
  return request(id, "tools/call", { name, arguments: args });
}

// Leave stdin open until the last reply, as a real client does.
async function windowSession(path: string) {
  const child = Bun.spawn([EXE, "-for-testing", "--mcp", path], {
    stdin: "pipe",
    stdout: "pipe",
    stderr: "ignore",
  });
  let data = "";
  const reading = (async () => {
    const decoder = new TextDecoder();
    for await (const chunk of child.stdout) data += decoder.decode(chunk, { stream: true });
  })();
  async function send(msg: object) {
    child.stdin.write(JSON.stringify(msg) + "\n");
    await child.stdin.flush();
    await pollUntil(
      () => data,
      (s) => s.includes("\n"),
    );
    const index = data.indexOf("\n");
    const reply = JSON.parse(data.slice(0, index));
    data = data.slice(index + 1);
    return reply;
  }
  try {
    await send(request(0, "initialize"));
    const list = await send(request(1, "tools/list"));
    assert.ok(list.result.tools.some((t: any) => t.name === "highlight_selection"));
    assert.ok(!list.result.tools.some((t: any) => t.name === "merge"));
    await pollUntil(
      () => send(call(2, "current_page", {})),
      (r) => r.result?.structuredContent?.page === 1,
    );
    const hit = await send(call(3, "search", { text: "hello" }));
    assert.equal(hit.result.structuredContent.count, 1);
    assert.equal((await send(call(4, "text", { file: path }))).error.code, -32602);
    assert.ok((await send(call(5, "go_to_page", { page: 99 }))).result.isError);
  } finally {
    child.stdin.end();
    child.kill();
    await child.exited;
    await reading;
  }
}

export async function testit(): Promise<void> {
  const base = mkdtempSync(tmpPath("cli-automation-"));
  const root = join(base, "docs");
  const other = join(base, "docs-other");
  const extra = join(base, "extra");
  for (const dir of [root, other, extra]) mkdirSync(dir);
  const file = "test résumé.pdf";
  const path = join(root, file);
  const pdf = makeTextPdf("hello --password-env");
  writeFileSync(path, pdf);
  writeFileSync(join(other, file), pdf);
  writeFileSync(join(extra, file), pdf);
  symlinkSync(other, join(root, "escape"), "junction");
  const [discovery] = run(["commands", "--json"], []);
  const schemas = run(
    ["batch"],
    discovery.commands.map((cmd: any) => ["schema", cmd.schema]),
  );
  assert.deepEqual(
    schemas.map((s) => s.records[0].name),
    discovery.commands.map((cmd: any) => cmd.name),
  );
  const jobs = [{ id: "i", args: ["info", path] }, "bad", ["batch"], { command: "search", args: [path, "hello"] }];
  const batch = run(["batch"], jobs, 1);
  assert.deepEqual(
    batch.map((b) => b.exit),
    [0, 2, 2, 0],
  );
  assert.equal(batch[0].id, "i");
  assert.equal(batch[0].records[0].pages, 1);
  assert.equal(batch[3].records[0].count, 1);
  const inspect = [
    "words",
    "chars",
    "blocks",
    "runs",
    "links",
    "labels",
    "forms",
    "fonts",
    "layers",
    "attachments",
    "outline",
  ];
  const inspected = run(
    ["batch"],
    inspect.map((name) => [name, path]),
  );
  assert.equal(inspected.length, inspect.length);
  assert.equal(inspected[0].records[0].words[0].text, "hello");
  assert.equal(inspected[1].records[0].chars[0].text, "h");
  assert.match(inspected[2].records[0].blocks[0].text, /hello/);
  assert.match(inspected[3].records[0].runs[0].text, /hello/);
  assert.equal(inspected[5].records[0].labels[0].page, 1);
  assert.equal(run(["batch", "--fail-fast"], jobs, 1).length, 2);

  const mcp = ["mcp", "--root", root, "--root", extra];
  const exported = run(mcp, [
    call(1, "export", { file, to: "docx", output: "book.docx" }),
    call(2, "export", { file, to: "md", output: "book.md" }),
    call(3, "export", { file, output: "book.txt" }),
    call(4, "export", { file, to: "txt", output: "bad.exe" }),
    call(5, "export", { file, to: "json", output: "book.json" }),
  ]);
  for (const reply of exported.slice(0, 3)) assert.equal(reply.result.isError, false, JSON.stringify(reply));
  assert.equal(exported[3].result.isError, true);
  assert.equal(exported[4].result.isError, false);
  const flow = JSON.parse(readFileSync(join(root, "book.json"), "utf8"));
  assert.equal(flow.schema, "sumatra.flow/1");
  assert.ok(flow.blocks.some((b: { text?: string }) => b.text?.includes("hello")));
  assert.ok(!existsSync(join(root, "bad.exe")));
  const document = readZip(readFileSync(join(root, "book.docx"))).find((e) => e.name === "word/document.xml");
  assert.ok(new TextDecoder().decode(document?.data).includes("hello"));
  for (const ext of ["md", "txt"]) assert.ok(readFileSync(join(root, "book." + ext), "utf8").includes("hello"));
  const roots = run(
    ["mcp"],
    [
      request(0, "initialize", { capabilities: { roots: {} } }),
      { jsonrpc: "2.0", method: "notifications/initialized" },
      { jsonrpc: "2.0", id: "roots-1", result: { roots: [{ uri: pathToFileURL(root).href }] } },
      call(1, "info", { file }),
      call(2, "info", { file: join(extra, file) }),
      { jsonrpc: "2.0", method: "notifications/roots/list_changed" },
      { jsonrpc: "2.0", id: "roots-2", result: { roots: [] } },
      call(3, "info", { file: path }),
    ],
  );
  assert.equal(roots[1].method, "roots/list");
  assert.equal(roots[2].result.structuredContent.pages, 1);
  assert.equal(roots[3].error.code, -32602);
  assert.equal(roots[4].method, "roots/list");
  assert.equal(roots[5].error.code, -32602);
  const extraCalls = run(mcp, [
    call(1, "crop", { file, rect: "0,0,100,100", output: "crop.pdf" }),
    call(2, "info", { file: "crop.pdf" }),
    call(3, "rotate", { file, degrees: 90, output: "turned.pdf" }),
    call(4, "repair", { file, output: "repaired.pdf" }),
    call(5, "textdiff", { before: file, after: "repaired.pdf" }),
  ]);
  for (const reply of extraCalls) assert.equal(reply.result?.isError, false, JSON.stringify(reply));
  assert.equal(extraCalls[1].result.structuredContent.pageSize.width, 100);
  assert.equal(extraCalls[4].result.structuredContent.count, 0);
  const layout = run(mcp, [
    call(1, "nup", { file, per_sheet: 2, sheet: "letter", landscape: true, gutter: 8, output: "grid.pdf" }),
    call(2, "info", { file: "grid.pdf" }),
    call(3, "booklet", { file, rtl: true, output: "booklet.pdf" }),
    call(4, "resize", { file, size: "300x500", fit: "scale", output: "small.pdf" }),
    call(5, "margins", { file: "small.pdf", all: 12, left: 36, output: "wide.pdf" }),
    call(6, "replace_pages", { base: file, revised: "wide.pdf", dry_run: true }),
    call(7, "replace_pages", { base: file, revised: "wide.pdf", match: "index", output: "revised.pdf" }),
    call(8, "info", { file: "revised.pdf" }),
    call(9, "replace_pages", { base: file, revised: join(other, file), output: "denied.pdf" }),
    call(10, "booklet", { file, output: "grid.pdf" }),
  ]);
  for (const reply of layout.slice(0, 8)) assert.equal(reply.result?.isError, false, JSON.stringify(reply));
  assert.equal(layout[1].result.structuredContent.pageSize.width, 792);
  assert.equal(layout[2].result.structuredContent.pages, 2);
  assert.equal(layout[5].result.structuredContent.matched, 1);
  assert.equal(layout[6].result.structuredContent.matched, 1);
  assert.deepEqual(layout[7].result.structuredContent.pageSize, { width: 348, height: 524 });
  for (const reply of layout.slice(8)) assert.equal(reply.error.code, -32602);
  const replies = run(mcp, [
    request("init", "initialize", { protocolVersion: "2025-06-18", capabilities: {} }),
    { jsonrpc: "2.0", method: "notifications/initialized" },
    request(0, "ping"),
    request(1, "tools/list"),
    call(2, "info", { file }),
    call(3, "search", { text: "--password-env", file, match_case: true }),
    call(4, "text", { file, pages: "9" }),
    call(5, "text", { file: join(extra, file) }),
    call(6, "merge", { files: [file, file], output: "merged.pdf" }),
    call(7, "info", { file: "merged.pdf" }),
    call(8, "render", { file, output: "p.png", dpi: 72 }),
    call(9, "annotate", { file, type: "highlight", text: "hello", output: "note.pdf" }),
    call(10, "annotations", { file: "note.pdf" }),
  ]);
  assert.equal(replies.length, 12);
  assert.equal(replies.shift().result.protocolVersion, "2025-06-18");
  assert.deepEqual(replies[0].result, {});
  const tools = replies[1].result.tools;
  assert.ok(tools.some((t: any) => t.name === "images_to_pdf"));
  assert.ok(!tools.some((t: any) => ["sign", "agent_skill", "batch", "mcp"].includes(t.name)));
  for (const reply of replies.slice(2)) {
    assert.ok(reply.result, JSON.stringify(reply));
    assert.deepEqual(JSON.parse(reply.result.content[0].text), reply.result.structuredContent);
    assert.equal(reply.result.isError, reply.id === 4, JSON.stringify(reply));
  }
  assert.equal(replies[3].result.structuredContent.count, 1);
  assert.equal(replies[7].result.structuredContent.pages, 2);
  assert.equal(replies[10].result.structuredContent.count, 1);
  assert.ok(existsSync(join(root, "p.png")));
  writeFileSync(join(root, "form.pdf"), makeForm(""));
  const edits = run(mcp, [
    call(0, "create", { count: 2, width: 300, height: 400, output: "blank.pdf" }),
    call(1, "export", { file: "blank.pdf", pages: "2", output: "export.pdf" }),
    call(2, "redact", { file, text: "hello", output: "redacted.pdf" }),
    call(3, "text", { file: "redacted.pdf" }),
    call(4, "replace", { file, text: "hello", value: "goodbye", output: "replaced.pdf" }),
    call(5, "text", { file: "replaced.pdf" }),
    call(6, "edit_text", { file, text: "hello --password-env", value: "edited", output: "edited.pdf" }),
    call(7, "move_text", { file: "edited.pdf", text: "edited", by: "10,20", output: "moved.pdf" }),
    call(8, "form", { file: "form.pdf", index: 1, value: "55", output: "filled.pdf" }),
    call(9, "forms", { file: "filled.pdf" }),
    call(10, "add_image", { file, image: "p.png", at: "50,50", output: "stamped.pdf" }),
    call(11, "add_text", { file, text: "annotation", at: "50,50", output: "comment.pdf" }),
    call(12, "images_to_pdf", { files: ["p.png"], output: "scan.pdf" }),
    call(13, "edit_image", { file: "scan.pdf", index: 1, image: "p.png", output: "new-scan.pdf" }),
    call(14, "header_footer", { file, format: "Top", position: "top-left", output: "header.pdf" }),
    call(15, "text", { file: "header.pdf" }),
  ]);
  assert.equal(edits.length, 16);
  for (const reply of edits) assert.equal(reply.result?.isError, false, JSON.stringify(reply));
  assert.equal(edits[0].result.structuredContent.pages, 2);
  assert.equal(edits[1].result.structuredContent.pages, 1);
  assert.doesNotMatch(edits[3].result.structuredContent.pages[0].text, /hello/);
  assert.match(edits[3].result.structuredContent.pages[0].text, /password-env/);
  assert.match(edits[5].result.structuredContent.pages[0].text, /goodbye/);
  assert.equal(edits[9].result.structuredContent.forms[0].text, "55");
  assert.match(edits[15].result.structuredContent.pages[0].text, /Top/);
  const props = run(mcp, [
    call(0, "metadata", { file, title: "Report", author: "Editor", output: "metadata.pdf" }),
    call(1, "info", { file: "metadata.pdf" }),
    call(2, "page_labels", { file: "blank.pdf", prefix: "A-", start: 10, output: "labeled.pdf" }),
    call(3, "labels", { file: "labeled.pdf" }),
    call(4, "link", { file, url: "https://example.com/", rect: "10,10,100,20", output: "linked.pdf" }),
    call(5, "links", { file: "linked.pdf" }),
    call(6, "attach", { file, attachment: "form.pdf", output: "attachments.pdf" }),
    call(7, "attachments", { file: "attachments.pdf" }),
    call(8, "signatures", { file }),
    call(9, "page_labels", { file: "blank.pdf", pages: "1-1", style: "R", restart: true, output: "foreword.pdf" }),
    call(10, "labels", { file: "foreword.pdf" }),
    call(11, "export", { file: "linked.pdf", output: "links.json" }),
  ]);
  for (const reply of props) assert.equal(reply.result?.isError, false, JSON.stringify(reply));
  assert.equal(props[1].result.structuredContent.title, "Report");
  assert.equal(props[1].result.structuredContent.author, "Editor");
  assert.equal(props[3].result.structuredContent.labels[1].label, "A-11");
  assert.equal(props[5].result.structuredContent.links[0].text, "https://example.com/");
  assert.equal(props[7].result.structuredContent.attachments[0].name, "form.pdf");
  assert.equal(props[8].result.structuredContent.count, 0);
  assert.equal(props[10].result.structuredContent.labels[0].label, "I");
  assert.equal(props[10].result.structuredContent.labels[1].label, "1");
  const linked = JSON.parse(readFileSync(join(root, "links.json"), "utf8"));
  assert.equal(linked.blocks[0].links[0].value, "https://example.com/");
  const visual = run(mcp, [
    call(0, "diff", { before: file, after: file }),
    call(1, "diff", { before: file, after: "redacted.pdf" }),
    call(2, "overlay", { before: file, after: "redacted.pdf", output: "over.pdf" }),
    call(3, "greyscale", { file, output: "grey.pdf" }),
    call(4, "info", { file: "grey.pdf" }),
    call(5, "print", { file: "merged.pdf", pages: "2", output: "print.pdf" }),
    call(6, "info", { file: "print.pdf" }),
  ]);
  for (const reply of visual) assert.equal(reply.result?.isError, false, JSON.stringify(reply));
  assert.equal(visual[0].result.structuredContent.count, 0);
  assert.ok(visual[1].result.structuredContent.changes[0].changedPixels > 0);
  assert.equal(visual[4].result.structuredContent.pages, 1);
  assert.equal(visual[6].result.structuredContent.pages, 1);
  const [unavailable, noJob] = run(mcp, [call(1, "printers", {}), call(2, "print", { file, printer: "test" })]);
  assert.equal(unavailable.error.code, -32602);
  assert.equal(noJob.error.code, -32602);
  if (process.platform === "win32") {
    const [device] = run(mcp, [call(1, "create", { output: "NUL.pdf" })]);
    assert.equal(device.error.code, -32602);
    const [available] = run([...mcp, "--allow-printing"], [request(1, "tools/list")]);
    const enabled = available.result.tools;
    assert.ok(enabled.some((t: any) => t.name === "printers"));
    assert.ok(enabled.find((t: any) => t.name === "print").annotations.openWorldHint);
  }
  const denied = run(mcp, [
    call(1, "info", { file: join(other, file) }),
    call(2, "info", { file: "../docs-other/" + file }),
    call(3, "info", { file: "escape/" + file }),
    call(4, "info", { file, password_env: "PATH" }),
    call(5, "render", { file, output: "escape/p.png" }),
    call(6, "render", { file, output: "p.png" }),
    call(7, "merge", { files: [file, join(other, file)], output: "no.pdf" }),
    call(8, "sign", { file }),
    call(9, "search", { file, text: "hi", whole_word: 1 }),
    call(10, "text", { file: file + "\0.pdf" }),
    call(11, "info", { file: [file] }),
    "{",
    request(12, "missing"),
    request(13, "ping"),
  ]);
  assert.equal(denied.length, 14);
  for (const reply of denied.slice(0, 11)) assert.equal(reply.error?.code, -32602, JSON.stringify(reply));
  assert.equal(denied[11].error.code, -32700);
  assert.equal(denied[12].error.code, -32601);
  assert.deepEqual(denied[13].result, {});
  assert.ok(!existsSync(join(other, "p.png")));
  const [listed, failed] = run(
    [...mcp, "--read-only"],
    [request(1, "tools/list"), call(2, "render", { file, output: "no.png" })],
  );
  assert.ok(listed.result.tools.every((t: any) => t.annotations.readOnlyHint));
  assert.ok(
    !listed.result.tools.some((t: any) => ["nup", "booklet", "resize", "margins", "replace_pages"].includes(t.name)),
  );
  assert.equal(failed.error.code, -32602);
  const [preview] = run([...mcp, "--read-only"], [call(1, "render", { file, dpi: 72 })]);
  assert.equal(preview.result.content[1].mimeType, "image/png");
  assert.equal(Buffer.from(preview.result.content[1].data, "base64").subarray(1, 4).toString(), "PNG");
  const key = join(base, "pw.txt");
  writeFileSync(key, "secret\r\nignored");
  run(["encrypt", path, "--new-password", "secret", "-o", join(root, "locked.pdf"), "--json"], []);
  const [locked] = run([...mcp, "--password-file", key], [call(1, "text", { file: "locked.pdf" })]);
  assert.match(locked.result.structuredContent.pages[0].text, /hello/);
  await windowSession(path);
  console.log("cli-automation: OK");
}

if (import.meta.main) await runStandalone(testit);
