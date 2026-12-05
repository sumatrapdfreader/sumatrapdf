import { runAppUnitTests, runStandalone, USE_NG } from "./util.ts";

export async function testit(): Promise<void> {
  // The registry fixture uses the Win32 app's existing scratch-hive tests.
  if (!USE_NG) {
    await runAppUnitTests();
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
