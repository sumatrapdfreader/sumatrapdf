// Exercise upgrades through the real settings loader and serializer in both viewers.
// Run: bun tests/settings-upgrade.ts [--no-build] [-ng]
import { strict as assert } from "node:assert";
import { readFileSync, unlinkSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { cmdId, runStandalone, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled, sendCommand, waitForExit } from "./win-automation.ts";

export async function testit(): Promise<void> {
  const dir = writeAppdata("settings-upgrade", "");
  const path = join(dir, "SumatraPDF-settings.txt");
  async function roundTrip() {
    const { proc, client, frame } = await launchControlled(["-appdata", dir], { saveSettings: true });
    try {
      sendCommand(frame, cmdId("CmdExit"));
      assert(await waitForExit(proc), "SumatraPDF did not exit");
    } finally {
      client.close();
      await killAndWait(proc);
    }
    return readFileSync(path, "utf8");
  }
  // An empty settings file still marks an existing installation. Removing
  // the file resets the app even if a backup remains.
  writeFileSync(path, "");
  assert.match(await roundTrip(), /^ThumbnailsType = legacy$/m);
  unlinkSync(path);
  const fresh = await roundTrip();
  assert.match(fresh, /^ThumbnailsType = full$/m);
  assert.match(fresh, /^TabsEqualWidth = true$/m);
  assert.match(fresh, /^FavoritesOrder = page$/m);
  assert.match(fresh, /^SearchUI = compact$/m);

  // Old prereleases could save mutually exclusive choices simultaneously.
  const old =
    "UiLanguage = en\nCheckForUpdates = false\nRestoreSession = false\n" +
    "FixedPageUI [\n HideScrollbars = true\n]\n" +
    "HomePageSortByFrequentlyRead = true\nHomePageSortBy = closed\n" +
    "SearchUISidebar = true\nSearchUIFloating = true\nShowFavorites = true\n" +
    "FavoritesManualOrder = true\nSortFavoritesByName = true\n" +
    "ShowAnnotationNotification = true\nPageInfoLocation = legacy\nLineWeightLevel = 1\n";
  writeFileSync(path, old);
  const upgraded = await roundTrip();
  assert.match(upgraded, /^ThumbnailsType = legacy$/m);
  assert.match(upgraded, /^Scrollbars = hidden$/m);
  assert.match(upgraded, /^HomePageSortBy = frequency$/m);
  assert.match(upgraded, /^SearchUI = sidebar$/m);
  assert.match(upgraded, /^FavoritesOrder = manual$/m);
  assert.match(upgraded, /^ShowSidebarBottom = true$/m);
  assert.match(upgraded, /^PageInfoLocation = notification$/m);
  assert.match(upgraded, /^ShowLineWeights = false$/m);
  assert.doesNotMatch(
    upgraded,
    /^\s*(HideScrollbars|HomePageSortByFrequentlyRead|SearchUISidebar|SearchUIFloating|ShowFavorites|FavoritesManualOrder|SortFavoritesByName|ShowAnnotationNotification) =/m,
  );

  writeFileSync(path, upgraded.replace("HomePageSortBy = frequency", "HomePageSortBy = closed"));
  assert.match(await roundTrip(), /^HomePageSortBy = closed$/m);

  writeFileSync(
    path,
    old +
      "ThumbnailsType = lastread\nScrollbars = overlay\nFavoritesOrder = name\nSearchUI = floating\nShowSidebarBottom = false\nTabsEqualWidth = false\n",
  );
  const explicit = await roundTrip();
  assert.match(explicit, /^ThumbnailsType = lastread$/m);
  assert.match(explicit, /^Scrollbars = overlay$/m);
  assert.match(explicit, /^FavoritesOrder = name$/m);
  assert.match(explicit, /^SearchUI = floating$/m);
  assert.match(explicit, /^ShowSidebarBottom = false$/m);
  assert.match(explicit, /^TabsEqualWidth = false$/m);
}
if (import.meta.main) await runStandalone(testit);
