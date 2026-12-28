import assert from "node:assert/strict";
import { mkdir, mkdtemp, writeFile } from "node:fs/promises";
import { basename, join } from "node:path";
import { ControlCommand, withControlledSumatra } from "./control.ts";
import { EXE, makeOneLinePdf, runStandalone, tmpPath } from "./util.ts";

type UploadPage = { UploadPageURL: string; APIKeys: { Key: string }[] };
type UploadedFile = { ID: string; UploadID: string; Name: string; Email?: string };

async function buildServer(src: string, exe: string) {
  for (const command of [
    ["bun", "run", "build"],
    ["go", "build", "-o", exe, "."],
  ]) {
    const proc = Bun.spawn(command, { cwd: src, stdout: "inherit", stderr: "inherit" });
    assert.equal(await proc.exited, 0, `SendMeAFile build failed: ${command[0]}`);
  }
}

async function checked(response: Response, expected = 200): Promise<Response> {
  if (response.status !== expected) {
    throw new Error(`${response.url} returned ${response.status}: ${await response.text()}`);
  }
  return response;
}

async function createUploadPage(server: string) {
  const email = "sendmeafile@example.com";
  await checked(
    await fetch(server + "/api/email_login_code", {
      method: "POST",
      body: new URLSearchParams({ email, turnstileToken: "unused" }),
    }),
  );
  const login = await checked(
    await fetch(server + "/api/verify_login_code", {
      method: "POST",
      body: new URLSearchParams({ email, code: "123456" }),
    }),
  );
  const cookie = login.headers.getSetCookie().at(0)?.split(";")[0];
  assert.ok(cookie, "test login did not return a cookie");
  await checked(
    await fetch(server + "/api/add_upload_config", {
      method: "POST",
      headers: { Cookie: cookie, "Content-Type": "application/json" },
      body: JSON.stringify({ Name: "SumatraPDF issue reports", EmailNotifications: "never" }),
    }),
  );
  const user = (await (await checked(await fetch(server + "/auth/user", { headers: { Cookie: cookie } }))).json()) as {
    Configs: UploadPage[];
  };
  const page = user.Configs[0];
  assert.ok(page?.UploadPageURL && page.APIKeys[0]?.Key, "test upload page is missing its API key");
  return { page, cookie };
}

export async function testit(): Promise<void> {
  const source = join(import.meta.dir, "../../hack/webapps/sendmeafile");
  if (!Bun.which("go") || !(await Bun.file(join(source, "go.mod")).exists())) {
    console.log("Install Go and check out the sibling hack repository to test SendMeAFile uploads.");
    return;
  }
  const scratch = await mkdtemp(tmpPath("issue-report-"));
  const exe = join(scratch, process.platform === "win32" ? "sendmeafile.exe" : "sendmeafile");
  await buildServer(source, exe);
  const reserved = Bun.listen({ hostname: "127.0.0.1", port: 0, socket: { data() {} } });
  const address = `127.0.0.1:${reserved.port}`;
  reserved.stop(true);
  const server = `http://${address}`;
  const service = Bun.spawn(
    [exe, "-run-prod", "-run-e2e", "-data-dir", join(scratch, "server"), "-http-addr", address],
    { stdout: "ignore", stderr: "inherit" },
  );
  try {
    const deadline = Date.now() + 15_000;
    for (;;) {
      if (service.exitCode !== null) throw new Error(`SendMeAFile exited with ${service.exitCode}`);
      if ((await fetch(server + "/ping").catch(() => undefined))?.ok) break;
      if (Date.now() >= deadline) throw new Error("SendMeAFile did not start");
      await Bun.sleep(100);
    }
    const { page, cookie } = await createUploadPage(server);
    const settingsDir = join(scratch, "settings");
    await mkdir(settingsDir);
    await writeFile(join(settingsDir, "SumatraPDF-settings.txt"), "OnlineApiKey = issue-report-test-secret\n");
    const paths = [join(scratch, "first.pdf"), join(scratch, "second.pdf")];
    for (const path of paths) await writeFile(path, makeOneLinePdf(basename(path)));
    const subject = "Report café & issue #1";
    const description = "Steps to reproduce:\n1. Open a file.\n2. Look at it.";
    const email = "first+tag&last@example.com";
    const { draft, emailDraft, currentPath } = await withControlledSumatra(
      EXE,
      async (client) => {
        const dialog = async (...args: string[]) =>
          String((await client.request(ControlCommand.TestIssueReport, args))[1] ?? "");
        const started = Date.now();
        let currentPath = "";
        while (Date.now() - started < 20_000) {
          const [, value] = await client.request(ControlCommand.TestCurrentTab);
          const match = /^path=(.+) page=[1-9]/.exec(String(value ?? ""));
          if (match) {
            currentPath = match[1];
            break;
          }
          await Bun.sleep(100);
        }
        assert.ok(currentPath, "no document finished loading");
        const waitForDraft = async (previous: string) => {
          const uploadDeadline = Date.now() + 30_000;
          while (Date.now() < uploadDeadline) {
            const draft = await dialog("result");
            if (draft && draft !== previous) return draft;
            const status = (await dialog("status")).trim();
            if (status && !status.startsWith("Preparing issue")) throw new Error(status);
            await Bun.sleep(100);
          }
          throw new Error("GitHub draft did not open after uploading");
        };
        await client.request(ControlCommand.TestInvokeCommand, ["CmdRequestFeature"]);
        assert.match(await dialog("state"), /^Request Feature\n1 1\n0 /);
        // an email with no files selected is still sent, with report.txt
        await dialog("no-files");
        await dialog("email", email);
        await dialog("submit", subject, description);
        const emailDraft = await waitForDraft("");
        for (let i = 0; i < 30 && (await dialog("state")); i++) await Bun.sleep(20);

        await client.request(ControlCommand.TestInvokeCommand, ["CmdReportBug"]);
        const [title, options, current, ...other] = (await dialog("state")).trimEnd().split("\n");
        assert.equal(title, "Report Bug");
        assert.equal(options, "1 1");
        assert.equal(current?.toLowerCase(), `0 ${currentPath}`.toLowerCase());
        assert.equal(other.filter((entry) => entry.startsWith("0 ")).length, 1, "other file should be unchecked");

        await dialog("submit", subject, "x".repeat(9000), "0");
        assert.match(await dialog("status"), /too long/);
        await dialog("email", ` ${email} `);
        await dialog("submit", subject, description, "0");
        const draft = await waitForDraft(emailDraft);
        return { draft, emailDraft, currentPath };
      },
      [
        "-appdata",
        settingsDir,
        "-sendmeafile-url",
        server,
        "-sendmeafile-api-key",
        page.APIKeys[0].Key,
        "-new-window-tabs",
        ...paths,
      ],
    );
    const url = new URL(draft);
    assert.equal(url.origin + url.pathname, "https://github.com/sumatrapdfreader/sumatrapdf/issues/new");
    assert.equal(url.searchParams.get("title"), subject);
    const body = url.searchParams.get("body") || "";
    assert.match(body, /^<details>\n<summary>Program and machine information<\/summary>/);
    assert.ok(body.includes("Build date: ") && body.includes(description));
    // one "  <w> x <h>, <scale>%" line per monitor
    const displays = /\nDisplays:\n((?: {2}\d+ x \d+.*\n)+)/.exec(body)?.[1];
    assert.ok(displays, `no Displays: section in\n${body}`);
    console.log(`Displays:\n${displays}`);
    const link = /\[Private attachments\]\(([^)]+)\)/.exec(body)?.[1];
    assert.ok(link?.startsWith(server + "/uploads/"));
    const receipt = link!.split("/").at(-1);
    const allUploads = (await (
      await checked(
        await fetch(server + "/api/get_upload_page_uploads?pageURL=" + page.UploadPageURL, {
          headers: { Cookie: cookie },
        }),
      )
    ).json()) as UploadedFile[];
    for (const file of allUploads) assert.equal(file.Email, email, `${file.Name} has the wrong email`);
    for (const text of [draft, emailDraft]) {
      assert.ok(!decodeURIComponent(text).includes(email), "the public issue shows the email");
    }
    const emailOnly = allUploads.filter((file) => file.UploadID !== receipt);
    assert.deepEqual(
      emailOnly.map((file) => file.Name),
      ["report.txt"],
    );
    const uploads = allUploads.filter((file) => file.UploadID === receipt);
    assert.deepEqual(
      uploads.map((file) => file.Name).sort(),
      ["report.txt", "SumatraPDF-log.txt", "SumatraPDF-settings.txt", basename(currentPath)].sort(),
    );
    await checked(await fetch(link!), 404);
    assert.match(
      await (await checked(await fetch(link!, { headers: { Cookie: cookie } }))).text(),
      /SumatraPDF-log\.txt/,
    );
    for (const file of uploads) {
      assert.equal(file.UploadID, receipt);
      const contents = await checked(await fetch(`${link}?file=${file.ID}`, { headers: { Cookie: cookie } }));
      if (file.Name === basename(currentPath)) {
        assert.deepEqual(
          Buffer.from(await contents.arrayBuffer()),
          Buffer.from(await Bun.file(currentPath).arrayBuffer()),
        );
      } else if (file.Name === "report.txt") {
        assert.equal(await contents.text(), `${subject}\n\n${description}`);
      } else {
        const text = await contents.text();
        assert.ok(text.length > 10, `${file.Name} was empty`);
        assert.ok(!text.includes("issue-report-test-secret"), `${file.Name} leaked a settings credential`);
        assert.ok(!text.includes(encodeURIComponent(email)), `${file.Name} has the email`);
      }
    }
  } finally {
    service.kill();
    await service.exited;
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
