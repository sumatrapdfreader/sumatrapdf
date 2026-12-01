// When the process of a host that embeds SumatraPDF (Total Commander's lister)
// is killed, our windows get WM_NCDESTROY without WM_DESTROY. The canvas hid
// the home search edit, whose window was gone (debug report), and nothing
// closed the window: the process must exit cleanly.
//
// A second SumatraPDF instance serves as the host.
import { join } from "node:path";
import { IS_WIN } from "./host.ts";
import { runStandalone, USE_NG } from "./util.ts";
import { killAndWait, launchControlled, waitForExit } from "./win-automation.ts";
import { embedWindow } from "./winapi.ts";

const PDF = join(import.meta.dir, "issue-1189.pdf");

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  for (const how of ["kill", "quit"]) {
    const host = await launchControlled([PDF]);
    const guest = await launchControlled([PDF]);
    try {
      embedWindow(guest.frame, host.frame);
      await guest.client.waitForRenderIdle();
      if (how === "kill") {
        await killAndWait(host.proc);
      } else {
        await host.client.quit().catch(() => {});
      }
      const exited = await waitForExit(guest.proc);
      if (!exited || guest.proc.exitCode !== 0) {
        // 105: a debug report under -for-testing
        throw new Error(
          `embedded-host-killed: after host ${how} want the guest to exit with 0, got ${exited ? guest.proc.exitCode : "still running"}`,
        );
      }
    } finally {
      guest.client.close();
      host.client.close();
      await killAndWait(guest.proc);
      await killAndWait(host.proc);
    }
  }
  console.log("embedded-host-killed: OK");
}

if (import.meta.main) {
  await runStandalone(testit);
}
