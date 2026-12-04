import { IS_WIN } from "./host.ts";
import { pollUntil, runStandalone, tmpPath, USE_NG, writeAppdata } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import { withWindowThreadSuspended } from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;

  const appdata = writeAppdata("issue-6651", "DebugDetectBlockedUI = true\n");
  const log = tmpPath("issue-6651.log");
  const { proc, client, frame } = await launchControlled(["-appdata", appdata, "-log-to-file", log]);
  try {
    await client.setNotificationsEnabled(false);
    await client.waitForHomePainted();
    const readLog = () => Bun.file(log).text();
    await pollUntil(readLog, (text) => /^StartUiHangDetector: threshold 5000 ms\b/m.test(text), {
      error: "the Windows hang detector did not start with a five-second timeout",
    });
    await withWindowThreadSuspended(frame, async () => {
      await pollUntil(
        readLog,
        (text) =>
          /UI thread blocked for at least \d+ ms[^\n]*\r?\nBuild: [^\n]+\r?\nThread [\da-f]+ \(UI thread, module\+RVA\)/i.test(
            text,
          ) && /^  SumatraPDF(?:-static)?\.exe\+0x[\da-f]+ \(pc=0x[\da-f]+\)/im.test(text),
        {
          timeoutMs: 12000,
          error: (text) => `hang log lacks a symbolication-ready UI stack:\n${text.slice(-3000)}`,
        },
      );
    });
    await pollUntil(readLog, (text) => text.includes("UI thread is responsive again"));
  } finally {
    client.close();
    await killAndWait(proc);
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
