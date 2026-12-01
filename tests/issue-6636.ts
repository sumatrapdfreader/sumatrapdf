// A fast wheel burst in Fit Page can skip over the intervening comic images.
import { testComicWheelBurst } from "./issue-6144.ts";
import { runStandalone } from "./util.ts";

export async function testit(): Promise<void> {
  await testComicWheelBurst("fit-page");
}

if (import.meta.main) {
  await runStandalone(testit);
}
