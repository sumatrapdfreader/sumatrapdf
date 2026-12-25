// Advanced Settings distinguishes inherited values from redundant blank enum choices.
import { strict as assert } from "node:assert";
import { ControlCommand } from "./control.ts";
import { cmdId, pollUntil, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommandSync } from "./win-automation.ts";

export async function testit(): Promise<void> {
  for (const empty of [true, false]) {
    const defaults = {
      FilePicker: "os",
      PrinterUI: "auto",
      SidebarWindowSize: "keep",
      SidebarBottomView: "favorites",
      "Annotations.TextIconType": "note",
    };
    const settings = Object.entries(defaults).map(([name, value]) => {
      const line = `${name.split(".").at(-1)} = ${empty ? "" : value.toUpperCase()}`;
      return name.includes(".") ? `Annotations [\n  ${line}\n]` : line;
    });
    // An explicit "automatic" override is different from inheriting the global layout.
    const groups = ["EBookUI", "ComicBookUI"];
    for (const group of groups) {
      settings.push(`${group} [\n  DefaultDisplayMode = ${empty ? "" : "automatic"}\n]`);
    }
    const dir = writeAppdata(`issue-6773-${empty}`, settings.join("\n"));
    const { proc, client, frame } = await launchControlled(["-appdata", dir]);
    try {
      const adv = async (action: string) => {
        const reply = await pollUntil(
          () => client.request(ControlCommand.TestAdvSettingsRows, [action, 0]),
          (r) => r[0] !== 2,
        );
        assert.equal(reply[0], 0, String(reply[1]));
        return String(reply[1] ?? "").trim();
      };
      const open = () => sendCommandSync(frame, cmdId("CmdAdvancedSettings"));
      open();
      const enums = await adv("enums");
      for (const [name, value] of Object.entries(defaults)) {
        assert(enums.toLowerCase().includes(`${name}=${value} default=${value}`.toLowerCase()), name);
      }
      for (const group of groups) {
        const label = empty ? "Use global default" : "automatic";
        assert(enums.includes(`${group}.DefaultDisplayMode=${label} default=Use global default`), group);
      }
      assert(enums.includes("Fullscreen.DisplayMode=Default behavior default=Default behavior"));
      assert.equal(
        await adv("nondefault"),
        empty
          ? "count=0"
          : [
              ...groups.map((group) => `${group}.DefaultDisplayMode=automatic default=Use global default`),
              "count=2",
            ].join("\n"),
      );
      const toggled = /toggled=(\w+) changed=1/.exec(await adv("toggle"))?.[1];
      assert(toggled, "no setting toggled");
      assert.equal(await adv("apply"), "changed=0");
      assert.equal(await adv("changed"), "changed=0 banner=0");
      const applied = await adv("nondefault");
      assert(applied.includes(`${toggled}=`), applied);
      assert.match(await adv("toggle"), /changed=1/);
      await adv("cancel");
      await pollUntil(
        () => client.request(ControlCommand.TestAdvSettingsRows, ["state"]),
        (r) => r[0] === 2,
      );
      open();
      assert.equal(await adv("nondefault"), applied);
    } finally {
      client.close();
      await killAndWait(proc);
    }
  }
}

if (import.meta.main) await runStandalone(testit);
