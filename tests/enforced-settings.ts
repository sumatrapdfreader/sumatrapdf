import { dlopen } from "bun:ffi";
import { strict as assert } from "node:assert";
import { copyFileSync, existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { ControlCommand } from "./control.ts";
import { cmdId, EXE, USE_NG, runStandalone, tmpPath, usePreparedTestExe } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

export async function testit(): Promise<void> {
  if (process.platform !== "win32" || USE_NG) {
    return;
  }
  const shell = dlopen("shell32.dll", { IsUserAnAdmin: { args: [], returns: "i32" } });
  const admin = shell.symbols.IsUserAnAdmin() !== 0;
  shell.close();
  const dir = tmpPath("enforced-settings");
  const user = join(dir, "user");
  const settings = join(user, "SumatraPDF-settings.txt");
  const policy = join(dir, "SumatraPDF-settings-enforced.txt");
  const original = EXE;
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(user, { recursive: true });
  copyFileSync(original, join(dir, "SumatraPDF.exe"));
  const dll = join(dirname(original), "libsumatrapdf.dll");
  if (existsSync(dll)) {
    copyFileSync(dll, join(dir, "libsumatrapdf.dll"));
  }
  writeFileSync(settings, "CheckForUpdates = false\nReuseInstance = false\nShowLinks = false\nDefaultZoom = 125\n");
  writeFileSync(
    policy,
    "ShowLinks = true\nDefaultZoom = 150\nFixedPageUI.TextColor = #123456\nDisableJavaScript = true\nRememberOpenedFiles = false\nCheckForUpdates = false\nAllowExternalImages = false\nEnableTeXEnhancements = false\nRestoreSession = false\nDisableAutoLinks = true\nRememberStatePerDocument = false\n",
  );
  usePreparedTestExe(join(dir, "SumatraPDF.exe"));
  try {
    for (const enforced of [true, false]) {
      const { proc, client, frame } = await launchControlled(["-appdata", user, resolve("ext/a-zlib/zlib.3.pdf")], {
        saveSettings: true,
      });
      try {
        await client.waitForRenderIdle();
        const [, visibility] = await client.request(ControlCommand.TestCommandVisibility, [
          "CmdConfigureEnforcedSettings",
          "menu",
        ]);
        assert.match(String(visibility), admin ? /vis=show/ : /vis=hide/);
        if (!admin) {
          sendCommandSync(frame, cmdId("CmdConfigureEnforcedSettings"));
          const [status] = await client.request(ControlCommand.TestAdvSettingsRows, ["names"]);
          assert.equal(status, 2, "hidden admin editor opened via a direct command");
        } else {
          sendCommandSync(frame, cmdId("CmdConfigureEnforcedSettings"));
          const [status, names] = await client.request(ControlCommand.TestAdvSettingsRows, ["names"]);
          assert.equal(status, 0);
          assert.match(String(names), /CheckForUpdates/);
          await client.request(ControlCommand.TestAdvSettingsRows, ["cancel"]);
        }
        if (enforced) {
          sendCommandSync(frame, cmdId("CmdToggleLinks"));
          for (const name of [
            "ShowLinks",
            "DisableJavaScript",
            "RememberOpenedFiles",
            "RestoreSession",
            "EnableTeXEnhancements",
            "DisableAutoLinks",
            "RememberStatePerDocument",
            "CheckForUpdates",
            "AllowExternalImages",
            "FixedPageUI.TextColor",
          ]) {
            const [status] = await client.request(ControlCommand.TestSetSetting, [name, "false"]);
            assert.equal(status, 1, name);
          }
          const [code] = await client.request(ControlCommand.TestSetSetting, ["EscToExit", "true"]);
          assert.equal(code, 0);
          sendCommandSync(frame, cmdId("CmdDebugSaveSettings"));
          const text = readFileSync(settings, "utf8");
          assert.match(text, /ShowLinks = false/);
          assert.match(text, /DefaultZoom = 125/);
          assert.match(text, /EscToExit = true/);
          assert.ok(!text.includes("#123456"));
        }
        sendCommandSync(frame, cmdId("CmdAdvancedSettings"));
        const [code, raw] = await client.request(ControlCommand.TestAdvSettingsRows, ["nondefault"]);
        assert.equal(code, 0);
        const rows = String(raw);
        assert.equal(rows.includes("ShowLinks=true"), enforced, rows);
        assert.equal(rows.includes("DisableJavaScript=true"), enforced, rows);
        assert.ok(rows.includes(enforced ? "DefaultZoom=150" : "DefaultZoom=125"), rows);
      } finally {
        await killAndWait(proc);
      }
      if (enforced) {
        rmSync(policy);
      }
    }
  } finally {
    usePreparedTestExe(original);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
