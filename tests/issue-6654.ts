import { IS_WIN } from "./host.ts";
import { pollUntil, runStandalone, USE_NG } from "./util.ts";
import { killAndWait, launchControlled } from "./win-automation.ts";
import {
  clientToScreen,
  getClientRect,
  getExtendedFrameBounds,
  getTaskbarAutoHide,
  hasBottomAutoHideTaskbar,
  isZoomed,
  monitorRectOfWindow,
  setProcessDpiAware,
  setTaskbarAutoHide,
  showWindow,
  SW_MAXIMIZE,
  SW_RESTORE,
} from "./winapi.ts";

export async function testit(): Promise<void> {
  if (!IS_WIN || USE_NG) return;
  setProcessDpiAware();

  const wasAutoHide = getTaskbarAutoHide();
  let app: Awaited<ReturnType<typeof launchControlled>> | undefined;
  try {
    setTaskbarAutoHide(true);
    app = await launchControlled([]);
    const { frame } = app;
    if (!hasBottomAutoHideTaskbar(frame)) {
      console.log("SKIP issue-6654: this test needs an auto-hide taskbar at the bottom of the app's monitor");
      return;
    }

    showWindow(frame, SW_MAXIMIZE);
    const monitor = monitorRectOfWindow(frame);
    await pollUntil(
      () => ({ maximized: isZoomed(frame), bounds: getExtendedFrameBounds(frame) }),
      ({ maximized, bounds }) => maximized && bounds.bottom === monitor.bottom,
    );
    const clientBottom = clientToScreen(frame, 0, getClientRect(frame).bottom).y;
    if (clientBottom !== monitor.bottom - 1) {
      throw new Error(`Maximized client bottom was ${clientBottom}, expected ${monitor.bottom - 1} with auto-hide`);
    }
  } finally {
    try {
      if (app) {
        showWindow(app.frame, SW_RESTORE);
        app.client.close();
        await killAndWait(app.proc);
      }
    } finally {
      setTaskbarAutoHide(wasAutoHide);
    }
  }
}

if (import.meta.main) {
  await runStandalone(testit);
}
