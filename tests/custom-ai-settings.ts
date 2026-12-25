// Windows: configure Custom AI in Translate and use the saved credential in both dialogs.
// The mock provider gets a fresh loopback port. Never use a real provider or API key.
import { readFileSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { ControlCommand, type ControlClient } from "./control.ts";
import { cmdId, pollUntil, ROOT, runStandalone, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand, sendCommandSync } from "./win-automation.ts";
import {
  CB_SETCURSEL,
  CBN_SELCHANGE,
  enumChildWindows,
  findTopWindow,
  getClassName,
  getControlText,
  getParentWindow,
  isWindowEnabled,
  isWindowVisible,
  packCoords,
  postMessage,
  sendMessage,
  sendText,
  setProcessDpiAware,
  WM_COMMAND,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
} from "./winapi.ts";

async function control(client: ControlClient, text: string) {
  return (await pollUntil(
    async () => (await client.virtTree()).find((c) => (c.text === text || c.name === text) && isWindowEnabled(c.hwnd)),
    Boolean,
    {
      error: "Missing control: " + text,
    },
  ))!;
}

async function click(client: ControlClient, text: string) {
  const { hwnd, rect: r } = await control(client, text);
  const pt = packCoords(r.x + (r.dx >> 1), r.y + (r.dy >> 1));
  sendMessage(hwnd, WM_LBUTTONDOWN, 1, pt);
  // Opening the settings or confirming deletion runs a nested message loop.
  postMessage(hwnd, WM_LBUTTONUP, 0, pt);
}

function children(dlg: number, cls: string) {
  const list: number[] = [];
  enumChildWindows(dlg, (h) => {
    if (getParentWindow(h) === dlg && getClassName(h) === cls) list.push(h);
    return true;
  });
  return list;
}

function selectEngine(dlg: number, engine: string) {
  const combo = children(dlg, "ComboBox")[0]!;
  const count = Number(sendMessage(combo, 0x146, 0, 0)); // CB_GETCOUNT
  for (let i = 0; i < count; i++) {
    sendMessage(combo, CB_SETCURSEL, i, 0);
    if (getControlText(combo) !== engine) continue;
    sendMessage(dlg, WM_COMMAND, CBN_SELCHANGE << 16, combo);
    return;
  }
  throw new Error("Missing translation engine: " + engine);
}

export async function testit(): Promise<void> {
  if (process.platform !== "win32" || USE_NG) return;
  setProcessDpiAware();
  const secret = "test-key-" + crypto.randomUUID();
  const worker = new Worker(new URL("./custom-ai-server.ts", import.meta.url).href);
  const started = new Promise<number>((resolve) => (worker.onmessage = (e) => resolve(e.data.port)));
  worker.postMessage({ secret });
  const url = "http://127.0.0.1:" + (await started) + "/v1";
  const dir = writeAppdata("custom-ai-settings", "TranslateToLang = Chinese (Simplified)");
  const path = join(dir, "SumatraPDF-settings.txt");
  const pdf = join(ROOT, "docs/test/zlib.3.pdf");
  const start = (profile = dir, fallback = "") =>
    launchControlled(["-appdata", profile, pdf], {
      saveSettings: true,
      env: { ...process.env, CUSTOM_AI_API_KEY: fallback },
    });
  const translate = (client: ControlClient) =>
    client.request(ControlCommand.TestSelectionTranslate, [4, "English", "Chinese (Simplified)", "hello"]);
  async function expectMissingCredential(profile: string, error: string) {
    const { proc, client } = await start(profile, secret);
    try {
      const res = await translate(client);
      if (res[0] === 0 || !String(res[1]).includes("No Windows credential")) throw new Error(error);
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
  async function toggleKey(client: ControlClient, key: number, visible: boolean) {
    await click(client, "toggle-api-key");
    await pollUntil(
      () => Number(sendMessage(key, 0x00d2, 0, 0)), // EM_GETPASSWORDCHAR
      (mask) => (mask === 0) === visible,
      { error: "API key visibility did not change" },
    );
    if (visible && getControlText(key) !== secret) throw new Error("Wrong key revealed");
  }
  async function openTranslate(client: ControlClient, frame: number) {
    await client.seedTextSelection(1);
    sendCommand(frame, cmdId("CmdTranslateSelection"));
    const dlg = (await control(client, "Translate with")).hwnd;
    selectEngine(dlg, "Custom AI");
    return dlg;
  }
  async function removeKey(client: ControlClient, pid: number) {
    const dlg = (await control(client, "Delete key")).hwnd;
    const key = children(dlg, "Edit").find((h) => sendMessage(h, 0x00d2, 0, 0))!; // EM_GETPASSWORDCHAR
    await toggleKey(client, key, true);
    await toggleKey(client, key, false);
    if (getControlText(key)) throw new Error("Saved key left in the hidden edit");
    await toggleKey(client, key, true);
    await click(client, "Delete key");
    const confirm = await pollUntil(() => findTopWindow(pid, "#32770"), Boolean);
    postMessage(confirm, WM_COMMAND, 6, 0); // IDYES
    await pollUntil(
      () => getControlText(key),
      (s) => !s,
    );
    if (getControlText(key) || !sendMessage(key, 0x00d2, 0, 0)) throw new Error("Key still visible after deletion");
  }
  try {
    const { proc, client, frame } = await start();
    try {
      await client.waitForRenderIdle();
      const translateDialog = await openTranslate(client, frame);
      const source = children(translateDialog, "Edit")[0]!;
      const selected = getControlText(source);
      await click(client, "Translate");
      const setup = (await control(client, "Test connection")).hwnd;
      sendText(children(setup, "Edit")[1]!, url);
      await click(client, "Cancel");
      await control(client, "Translate with");
      if (!selected || getControlText(source) !== selected) throw new Error("Lost selection on cancel");
      await click(client, "Settings...");
      const dlg = (await control(client, "Test connection")).hwnd;
      const [, base, key, model] = children(dlg, "Edit");
      if (!model || children(dlg, "ComboBox").length) throw new Error("Expected a model ID text field");
      if (!sendMessage(key!, 0x00d2, 0, 0)) throw new Error("Expected a masked API key field");
      if (getControlText(base!)) throw new Error("Cancel saved the draft");
      sendText(base!, url);
      sendText(model, "fixture-model");
      if (getControlText(base!) !== url) throw new Error("Wrong test URL");
      sendText(key!, secret);
      await toggleKey(client, key!, true);
      await toggleKey(client, key!, false);
      await click(client, "Test connection");
      await control(client, "Connection successful.");
      if (readFileSync(path, "utf8").includes(url)) throw new Error("Test saved the draft");
      await click(client, "Save");
      await control(client, "Translate with");
      await pollUntil(
        () => readFileSync(path, "utf8"),
        (s) => s.includes("UseCredentialManager = true") && s.includes(url),
      );
    } finally {
      client.close();
      await killAndWait(proc);
    }
    const settings = readFileSync(path, "utf8");
    for (const p of [path, path + ".bak"]) {
      if (readFileSync(p, "utf8").includes(secret)) throw new Error("API key in settings");
    }
    await expectMissingCredential(writeAppdata("custom-ai-settings-copy", settings), "Key followed copied profile");
    writeFileSync(path, settings.replace(url, url + "/changed"));
    await expectMissingCredential(dir, "Key followed changed URL");
    writeFileSync(path, settings);
    const chat = await start();
    try {
      const { client, frame } = chat;
      await client.waitForRenderIdle();
      const res = await translate(client);
      if (res[0] !== 0 || !String(res[1]).includes("你好 world")) throw new Error("Saved credential failed");
      const reply = await client.request(ControlCommand.TestAIChat, [4, pdf, "hello"]);
      if (reply[0] !== 0 || !String(reply[1]).includes("你好 world")) throw new Error("Chat credential failed");
      // Chat uses the same editor and credentials as translation.
      sendCommandSync(frame, cmdId("CmdAIChatWithCustomAPI"));
      const panel = (await control(client, "custom-ai-settings")).hwnd;
      await control(client, "fixture-model");
      if (children(panel, "ComboBox").filter(isWindowVisible).length !== 1)
        throw new Error("Only the session selector should be visible for a single model");
      await click(client, "custom-ai-settings");
      const chatSettings = (await control(client, "Test connection")).hwnd;
      const [name, baseURL, chatKey, chatModel] = children(chatSettings, "Edit");
      if (getControlText(baseURL!) !== url) throw new Error("Missing translation endpoint in chat");
      await toggleKey(client, chatKey!, true);
      await toggleKey(client, chatKey!, false);
      sendText(name!, "Local AI");
      sendText(chatModel!, "chat-model");
      await click(client, "Save");
      await control(client, "chat-model");
      await pollUntil(
        () => readFileSync(path, "utf8"),
        (s) => s.includes("Name = Local AI") && s.includes("Model = chat-model"),
      );
    } finally {
      chat.client.close();
      await killAndWait(chat.proc);
    }
    const saved = readFileSync(path, "utf8");
    writeFileSync(path, saved.replace("Model = chat-model", "Model = chat-model\n Models = old-provider-model"));
    const reopened = await start();
    try {
      const { client, frame } = reopened;
      await client.waitForRenderIdle();
      await openTranslate(client, frame);
      await click(client, "Settings...");
      const api = (await control(client, "Delete key")).hwnd;
      const [apiName, apiURL, savedKey, apiModel] = children(api, "Edit");
      if (getControlText(apiName!) !== "Local AI") throw new Error("Missing chat settings in translation");
      if (getControlText(apiModel!) !== "chat-model") throw new Error("Missing chat model in translation");
      sendText(apiModel!, "fixture-model");
      await toggleKey(client, savedKey!, true);
      sendMessage(api, 0x0006, 0, 0); // WM_ACTIVATE, WA_INACTIVE
      if (getControlText(savedKey!) || !sendMessage(savedKey!, 0x00d2, 0, 0))
        throw new Error("Key visible when inactive");
      await toggleKey(client, savedKey!, true);
      sendText(apiURL!, url + "/changed");
      if (getControlText(savedKey!)) throw new Error("Revealed key followed the URL");
      sendText(apiURL!, url);
      await toggleKey(client, savedKey!, true);
      await click(client, "Save");
      await control(client, "Translate with");
      if ((await translate(client))[0] !== 0) throw new Error("Saving after reveal changed the key");
      await click(client, "Settings...");
      const replace = (await control(client, "Delete key")).hwnd;
      const [, newURL, newKey] = children(replace, "Edit");
      sendText(newURL!, url + "?second");
      sendText(newKey!, secret);
      await click(client, "Save");
      await control(client, "Translate with");
      await pollUntil(
        () => readFileSync(path, "utf8"),
        (s) => s.includes("?second") && !s.includes("old-provider-model"),
      );
      if ((await translate(client))[0] !== 0) throw new Error("New endpoint failed");
    } finally {
      reopened.client.close();
      await killAndWait(reopened.proc);
    }
    const updated = readFileSync(path, "utf8");
    writeFileSync(path, settings);
    await expectMissingCredential(dir, "Previous endpoint credential survived replacement");
    writeFileSync(path, updated);
    const final = await start();
    try {
      await final.client.waitForRenderIdle();
      await openTranslate(final.client, final.frame);
      await click(final.client, "Settings...");
      await removeKey(final.client, final.proc.pid!);
    } finally {
      final.client.close();
      await killAndWait(final.proc);
    }
    await expectMissingCredential(dir, "Deletion re-enabled the environment key");
  } finally {
    worker.terminate();
  }
}

if (import.meta.main) await runStandalone(testit);
