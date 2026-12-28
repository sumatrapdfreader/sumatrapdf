// Reusable Windows API wrappers for tests, via Bun's FFI (bun:ffi).
//
// Why this exists: driving SumatraPDF for verification means finding its windows
// and posting real window messages / reading scrollbar state cross-process.
// Injected mouse-button input is dropped on the test machine, but PostMessage,
// MoveWindow and cross-process GetScrollInfo all work (see the project memory
// env-gui-automation). SetCursorPos only works while the session owns an
// unlocked desktop -- see hasInteractiveDesktop() below. These helpers wrap
// the handful of user32 calls those tests need so individual test files don't
// each re-declare the FFI.
//
// Handles (HWND) are represented as JS `number`s here. That's fine for window
// handles in practice; do not use these helpers for arbitrary 64-bit pointers.

import { unlinkSync } from "node:fs";
import { CFunction, dlopen, FFIType, JSCallback, ptr, read, toArrayBuffer } from "bun:ffi";
import { IS_MAC, IS_WIN } from "./host.ts";
import {
  macClientToScreen,
  macControlRequest,
  macCaptureClientPixels,
  macClipboardImageInfo,
  macDdeExecute,
  macFrameClientRect,
  macFrameVisible,
  macPostKeyDown,
  macPostKeyWithModifier,
  macSendMessage,
  macSendText,
  macShowWindow,
  macToolWindowMessage,
  macActivateToolWindow,
  macPlaceToolWindow,
  macToolClientRect,
  macToolInset,
  macWindow,
  macWindows,
  macWithTarget,
  TestLayout,
  type InputTarget,
} from "./mac-control.ts";
import { USE_NG } from "./util.ts";

// Windows tests talk to user32. On macOS the same helpers either use
// CoreGraphics or throw, so importing this file does not require the DLLs.
function loadDll(file: string, symbols: Parameters<typeof dlopen>[1]): ReturnType<typeof dlopen> {
  if (!IS_WIN) {
    const stub = new Proxy(
      {},
      {
        get(_target, prop) {
          return () => {
            throw new Error(`${String(prop)} (${file}) is Windows-only`);
          };
        },
      },
    );
    return { symbols: stub, close() {} } as unknown as ReturnType<typeof dlopen>;
  }
  return dlopen(file, symbols);
}

const user32 = loadDll("user32.dll", {
  EnumWindows: { args: [FFIType.function, FFIType.i64], returns: FFIType.bool },
  EnumChildWindows: { args: [FFIType.ptr, FFIType.function, FFIType.i64], returns: FFIType.bool },
  GetClassNameW: { args: [FFIType.ptr, FFIType.ptr, FFIType.i32], returns: FFIType.i32 },
  GetWindowThreadProcessId: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.u32 },
  GetWindow: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.u64 },
  PostMessageW: { args: [FFIType.ptr, FFIType.u32, FFIType.i64, FFIType.i64], returns: FFIType.bool },
  SendMessageW: { args: [FFIType.ptr, FFIType.u32, FFIType.i64, FFIType.i64], returns: FFIType.i64 },
  SendMessageTimeoutW: {
    args: [FFIType.ptr, FFIType.u32, FFIType.i64, FFIType.i64, FFIType.u32, FFIType.u32, FFIType.ptr],
    returns: FFIType.i64,
  },
  MoveWindow: {
    args: [FFIType.ptr, FFIType.i32, FFIType.i32, FFIType.i32, FFIType.i32, FFIType.bool],
    returns: FFIType.bool,
  },
  SetWindowPos: {
    args: [FFIType.ptr, FFIType.i64, FFIType.i32, FFIType.i32, FFIType.i32, FFIType.i32, FFIType.u32],
    returns: FFIType.bool,
  },
  GetWindowLongW: { args: [FFIType.ptr, FFIType.i32], returns: FFIType.i32 },
  SetParent: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.ptr },
  SetWindowLongW: { args: [FFIType.ptr, FFIType.i32, FFIType.i32], returns: FFIType.i32 },
  ShowWindow: { args: [FFIType.ptr, FFIType.i32], returns: FFIType.bool },
  InvalidateRect: { args: [FFIType.ptr, FFIType.ptr, FFIType.bool], returns: FFIType.bool },
  UpdateWindow: { args: [FFIType.ptr], returns: FFIType.bool },
  IsZoomed: { args: [FFIType.ptr], returns: FFIType.bool },
  IsIconic: { args: [FFIType.ptr], returns: FFIType.bool },
  AttachThreadInput: { args: [FFIType.u32, FFIType.u32, FFIType.bool], returns: FFIType.bool },
  GetKeyboardState: { args: [FFIType.ptr], returns: FFIType.bool },
  SetKeyboardState: { args: [FFIType.ptr], returns: FFIType.bool },
  GetClientRect: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.bool },
  GetScrollInfo: { args: [FFIType.ptr, FFIType.i32, FFIType.ptr], returns: FFIType.bool },
  SetCursorPos: { args: [FFIType.i32, FFIType.i32], returns: FFIType.bool },
  MapVirtualKeyW: { args: [FFIType.u32, FFIType.u32], returns: FFIType.u32 },
  GetAsyncKeyState: { args: [FFIType.i32], returns: FFIType.i16 },
  keybd_event: { args: [FFIType.u8, FFIType.u8, FFIType.u32, FFIType.u64], returns: FFIType.void },
  ClientToScreen: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.bool },
  GetWindowTextW: { args: [FFIType.ptr, FFIType.ptr, FFIType.i32], returns: FFIType.i32 },
  GetWindowRect: { args: [FFIType.ptr, FFIType.ptr], returns: FFIType.bool },
  MonitorFromWindow: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.u64 },
  GetMonitorInfoW: { args: [FFIType.u64, FFIType.ptr], returns: FFIType.bool },
  IsWindowVisible: { args: [FFIType.ptr], returns: FFIType.bool },
  IsWindowEnabled: { args: [FFIType.ptr], returns: FFIType.bool },
  WindowFromPoint: { args: [FFIType.i64], returns: FFIType.u64 },
  GetAncestor: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.u64 },
  SetForegroundWindow: { args: [FFIType.ptr], returns: FFIType.bool },
  GetForegroundWindow: { args: [], returns: FFIType.u64 },
  GetWindowDC: { args: [FFIType.ptr], returns: FFIType.u64 },
  ReleaseDC: { args: [FFIType.ptr, FFIType.u64], returns: FFIType.i32 },
  PrintWindow: { args: [FFIType.ptr, FFIType.u64, FFIType.u32], returns: FFIType.bool },
  GetSystemMetrics: { args: [FFIType.i32], returns: FFIType.i32 },
  SystemParametersInfoW: { args: [FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.bool },
  SetProcessDpiAwarenessContext: { args: [FFIType.i64], returns: FFIType.bool },
  GetDpiForWindow: { args: [FFIType.ptr], returns: FFIType.u32 },
  InitializeTouchInjection: { args: [FFIType.u32, FFIType.u32], returns: FFIType.bool },
  InjectTouchInput: { args: [FFIType.u32, FFIType.ptr], returns: FFIType.bool },
  CreateSyntheticPointerDevice: { args: [FFIType.u32, FFIType.u32, FFIType.u32], returns: FFIType.u64 },
  InjectSyntheticPointerInput: { args: [FFIType.u64, FFIType.ptr, FFIType.u32], returns: FFIType.bool },
  GetCursorPos: { args: [FFIType.ptr], returns: FFIType.bool },
  GetGUIThreadInfo: { args: [FFIType.u32, FFIType.ptr], returns: FFIType.bool },
  GetCursorInfo: { args: [FFIType.ptr], returns: FFIType.bool },
  GetIconInfo: { args: [FFIType.u64, FFIType.ptr], returns: FFIType.bool },
  DrawIconEx: {
    args: [
      FFIType.u64,
      FFIType.i32,
      FFIType.i32,
      FFIType.u64,
      FFIType.i32,
      FFIType.i32,
      FFIType.u32,
      FFIType.u64,
      FFIType.u32,
    ],
    returns: FFIType.bool,
  },
  FillRect: { args: [FFIType.u64, FFIType.ptr, FFIType.u64], returns: FFIType.i32 },
  GetMenuItemID: { args: [FFIType.u64, FFIType.i32], returns: FFIType.u32 },
  GetMenuItemCount: { args: [FFIType.u64], returns: FFIType.i32 },
  GetSubMenu: { args: [FFIType.u64, FFIType.i32], returns: FFIType.u64 },
  GetMenuStringW: { args: [FFIType.u64, FFIType.u32, FFIType.ptr, FFIType.i32, FFIType.u32], returns: FFIType.i32 },
  GetMenuState: { args: [FFIType.u64, FFIType.u32, FFIType.u32], returns: FFIType.u32 },
  OpenClipboard: { args: [FFIType.ptr], returns: FFIType.bool },
  IsClipboardFormatAvailable: { args: [FFIType.u32], returns: FFIType.bool },
  CloseClipboard: { args: [], returns: FFIType.bool },
  GetClipboardData: { args: [FFIType.u32], returns: FFIType.u64 },
  EnumClipboardFormats: { args: [FFIType.u32], returns: FFIType.u32 },
  EmptyClipboard: { args: [], returns: FFIType.bool },
  GetClipboardSequenceNumber: { args: [], returns: FFIType.u32 },
  SetClipboardData: { args: [FFIType.u32, FFIType.u64], returns: FFIType.u64 },
});

// GDI + GDI+ for capturing a window to a PNG (see captureWindowToPng). Capturing
// via PrintWindow works even when the window is occluded or not foreground,
// which screen-grabbing does not.
//
// HDC/HBITMAP/HGDIOBJ handles are u64 (bigint) here, NOT ptr: Bun's ptr return
// type sign-extends a 32-bit GDI handle whose high bit is set into a bogus
// 64-bit value, so the handle round-trips wrong and the calls fail intermittently.
const gdi32 = loadDll("gdi32.dll", {
  CreateCompatibleDC: { args: [FFIType.u64], returns: FFIType.u64 },
  CreateCompatibleBitmap: { args: [FFIType.u64, FFIType.i32, FFIType.i32], returns: FFIType.u64 },
  SelectObject: { args: [FFIType.u64, FFIType.u64], returns: FFIType.u64 },
  DeleteObject: { args: [FFIType.u64], returns: FFIType.bool },
  DeleteDC: { args: [FFIType.u64], returns: FFIType.bool },
  BitBlt: {
    args: [
      FFIType.u64,
      FFIType.i32,
      FFIType.i32,
      FFIType.i32,
      FFIType.i32,
      FFIType.u64,
      FFIType.i32,
      FFIType.i32,
      FFIType.u32,
    ],
    returns: FFIType.bool,
  },
  StretchBlt: {
    args: [
      FFIType.u64,
      FFIType.i32,
      FFIType.i32,
      FFIType.i32,
      FFIType.i32,
      FFIType.u64,
      FFIType.i32,
      FFIType.i32,
      FFIType.i32,
      FFIType.i32,
      FFIType.u32,
    ],
    returns: FFIType.bool,
  },
  SetStretchBltMode: { args: [FFIType.u64, FFIType.i32], returns: FFIType.i32 },
  GetPixel: { args: [FFIType.u64, FFIType.i32, FFIType.i32], returns: FFIType.u32 },
  CreateSolidBrush: { args: [FFIType.u32], returns: FFIType.u64 },
  GetObjectW: { args: [FFIType.u64, FFIType.i32, FFIType.ptr], returns: FFIType.i32 },
  CreateDIBSection: {
    args: [FFIType.u64, FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u64, FFIType.u32],
    returns: FFIType.u64,
  },
});

const shell32 = loadDll("shell32.dll", {
  SHAppBarMessage: { args: [FFIType.u32, FFIType.ptr], returns: FFIType.u64 },
});

const dwmapi = loadDll("dwmapi.dll", {
  DwmGetWindowAttribute: { args: [FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
});

const ole32 = loadDll("ole32.dll", {
  CoInitializeEx: { args: [FFIType.ptr, FFIType.u32], returns: FFIType.i32 },
  CoCreateInstance: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
});

const gdiplus = loadDll("gdiplus.dll", {
  GdiplusStartup: { args: [FFIType.ptr, FFIType.ptr, FFIType.ptr], returns: FFIType.u32 },
  GdipCreateBitmapFromHBITMAP: { args: [FFIType.u64, FFIType.u64, FFIType.ptr], returns: FFIType.u32 },
  GdipSaveImageToFile: { args: [FFIType.u64, FFIType.ptr, FFIType.ptr, FFIType.ptr], returns: FFIType.u32 },
  GdipDisposeImage: { args: [FFIType.u64], returns: FFIType.u32 },
});

const kernel32 = loadDll("kernel32.dll", {
  GetCurrentThreadId: { args: [], returns: FFIType.u32 },
  CreateProcessW: {
    args: [
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.bool,
      FFIType.u32,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
    ],
    returns: FFIType.bool,
  },
  CreateToolhelp32Snapshot: { args: [FFIType.u32, FFIType.u32], returns: FFIType.u64 },
  Process32FirstW: { args: [FFIType.u64, FFIType.ptr], returns: FFIType.bool },
  Process32NextW: { args: [FFIType.u64, FFIType.ptr], returns: FFIType.bool },
  Module32FirstW: { args: [FFIType.u64, FFIType.ptr], returns: FFIType.bool },
  Module32NextW: { args: [FFIType.u64, FFIType.ptr], returns: FFIType.bool },
  OpenThread: { args: [FFIType.u32, FFIType.bool, FFIType.u32], returns: FFIType.u64 },
  SuspendThread: { args: [FFIType.u64], returns: FFIType.u32 },
  ResumeThread: { args: [FFIType.u64], returns: FFIType.u32 },
  OpenProcess: { args: [FFIType.u32, FFIType.bool, FFIType.u32], returns: FFIType.u64 },
  TerminateProcess: { args: [FFIType.u64, FFIType.u32], returns: FFIType.bool },
  WaitForSingleObject: { args: [FFIType.u64, FFIType.u32], returns: FFIType.u32 },
  CloseHandle: { args: [FFIType.u64], returns: FFIType.bool },
  GetLastError: { args: [], returns: FFIType.u32 },
  CreateFileW: {
    args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u64],
    returns: FFIType.u64,
  },
  DeleteFileW: { args: [FFIType.ptr], returns: FFIType.bool },
  GlobalLock: { args: [FFIType.u64], returns: FFIType.ptr },
  GlobalUnlock: { args: [FFIType.u64], returns: FFIType.bool },
  GlobalSize: { args: [FFIType.u64], returns: FFIType.u64 },
  GlobalAlloc: { args: [FFIType.u32, FFIType.u64], returns: FFIType.u64 },
  GlobalFree: { args: [FFIType.u64], returns: FFIType.u64 },
});

// Authenticode helpers (mirror src/base/Crypto.cpp GetExecutableSignerTemp / IsPEFileSigned).
// crypt32 for embedded PKCS#7 signer name; wintrust for signature validity.
const crypt32 = loadDll("crypt32.dll", {
  CryptQueryObject: {
    args: [
      FFIType.u32,
      FFIType.ptr,
      FFIType.u32,
      FFIType.u32,
      FFIType.u32,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
      FFIType.ptr,
    ],
    returns: FFIType.bool,
  },
  CryptMsgGetParam: {
    args: [FFIType.u64, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.ptr],
    returns: FFIType.bool,
  },
  CryptMsgClose: { args: [FFIType.u64], returns: FFIType.bool },
  CertCloseStore: { args: [FFIType.u64, FFIType.u32], returns: FFIType.bool },
  CertFindCertificateInStore: {
    args: [FFIType.u64, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.ptr],
    returns: FFIType.ptr,
  },
  CertGetNameStringA: {
    args: [FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.ptr, FFIType.ptr, FFIType.u32],
    returns: FFIType.u32,
  },
  CertFreeCertificateContext: { args: [FFIType.ptr], returns: FFIType.bool },
});

const wintrust = loadDll("wintrust.dll", {
  WinVerifyTrust: { args: [FFIType.ptr, FFIType.ptr, FFIType.ptr], returns: FFIType.i32 },
});

const CERT_QUERY_OBJECT_FILE = 1;
const CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED = 0x400;
const CERT_QUERY_FORMAT_FLAG_BINARY = 2;
const CMSG_SIGNER_INFO_PARAM = 6;
const X509_ASN_ENCODING = 0x1;
const PKCS_7_ASN_ENCODING = 0x10000;
const CERT_FIND_SUBJECT_CERT = 11 << 16; // CERT_COMPARE_SUBJECT_CERT << CERT_COMPARE_SHIFT
const CERT_NAME_SIMPLE_DISPLAY_TYPE = 4;

// WINTRUST_ACTION_GENERIC_VERIFY_V2 = {00AAC56B-CD44-11d0-8CC2-00C04FC295EE}
const WINTRUST_ACTION_GENERIC_VERIFY_V2 = new Uint8Array([
  0x6b, 0xc5, 0xaa, 0x00, 0x44, 0xcd, 0xd0, 0x11, 0x8c, 0xc2, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee,
]);
const WTD_UI_NONE = 2;
const WTD_REVOKE_NONE = 0;
const WTD_CHOICE_FILE = 1;
const WTD_STATEACTION_IGNORE = 0;
const WTD_SAFER_FLAG = 0x100;
const ERROR_SUCCESS = 0;

// CreateProcess creation flags
const DETACHED_PROCESS = 0x00000008;
const CREATE_NEW_PROCESS_GROUP = 0x00000200;

// window messages
export const WM_CLOSE = 0x0010;
export const WM_DISPLAYCHANGE = 0x007e;
export const WM_SETTEXT = 0x000c;
export const WM_GETTEXT = 0x000d;
export const WM_GETTEXTLENGTH = 0x000e;
export const WM_KEYDOWN = 0x0100;
export const WM_KEYUP = 0x0101;
export const WM_CHAR = 0x0102;
export const WM_MOUSEMOVE = 0x0200;
export const WM_MOUSELEAVE = 0x02a3;
export const WM_LBUTTONDOWN = 0x0201;
export const WM_LBUTTONUP = 0x0202;
export const WM_LBUTTONDBLCLK = 0x0203;
export const WM_RBUTTONDOWN = 0x0204;
export const WM_RBUTTONUP = 0x0205;
export const WM_MBUTTONDOWN = 0x0207;
export const WM_CONTEXTMENU = 0x007b;
export const WM_KILLFOCUS = 0x0008;
export const WM_COMMAND = 0x0111;
export const WM_SYSCOMMAND = 0x0112;
export const CB_SETCURSEL = 0x014e;
export const CBN_SELCHANGE = 1;
export const BM_SETCHECK = 0x00f1;
export const BST_CHECKED = 1;
export const ES_MULTILINE = 0x0004;
export const SC_CLOSE = 0xf060;
export const WM_COPYDATA = 0x004a;
// virtual-key / mouse-button flags
export const MK_LBUTTON = 0x0001;
export const MK_RBUTTON = 0x0002;
export const MK_SHIFT = 0x0004;
export const MK_CONTROL = 0x0008;
export const MK_MBUTTON = 0x0010;
// virtual key codes
export const VK_RBUTTON = 0x02;
export const VK_TAB = 0x09;
export const VK_SHIFT = 0x10;
export const VK_CONTROL = 0x11;
export const VK_MENU = 0x12;
export const VK_LSHIFT = 0xa0;
export const VK_RSHIFT = 0xa1;
export const VK_LCONTROL = 0xa2;
export const VK_RCONTROL = 0xa3;
export const VK_LMENU = 0xa4;
export const VK_RMENU = 0xa5;
export const VK_RETURN = 0x0d;
export const VK_ESCAPE = 0x1b;
export const VK_SPACE = 0x20;
export const VK_NEXT = 0x22;
export const VK_END = 0x23;
export const VK_HOME = 0x24;
export const VK_LEFT = 0x25;
export const VK_UP = 0x26;
export const VK_RIGHT = 0x27;
export const VK_DOWN = 0x28;
export const VK_DELETE = 0x2e;
export const VK_F4 = 0x73;
// PrintWindow flags
export const PW_CLIENTONLY = 0x00000001;
export const PW_RENDERFULLCONTENT = 0x00000002;
export const SRCCOPY = 0x00cc0020;
export const COLORONCOLOR = 3; // StretchBlt mode: no smoothing
// ShowWindow commands
export const SW_SHOWMINNOACTIVE = 7;
export const SW_MINIMIZE = 6;
export const SW_SHOWMINIMIZED = 2;
export const SW_SHOWNOACTIVATE = 4;
export const SW_RESTORE = 9;
export const SW_MAXIMIZE = 3;
// GetSystemMetrics indices
export const SM_CXVSCROLL = 2;
export const SM_CYHSCROLL = 3;
// scrollbar bars + SCROLLINFO flags
export const SB_HORZ = 0;
export const SB_VERT = 1;
const SIF_ALL = 0x17;
// TreeView (SysTreeView32) messages / flags
export const TVM_GETNEXTITEM = 0x110a;
export const TVM_SELECTITEM = 0x110b;
export const TVM_EXPAND = 0x1102;
export const TVM_GETCOUNT = 0x1105;
export const TVM_GETITEMHEIGHT = 0x111c;
export const TVGN_ROOT = 0x0;
export const TVGN_NEXT = 0x1;
export const TVGN_CHILD = 0x4;
export const TVGN_CARET = 0x9;
export const TVGN_NEXTVISIBLE = 0x6;
export const TVGN_FIRSTVISIBLE = 0x5;
export const TVM_GETVISIBLECOUNT = 0x1110;
export const TVE_COLLAPSE = 0x1;
export const TVE_EXPAND = 0x2;

export interface Rect {
  left: number;
  top: number;
  right: number;
  bottom: number;
}

// a window position the way MoveWindow and SumatraPDF's -window-pos want it
export interface WindowPos {
  x: number;
  y: number;
  dx: number;
  dy: number;
}

const SPI_GETWORKAREA = 0x0030;
const SM_CXSCREEN = 0;
const SM_CYSCREEN = 1;

// NSScreen.visibleFrame in the same top-left space as the app's window rects.
// A fixed menu and dock guess is wrong when the dock hides or the bar is taller.
function macVisibleWorkArea(): Rect | null {
  const script = `ObjC.import("AppKit");
function rect(r) { return [r.origin.x, r.origin.y, r.size.width, r.size.height].join(","); }
var screens = $.NSScreen.screens;
var n = screens.count;
var lines = [];
for (var i = 0; i < n; i++) {
  var s = screens.objectAtIndex(i);
  lines.push(rect(s.frame) + ";" + rect(s.visibleFrame));
}
lines.join("\\n");`;
  const r = Bun.spawnSync(["osascript", "-l", "JavaScript", "-e", script], { stdout: "pipe", stderr: "pipe" });
  if (r.exitCode !== 0) {
    return null;
  }
  const rows = r.stdout
    .toString()
    .trim()
    .split("\n")
    .map((line) => line.split(";").map((part) => part.split(",").map(Number)));
  const frames = rows.filter(
    (row) => row.length === 2 && row[0]!.length === 4 && row[1]!.every((n) => Number.isFinite(n)),
  );
  if (frames.length === 0) {
    return null;
  }
  const primary = frames.find((row) => row[0]![0] === 0 && row[0]![1] === 0) ?? frames[0]!;
  const flipH = primary[0]![3]!;
  const vis = (frames[0] ?? primary)[1]!;
  const x = vis[0]!;
  const y = vis[1]!;
  const w = vis[2]!;
  const h = vis[3]!;
  const top = flipH - (y + h);
  return { left: x, top, right: x + w, bottom: top + h };
}

function macDisplaySize(): { w: number; h: number } {
  try {
    const cg = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", {
      CGMainDisplayID: { args: [], returns: FFIType.u32 },
      CGDisplayPixelsWide: { args: [FFIType.u32], returns: FFIType.u64 },
      CGDisplayPixelsHigh: { args: [FFIType.u32], returns: FFIType.u64 },
    });
    const id = cg.symbols.CGMainDisplayID();
    const w = Number(cg.symbols.CGDisplayPixelsWide(id));
    const h = Number(cg.symbols.CGDisplayPixelsHigh(id));
    if (w > 0 && h > 0) {
      return { w, h };
    }
  } catch {
    // headless, or the framework would not open
  }
  return { w: 1440, h: 900 };
}

// the desktop minus the taskbar (and any other appbar)
let macWorkArea: Rect | null = null;

export function getWorkArea(): Rect {
  if (IS_MAC) {
    if (!macWorkArea) {
      macWorkArea = macVisibleWorkArea();
    }
    if (macWorkArea) {
      return macWorkArea;
    }
    const s = macDisplaySize();
    return { left: 0, top: 25, right: s.w, bottom: Math.max(s.h - 70, 25) };
  }
  const buf = new Int32Array(4);
  if (!user32.symbols.SystemParametersInfoW(SPI_GETWORKAREA, 0, ptr(buf), 0)) {
    // no work area to be had: fall back to the whole primary screen
    return { left: 0, top: 0, right: getSystemMetrics(SM_CXSCREEN), bottom: getSystemMetrics(SM_CYSCREEN) };
  }
  return { left: buf[0]!, top: buf[1]!, right: buf[2]!, bottom: buf[3]! };
}

// A cheap fingerprint of what a window is showing: every 16th pixel, mixed
// together. Two captures with the same fingerprint are the same picture for
// our purposes, and sampling keeps it to ~30k reads instead of ~500k
export function windowFingerprint(hwnd: number): number {
  const cap = captureWindowPixels(hwnd);
  if (!cap) {
    return 0;
  }
  let h = 2166136261;
  let distinct = 0;
  let first = -1;
  for (let i = 0; i < cap.data.length; i += 64) {
    const v = cap.data[i]! | (cap.data[i + 1]! << 8) | (cap.data[i + 2]! << 16);
    if (first < 0) {
      first = v;
    } else if (v !== first && distinct === 0) {
      distinct = 1;
    }
    h = Math.imul(h ^ v, 16777619) >>> 0;
  }
  // 0 means "nothing to see": an empty capture, or one flat color (a window
  // that hasn't painted its document yet)
  return distinct ? h || 1 : 0;
}

// Wait until a window has painted something and stopped changing - which is
// what "the document finished loading and rendering" looks like from outside.
// Returns false if it never settled, so the caller can carry on rather than
// hang. Replaces sleeping for the worst case
export async function waitForWindowIdle(hwnd: number, timeoutMs = 5000, settleMs = 120): Promise<boolean> {
  const deadline = Date.now() + timeoutMs;
  let prev = -1;
  let stableSince = 0;
  while (Date.now() < deadline) {
    const fp = windowFingerprint(hwnd);
    if (fp !== 0 && fp === prev) {
      if (stableSince === 0) {
        stableSince = Date.now();
      } else if (Date.now() - stableSince >= settleMs) {
        return true;
      }
    } else {
      stableSince = 0;
    }
    prev = fp;
    await sleep(40);
  }
  return false;
}

// Where tests put the SumatraPDF window. "rightHalf" is the default and what a
// developer wants: it leaves the left half of the desktop alone and still gives
// the app a window big enough for toolbars, sidebars and dialogs.
// "workArea" is for a runner on a machine nobody is looking at, where the
// screen is small (a GitHub runner boots at 1024x768) and anything less than
// all of it is too cramped.
export type TestWindowLayout = "rightHalf" | "workArea";

let gTestWindowLayout: TestWindowLayout = "rightHalf";

// Set by the test runner (run-all.ts vs run-github-ci.ts) before running any
// test; every launch path takes its geometry from testWindowPos(), so this is
// the only knob.
export function setTestWindowLayout(layout: TestWindowLayout): void {
  gTestWindowLayout = layout;
}

export function getTestWindowLayout(): TestWindowLayout {
  return gTestWindowLayout;
}

// The right half of the work area, three quarters of its height (or all of it,
// see setTestWindowLayout). Anchored top-right, which keeps it clear of the
// taskbar's usual place and of anything at the top-left of the desktop.
export function testWindowPos(): WindowPos {
  const wa = getWorkArea();
  if (gTestWindowLayout === "workArea") {
    return { x: wa.left, y: wa.top, dx: wa.right - wa.left, dy: wa.bottom - wa.top };
  }
  const dx = Math.floor((wa.right - wa.left) / 2);
  const dy = Math.floor(((wa.bottom - wa.top) * 3) / 4);
  return { x: wa.left + dx, y: wa.top, dx, dy };
}

// Bound the viewport for tests that need scrollable pages or a fit zoom below
// the zoom cap. Half a 4K desktop is still wider than a 200% Letter page.
export function localWindowPosArg(): string {
  const wa = getWorkArea();
  const dx = Math.min(1280, Math.floor((wa.right - wa.left) / 2));
  const dy = Math.min(900, Math.floor(((wa.bottom - wa.top) * 3) / 4));
  return `${dx}x${dy}@${wa.right - dx}x${wa.top}`;
}

export function sleep(ms: number): Promise<void> {
  return Bun.sleep(ms);
}

// pack client x/y into an LPARAM the way WM_MOUSE* messages expect
export function packCoords(x: number, y: number): number {
  return ((y & 0xffff) << 16) | (x & 0xffff);
}

export function getClassName(hwnd: number): string {
  if (IS_MAC) {
    return macWindow(hwnd)?.className ?? "";
  }
  if (!IS_WIN) {
    return "";
  }
  const buf = new Uint16Array(256);
  const n = user32.symbols.GetClassNameW(hwnd, ptr(buf), 256);
  let s = "";
  for (let i = 0; i < n; i++) {
    s += String.fromCharCode(buf[i]);
  }
  return s;
}

export function getWindowPid(hwnd: number): number {
  if (IS_MAC) {
    return macWindow(hwnd)?.pid ?? 0;
  }
  const out = new Uint32Array(1);
  user32.symbols.GetWindowThreadProcessId(hwnd, ptr(out));
  return out[0];
}

export function getWindowThreadId(hwnd: number): number {
  if (IS_MAC) {
    return 0;
  }
  return user32.symbols.GetWindowThreadProcessId(hwnd, null);
}

export async function withWindowThreadSuspended<T>(hwnd: number, run: () => Promise<T>): Promise<T> {
  const THREAD_SUSPEND_RESUME = 0x0002;
  const invalidSuspendCount = 0xffffffff;
  const handle = kernel32.symbols.OpenThread(THREAD_SUSPEND_RESUME, false, getWindowThreadId(hwnd));
  if (!handle) throw new Error("OpenThread failed");
  try {
    if (kernel32.symbols.SuspendThread(handle) === invalidSuspendCount) throw new Error("SuspendThread failed");
    try {
      return await run();
    } finally {
      if (kernel32.symbols.ResumeThread(handle) === invalidSuspendCount) throw new Error("ResumeThread failed");
    }
  } finally {
    kernel32.symbols.CloseHandle(handle);
  }
}

// GetFocus() and GetCapture() only report state for the calling thread.
// GUITHREADINFO has focus at offset 16 and capture at offset 24 on x64.
function guiThreadInfo(hwnd: number): DataView | null {
  const tid = getWindowThreadId(hwnd);
  const buf = new ArrayBuffer(72);
  const dv = new DataView(buf);
  dv.setUint32(0, 72, true);
  if (!user32.symbols.GetGUIThreadInfo(tid, ptr(buf))) {
    return null;
  }
  return dv;
}

export function getFocusedHwnd(hwnd: number): number {
  return IS_MAC ? hwnd : Number(guiThreadInfo(hwnd)?.getBigUint64(16, true) ?? 0n);
}

export function getCapturedHwnd(hwnd: number): number {
  return IS_WIN ? Number(guiThreadInfo(hwnd)?.getBigUint64(24, true) ?? 0n) : 0;
}

// visit returns false to stop enumeration early
export function enumWindows(visit: (hwnd: number) => boolean): void {
  // macOS: the frames of the app the test is connected to
  if (IS_MAC) {
    for (const w of macWindows()) {
      if (!visit(w.hwnd)) {
        return;
      }
    }
    return;
  }
  if (!IS_WIN) {
    return;
  }
  const cb = new JSCallback((hwnd: number) => visit(hwnd), {
    args: [FFIType.ptr, FFIType.i64],
    returns: FFIType.bool,
  });
  try {
    user32.symbols.EnumWindows(cb, 0n);
  } finally {
    cb.close();
  }
}

export function enumChildWindows(parent: number, visit: (hwnd: number) => boolean): void {
  if (!IS_WIN) {
    return;
  }
  const cb = new JSCallback((hwnd: number) => visit(hwnd), {
    args: [FFIType.ptr, FFIType.i64],
    returns: FFIType.bool,
  });
  try {
    user32.symbols.EnumChildWindows(parent, cb, 0n);
  } finally {
    cb.close();
  }
}

// find a top-level window of a given process and window class (0 if none)
export function findTopWindow(pid: number, className: string): number {
  let found = 0;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && getClassName(hwnd) === className) {
      found = hwnd;
      return false;
    }
    return true;
  });
  return found;
}

// Puts a process's visible top-level windows above every non-topmost window,
// without activating them. Injected touch and pen input goes to whatever window
// is under the point, so a window in front (a terminal) would get it instead.
export function raiseProcessWindows(pid: number): void {
  if (IS_MAC) {
    return;
  }
  const flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
  enumWindows((hwnd) => {
    if (getWindowPid(hwnd) === pid && isWindowVisible(hwnd)) {
      // topmost lifts it over everything; not-topmost keeps it at the top of the normal band
      user32.symbols.SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, flags);
      user32.symbols.SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
    }
    return true;
  });
}

// find a descendant window of a given class (0 if none)
export function findChildWindow(parent: number, className: string): number {
  let found = 0;
  enumChildWindows(parent, (hwnd) => {
    if (getClassName(hwnd) === className) {
      found = hwnd;
      return false;
    }
    return true;
  });
  return found;
}

export function findVisibleChildWindow(parent: number, className: string): number {
  let found = 0;
  enumChildWindows(parent, (hwnd) => {
    if (getClassName(hwnd) === className && isWindowVisible(hwnd)) {
      found = hwnd;
      return false;
    }
    return true;
  });
  return found;
}

// poll for findTopWindow until it appears or timeout (returns 0 on timeout)
export async function waitForTopWindow(pid: number, className: string, timeoutMs = 12000): Promise<number> {
  // macOS has no HWND. 1 is the frame sentinel. Any other class still times out.
  if (IS_MAC && className === "GpuiSystemMonitor") {
    return 1;
  }
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    const h = findTopWindow(pid, className);
    if (h) {
      return h;
    }
    await sleep(200);
  }
  return 0;
}

export async function waitForChildWindow(parent: number, className: string, timeoutMs = 8000): Promise<number> {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    const h = findChildWindow(parent, className);
    if (h) {
      return h;
    }
    await sleep(200);
  }
  return 0;
}

export function getClientRect(hwnd: number): Rect {
  if (IS_MAC) {
    return macToolClientRect(hwnd) ?? macWithTarget(hwnd, macFrameClientRect);
  }
  const buf = new Int32Array(4);
  user32.symbols.GetClientRect(hwnd, ptr(buf));
  return { left: buf[0], top: buf[1], right: buf[2], bottom: buf[3] };
}

export function clientToScreen(hwnd: number, x: number, y: number): { x: number; y: number } {
  if (IS_MAC) {
    const w = macWindow(hwnd);
    if (w?.toolName) {
      const inset = macToolInset(hwnd);
      return { x: w.rect.left + inset.x + x, y: w.rect.top + inset.y + y };
    }
    return macWithTarget(hwnd, () => macClientToScreen(x, y));
  }
  const buf = new Int32Array([x, y]);
  user32.symbols.ClientToScreen(hwnd, ptr(buf));
  return { x: buf[0], y: buf[1] };
}

// full SCROLLINFO for a window scrollbar (SIF_ALL)
export function getScrollInfo(
  hwnd: number,
  bar: number = SB_VERT,
): { min: number; max: number; page: number; pos: number; trackPos: number } {
  if (IS_MAC || USE_NG) {
    const text = String(macControlRequest(TestLayout, [])[1] ?? "");
    const key = bar === SB_HORZ ? "scrollH" : "scrollV";
    const m = new RegExp(`${key} pos=(-?\\d+) min=(-?\\d+) max=(-?\\d+) page=(-?\\d+)`).exec(text);
    if (!m) {
      throw new Error(`GetScrollInfo: no ${key} in layout`);
    }
    const pos = Number(m[1]);
    return { pos, min: Number(m[2]), max: Number(m[3]), page: Number(m[4]), trackPos: pos };
  }
  const buf = new Uint8Array(28);
  const dv = new DataView(buf.buffer);
  dv.setUint32(0, 28, true); // cbSize
  dv.setUint32(4, SIF_ALL, true); // fMask
  user32.symbols.GetScrollInfo(hwnd, bar, ptr(buf));
  return {
    min: dv.getInt32(8, true), // nMin
    max: dv.getInt32(12, true), // nMax
    page: dv.getUint32(16, true), // nPage
    pos: dv.getInt32(20, true), // nPos
    trackPos: dv.getInt32(24, true), // nTrackPos
  };
}

// read the current scroll position (nPos) of a window's scrollbar
export function getScrollPos(hwnd: number, bar: number = SB_VERT): number {
  return getScrollInfo(hwnd, bar).pos;
}

const WM_RBUTTONDBLCLK = 0x0206;
export const WM_MBUTTONUP = 0x0208;
const WM_MBUTTONDBLCLK = 0x0209;
export const WM_MOUSEWHEEL = 0x020a;
const WM_MOUSEHWHEEL = 0x020e;
const NG_INPUT_MSGS = new Set([
  WM_MOUSEMOVE,
  WM_LBUTTONDOWN,
  WM_LBUTTONUP,
  WM_LBUTTONDBLCLK,
  WM_RBUTTONDOWN,
  WM_RBUTTONUP,
  WM_RBUTTONDBLCLK,
  WM_MBUTTONDOWN,
  WM_MBUTTONUP,
  WM_MBUTTONDBLCLK,
  WM_MOUSEWHEEL,
  WM_MOUSEHWHEEL,
  WM_KEYDOWN,
  WM_KEYUP,
  WM_CHAR,
]);
const NG_GPUI_CLASS = "GpuiSystemMonitor";

function isNgGpuiWindow(hwnd: number): boolean {
  return USE_NG && !IS_MAC && getClassName(hwnd) === NG_GPUI_CLASS;
}

// ng on Windows: a frame and a tool window are gpui windows, so mouse and key
// input aimed at them goes through the control channel, as on macOS. Native
// windows (message boxes, file dialogs) get the message.
export function ngInputTarget(hwnd: number): InputTarget | undefined {
  if (!isNgGpuiWindow(hwnd)) {
    return undefined;
  }
  const target = hwnd;
  const screenToClient = (x: number, y: number) => {
    const o = clientToScreen(target, 0, 0);
    return { x: x - o.x, y: y - o.y };
  };
  // a tool window is owned by its frame; the frame's document is not in it
  if (!getWindowOwner(target)) {
    return { hwnd: target, screenToClient };
  }
  const clientCenter = () => {
    const rc = getClientRect(target);
    return { x: Math.round((rc.left + rc.right) / 2), y: Math.round((rc.top + rc.bottom) / 2) };
  };
  return { hwnd: target, screenToClient, clientCenter };
}

const MAPVK_VK_TO_CHAR = 2;

// the character TranslateMessage makes of an unshifted key, 0 for none
function keyChar(vk: number): number {
  const ch = user32.symbols.MapVirtualKeyW(vk, MAPVK_VK_TO_CHAR) & 0xffff;
  // letters come back upper case
  return ch >= 0x41 && ch <= 0x5a ? ch + 0x20 : ch;
}

function ngInput(
  hwnd: number,
  msg: number,
  wParam: number | bigint,
  lParam: number | bigint,
  posted: boolean,
): boolean {
  if (!NG_INPUT_MSGS.has(msg)) {
    return false;
  }
  const target = ngInputTarget(hwnd);
  if (!target) {
    return false;
  }
  const eaten = macSendMessage(msg, wParam, lParam, target);
  // the message loop's TranslateMessage: a posted key types its character
  // unless the key was handled
  if (posted && msg === WM_KEYDOWN && eaten === 0n) {
    const ch = keyChar(Number(BigInt(wParam) & 0xffffn));
    if (ch) {
      macSendMessage(WM_CHAR, ch, 0, target);
    }
  }
  return true;
}

export function postMessage(hwnd: number, msg: number, wParam: number, lParam: number): boolean {
  if (ngInput(hwnd, msg, wParam, lParam, true)) {
    return true;
  }
  if (IS_MAC) {
    // 1000 and up: a tool window. One that is gone drops the message, as Windows does
    if (hwnd >= 1000) {
      const tw = macWindow(hwnd)?.toolName;
      if (tw) {
        macToolWindowMessage(tw, msg, wParam, lParam);
      }
      return !!tw;
    }
    macWithTarget(hwnd, () => {
      if (msg === WM_KEYDOWN) {
        macPostKeyDown(wParam, lParam);
      } else {
        macSendMessage(msg, wParam, lParam);
      }
    });
    return true;
  }
  return user32.symbols.PostMessageW(hwnd, msg, BigInt(wParam), BigInt(lParam));
}

// Post a character to a main window. The app drops a char it sees as a chord
// (Ctrl+v, Alt+v), and it reads the modifiers from the real key state, so a
// Ctrl that went down while its window was in front silently eats the char.
// Posting a key-up does not clear that state (only injected input does), so
// release the modifiers for real first.
export async function postChar(hwnd: number, ch: string): Promise<boolean> {
  await ensureModifierKeysUp();
  return postMessage(hwnd, WM_CHAR, ch.charCodeAt(0), 0);
}

// SendMessage is synchronous: use it when you need the return value, or need the
// target window to finish handling the message before reading state. Returns the
// LRESULT as a bigint -- TreeView messages return HTREEITEM pointers that can
// exceed 2^53, so they must not be coerced to a JS number.
const WM_NULL = 0x0000;

// whether hwnd's thread answers a WM_NULL within timeoutMs: false while it's busy
export function windowResponds(hwnd: number, timeoutMs: number): boolean {
  return user32.symbols.SendMessageTimeoutW(hwnd, WM_NULL, 0n, 0n, 0, timeoutMs, null) !== 0n;
}

export function sendMessage(hwnd: number, msg: number, wParam: number | bigint, lParam: number | bigint): bigint {
  if (ngInput(hwnd, msg, wParam, lParam, false)) {
    return 0n;
  }
  if (IS_MAC) {
    if (hwnd >= 1000) {
      const tw = macWindow(hwnd)?.toolName;
      return tw ? macToolWindowMessage(tw, msg, wParam, lParam) : 0n;
    }
    return macWithTarget(hwnd, () => macSendMessage(msg, wParam, lParam));
  }
  return user32.symbols.SendMessageW(hwnd, msg, BigInt(wParam), BigInt(lParam)) as bigint;
}

// Send a null-terminated UTF-16 WM_COPYDATA payload. COPYDATASTRUCT is 24
// bytes on x64: ULONG_PTR dwData, DWORD cbData + padding, PVOID lpData.
export function sendCopyDataW(hwnd: number, dataId: number, text: string): bigint {
  if (IS_MAC) {
    return macDdeExecute(dataId, text);
  }
  const payload = wideZ(text);
  const cds = new Uint8Array(24);
  const view = new DataView(cds.buffer);
  view.setBigUint64(0, BigInt(dataId), true);
  view.setUint32(8, payload.byteLength, true);
  view.setBigUint64(16, BigInt(ptr(payload)), true);
  return sendMessage(hwnd, WM_COPYDATA, 0, BigInt(ptr(cds)));
}

// Same payload, but returns when the window has not answered. A modal dialog
// runs on that thread, and a plain SendMessage would block the suite.
const SMTO_ABORTIFHUNG = 0x0002;

export function sendCopyDataWTimeout(hwnd: number, dataId: number, text: string, timeoutMs: number): boolean {
  if (IS_MAC) {
    return sendCopyDataW(hwnd, dataId, text) !== 0n;
  }
  const payload = wideZ(text);
  const cds = new Uint8Array(24);
  const view = new DataView(cds.buffer);
  view.setBigUint64(0, BigInt(dataId), true);
  view.setUint32(8, payload.byteLength, true);
  view.setBigUint64(16, BigInt(ptr(payload)), true);
  const ret = user32.symbols.SendMessageTimeoutW(
    hwnd,
    WM_COPYDATA,
    0n,
    BigInt(ptr(cds)),
    SMTO_ABORTIFHUNG,
    timeoutMs,
    null,
  );
  return ret !== 0n;
}

// The reuse-instance open request (kCopyDataOpen): u32 newWindow, then the
// UTF-8 path, NUL-terminated. The receiver loads it after replying.
export function sendOpenCopyData(hwnd: number, path: string, newWindow = 0): bigint {
  const kCopyDataOpen = 0x4f70656e;
  const utf8 = new TextEncoder().encode(path + "\0");
  const payload = new Uint8Array(4 + utf8.byteLength);
  new DataView(payload.buffer).setUint32(0, newWindow, true);
  payload.set(utf8, 4);
  const cds = new Uint8Array(24);
  const view = new DataView(cds.buffer);
  view.setBigUint64(0, BigInt(kCopyDataOpen), true);
  view.setUint32(8, payload.byteLength, true);
  view.setBigUint64(16, BigInt(ptr(payload)), true);
  return sendMessage(hwnd, WM_COPYDATA, 0, BigInt(ptr(cds)));
}

// --- TreeView (SysTreeView32) helpers; item handles are opaque bigints ---

export function treeGetNextItem(tree: number, flag: number, item: bigint = 0n): bigint {
  return sendMessage(tree, TVM_GETNEXTITEM, flag, item);
}

export function treeGetRoot(tree: number): bigint {
  return treeGetNextItem(tree, TVGN_ROOT, 0n);
}

export function treeGetSelection(tree: number): bigint {
  return treeGetNextItem(tree, TVGN_CARET, 0n);
}

export function treeClearSelection(tree: number): void {
  sendMessage(tree, TVM_SELECTITEM, TVGN_CARET, 0);
}

export function treeExpand(tree: number, action: number, item: bigint): void {
  sendMessage(tree, TVM_EXPAND, action, item);
}

export function treeExpandRecursively(tree: number, action: number, item = treeGetRoot(tree)): void {
  for (let it = item; it !== 0n; it = treeGetNextItem(tree, TVGN_NEXT, it)) {
    treeExpand(tree, action, it);
    const child = treeGetNextItem(tree, TVGN_CHILD, it);
    if (child !== 0n) {
      treeExpandRecursively(tree, action, child);
    }
  }
}

export function treeGetItemHeight(tree: number): number {
  return Number(sendMessage(tree, TVM_GETITEMHEIGHT, 0, 0));
}

// number of currently-visible (i.e. expanded-into-view) rows in the tree
export function countVisibleTreeRows(tree: number): number {
  let n = 0;
  let it = treeGetRoot(tree);
  while (it !== 0n && n <= 100000) {
    n++;
    it = treeGetNextItem(tree, TVGN_NEXTVISIBLE, it);
  }
  return n;
}

// is the item one of the rows that fit entirely in the tree's client area
export function treeIsItemInView(tree: number, item: bigint): boolean {
  const nFit = Number(sendMessage(tree, TVM_GETVISIBLECOUNT, 0, 0));
  let it = treeGetNextItem(tree, TVGN_FIRSTVISIBLE);
  for (let i = 0; i < nFit && it !== 0n; i++) {
    if (it === item) {
      return true;
    }
    it = treeGetNextItem(tree, TVGN_NEXTVISIBLE, it);
  }
  return false;
}

// collapse every top-level node
export function collapseTreeRoots(tree: number): void {
  let it = treeGetRoot(tree);
  while (it !== 0n) {
    treeExpand(tree, TVE_COLLAPSE, it);
    it = treeGetNextItem(tree, TVGN_NEXT, it);
  }
}

// force hwnd to repaint now: invalidate its client area and let UpdateWindow
// deliver WM_PAINT (works cross-process, unlike posting WM_PAINT ourselves)
export function repaintWindow(hwnd: number): void {
  user32.symbols.InvalidateRect(hwnd, null, true);
  user32.symbols.UpdateWindow(hwnd);
}

export function moveWindow(hwnd: number, x: number, y: number, w: number, h: number, repaint = true): boolean {
  if (IS_MAC) {
    return setWindowPos(hwnd, x, y, w, h);
  }
  return user32.symbols.MoveWindow(hwnd, x, y, w, h, repaint);
}

// SWP_* flags (subset)
export const HWND_TOPMOST = -1;
export const HWND_NOTOPMOST = -2;
export const SWP_NOSIZE = 0x0001;
export const SWP_NOMOVE = 0x0002;
export const SWP_NOZORDER = 0x0004;
export const SWP_NOACTIVATE = 0x0010;
export const SWP_FRAMECHANGED = 0x0020;
export const SWP_NOSENDCHANGING = 0x0400;
export const GWL_STYLE = -16;
export const GWL_EXSTYLE = -20;
export const WS_MAXIMIZE = 0x01000000;
export const WS_CHILD = 0x40000000;
export const WS_POPUP = 0x80000000;
export const WS_CAPTION = 0x00c00000;
export const WS_THICKFRAME = 0x00040000;

export function getWindowLong(hwnd: number, index: number): number {
  return user32.symbols.GetWindowLongW(hwnd, index);
}

export function setWindowLong(hwnd: number, index: number, value: number): number {
  return user32.symbols.SetWindowLongW(hwnd, index, value);
}

// reparent hwnd under parent, the way an embedding host (e.g. Total Commander's
// lister) does: strip top-level styles, add WS_CHILD, then SetParent
export function embedWindow(hwnd: number, parent: number): void {
  let style = getWindowLong(hwnd, GWL_STYLE);
  style = (style & ~(WS_POPUP | WS_CAPTION | WS_THICKFRAME)) | WS_CHILD;
  setWindowLong(hwnd, GWL_STYLE, style | 0);
  user32.symbols.SetParent(hwnd, parent);
}

export function setWindowPos(
  hwnd: number,
  x: number,
  y: number,
  w: number,
  h: number,
  flags = SWP_NOZORDER | SWP_NOACTIVATE,
  insertAfter = 0,
): boolean {
  // macOS: a tool window is moved by name. A frame's "place" takes its index.
  if (IS_MAC) {
    const windows = macWindows();
    const listed = windows.find((m) => m.hwnd === hwnd);
    if (listed?.toolName) {
      return macPlaceToolWindow(listed.toolName, x, y, w, h);
    }
    const idx = windows.filter((m) => !m.toolName).findIndex((m) => m.hwnd === hwnd);
    const above = insertAfter === HWND_TOPMOST ? 1 : 0;
    return macControlRequest(TestUiState, ["place", x, y, w, h, idx, above])[0] === 0;
  }
  return user32.symbols.SetWindowPos(hwnd, insertAfter, x, y, w, h, flags);
}

export function showWindow(hwnd: number, cmd: number): boolean {
  if (IS_MAC) {
    if (cmd === SW_SHOWMINNOACTIVE || cmd === SW_MINIMIZE || cmd === SW_SHOWMINIMIZED) {
      macShowWindow(true);
      return true;
    }
    if (isIconic(hwnd)) {
      macShowWindow(false);
    }
    if (cmd === SW_RESTORE && isZoomed(hwnd)) {
      return moveWindow(hwnd, 80, 80, 1200, 900);
    }
    if (cmd === SW_MAXIMIZE) {
      const wa = getWorkArea();
      return setWindowPos(hwnd, wa.left, wa.top, wa.right - wa.left, wa.bottom - wa.top);
    }
    return true;
  }
  return user32.symbols.ShowWindow(hwnd, cmd);
}

export function isZoomed(hwnd: number): boolean {
  if (IS_MAC) {
    const text = String(macControlRequest(TestLayout, [])[1] ?? "");
    return /maximized=1/.test(text);
  }
  return user32.symbols.IsZoomed(hwnd);
}

function macWarpCursor(x: number, y: number): boolean {
  try {
    const cg = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", {
      CGWarpMouseCursorPosition: {
        args: [{ x: FFIType.f64, y: FFIType.f64 }],
        returns: FFIType.i32,
      },
    });
    return cg.symbols.CGWarpMouseCursorPosition({ x, y }) === 0;
  } catch {
    return false;
  }
}

let macCursor = { x: 0, y: 0 };

export function setCursorPos(x: number, y: number): boolean {
  if (IS_MAC) {
    const ok = macWarpCursor(x, y);
    if (ok) {
      macCursor = { x, y };
    }
    return ok;
  }
  return user32.symbols.SetCursorPos(x, y);
}

// physical (system-wide) key state: true while the key is held down
export function isKeyDownAsync(vk: number): boolean {
  return (user32.symbols.GetAsyncKeyState(vk) & 0x8000) !== 0;
}

const KEYEVENTF_KEYUP = 0x0002;

// ControlCommand.TestUiState (control.ts imports this file)
const TestUiState = 122;
const TestWindows = 172;

export function isIconic(hwnd: number): boolean {
  if (IS_MAC) {
    return / minimized=1/.test(String(macControlRequest(TestUiState, [])[1] ?? ""));
  }
  return user32.symbols.IsIconic(hwnd);
}

const kKeyDown = 0x80;

// Posts WM_KEYDOWN vk to hwnd with Shift held, for a Shift shortcut. Injected
// input is dropped here and a posted key carries no modifier, so share the app
// thread's key state (AttachThreadInput) and mark Shift down in it: that is what
// GetKeyState and TranslateAccelerator read. Call the returned function once the
// app handled the key, to release Shift and detach.
export function postKeyWithShift(hwnd: number, vk: number): () => void {
  return postKeyWithModifier(hwnd, vk, VK_SHIFT);
}

// postKeyWithShift for any modifier (VK_CONTROL for a Ctrl shortcut)
export function postKeyWithModifier(hwnd: number, vk: number, modVk: number): () => void {
  if (IS_MAC) {
    macPostKeyWithModifier(vk, modVk);
    return () => {};
  }
  const release = holdModifiers(hwnd, modVk);
  user32.symbols.PostMessageW(hwnd, WM_KEYDOWN, vk, 1);
  return release;
}

// Windows only. Keep the modifiers down while posting a system key or chord.
export function holdModifiers(hwnd: number, ...mods: number[]): () => void {
  const appThread = user32.symbols.GetWindowThreadProcessId(hwnd, null);
  const ourThread = kernel32.symbols.GetCurrentThreadId();
  if (!user32.symbols.AttachThreadInput(ourThread, appThread, true)) {
    throw new Error("holdModifiers: AttachThreadInput failed");
  }
  const keys = new Uint8Array(256);
  const setMod = (down: boolean) => {
    user32.symbols.GetKeyboardState(ptr(keys));
    for (const mod of mods) keys[mod] = down ? kKeyDown : 0;
    user32.symbols.SetKeyboardState(ptr(keys));
  };
  setMod(true);
  return () => {
    setMod(false);
    user32.symbols.AttachThreadInput(ourThread, appThread, false);
  };
}

// inject a key-up for vk, clearing a key the system thinks is still held
export function injectKeyUp(vk: number): void {
  user32.symbols.keybd_event(vk, 0, KEYEVENTF_KEYUP, 0n);
}

// Wheel and key tests read the real modifier state: the app ORs GetKeyState
// into its Ctrl/Shift/Alt/right-button checks, and TranslateAccelerator reads
// it too, so a held Ctrl turns a posted wheel notch into a zoom and a posted
// key into a shortcut.
//
// Over RDP a Ctrl can stay down with nobody at the server pressing it: the
// client sends a Ctrl down and never the up (logged right after it re-synced
// its modifier state, which it does when its window gets focus), and a
// session disconnected with the key down keeps it down.
// SumatraPDF started with -for-testing or -dbg-control clears the key state
// it inherits (ReleaseThreadKeyState()), so a stuck key only matters if it
// goes down while a test window is in front. Release stuck keys with injected
// key-ups anyway. They are dropped while the session is disconnected or an
// elevated window is in front; then warn and carry on.
const MODIFIER_KEYS: [string, number][] = [
  ["Ctrl", VK_CONTROL],
  ["Shift", VK_SHIFT],
  ["Alt", VK_MENU],
  ["right mouse button", VK_RBUTTON],
];
// left/right variants must be released too or the generic key stays down
const KEY_VARIANTS: Record<number, number[]> = {
  [VK_CONTROL]: [VK_CONTROL, VK_LCONTROL, VK_RCONTROL],
  [VK_SHIFT]: [VK_SHIFT, VK_LSHIFT, VK_RSHIFT],
  [VK_MENU]: [VK_MENU, VK_LMENU, VK_RMENU],
};
// a key physically held for a moment (a shortcut typed in another window
// mid-run) keeps auto-repeating over our key-ups, so give it a second
const MODIFIER_RELEASE_TRIES = 10;
// the keys we last warned about as impossible to release, so a session that
// stays disconnected doesn't repeat the warning before every test
let unreleasedWarned = "";
let manageModifiers = true;

export function disableModifierRelease(): void {
  manageModifiers = false;
}

function heldModifierKeys(): [string, number][] {
  return MODIFIER_KEYS.filter(([, vk]) => isKeyDownAsync(vk));
}

function modifierNames(keys: [string, number][]): string {
  return keys.map(([name]) => name).join(", ");
}

export async function ensureModifierKeysUp(): Promise<void> {
  if (!IS_WIN || !manageModifiers) {
    return;
  }
  let held = heldModifierKeys();
  if (held.length === 0) {
    unreleasedWarned = "";
    return;
  }
  const names = modifierNames(held);
  for (let attempt = 0; attempt < MODIFIER_RELEASE_TRIES && held.length > 0; attempt++) {
    for (const [, vk] of held) {
      // no key-up for the right mouse button: an injected one pops up a
      // context menu in whatever window is under the cursor
      for (const variant of KEY_VARIANTS[vk] ?? []) {
        injectKeyUp(variant);
      }
    }
    await sleep(100);
    held = heldModifierKeys();
  }
  const when = new Date().toLocaleTimeString();
  if (held.length === 0) {
    console.log(`released modifier keys stuck down on this machine at ${when}: ${names}`);
    unreleasedWarned = "";
    return;
  }
  const stuck = modifierNames(held);
  if (stuck === unreleasedWarned) {
    return;
  }
  unreleasedWarned = stuck;
  const fg = getForegroundWindow();
  const fgDesc = fg ? `"${getWindowText(fg)}" (pid ${getWindowPid(fg)})` : "none";
  console.log(
    `⚠ can't release modifier keys held down on this machine at ${when}: ${stuck}; foreground window: ${fgDesc}. ` +
      "Carrying on: the app under test ignores keys held when it starts.",
  );
}

// a null-terminated UTF-16 (wide) string buffer, for LPCWSTR args
export function wideZ(s: string): Uint16Array {
  const buf = new Uint16Array(s.length + 1);
  for (let i = 0; i < s.length; i++) {
    buf[i] = s.charCodeAt(i);
  }
  buf[s.length] = 0;
  return buf;
}

const GENERIC_WRITE = 0x40000000;
const OPEN_EXISTING = 3;
const FILE_ATTRIBUTE_NORMAL = 0x80;

// CreateFileW with dwShareMode=0: what OneNote does when it tries to rewrite
// an extracted attachment. ok=false means another process is still holding it.
// Unix open() has no share mode, so a held fd is reported by lsof instead.
export function tryOpenExclusive(path: string): { ok: boolean; error: number } {
  if (!IS_WIN) {
    const listed = Bun.spawnSync(["lsof", "-t", path], { stdout: "pipe", stderr: "ignore" });
    const held = listed.stdout.toString().trim().length > 0;
    return held ? { ok: false, error: 32 } : { ok: true, error: 0 };
  }
  const w = wideZ(path);
  const h = kernel32.symbols.CreateFileW(ptr(w), GENERIC_WRITE, 0, null, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0n);
  if (h === 0xffffffffffffffffn || h === -1n) {
    return { ok: false, error: kernel32.symbols.GetLastError() };
  }
  kernel32.symbols.CloseHandle(h);
  return { ok: true, error: 0 };
}

export function tryDeleteFile(path: string): { ok: boolean; error: number } {
  if (!IS_WIN) {
    try {
      unlinkSync(path);
      return { ok: true, error: 0 };
    } catch (e) {
      const err = e as NodeJS.ErrnoException;
      return { ok: false, error: err.errno ?? 1 };
    }
  }
  const w = wideZ(path);
  const ok = kernel32.symbols.DeleteFileW(ptr(w));
  if (ok) {
    return { ok: true, error: 0 };
  }
  return { ok: false, error: kernel32.symbols.GetLastError() };
}

export function getWindowText(hwnd: number): string {
  if (IS_MAC) {
    if (hwnd > 1) {
      return macWindow(hwnd)?.title ?? "";
    }
    const text = String(macControlRequest(TestLayout, [])[1] ?? "");
    return /^windowTitle=(.*)$/m.exec(text)?.[1] ?? "";
  }
  const buf = new Uint16Array(512);
  const n = user32.symbols.GetWindowTextW(hwnd, ptr(buf), 512);
  let s = "";
  for (let i = 0; i < n; i++) {
    s += String.fromCharCode(buf[i]);
  }
  return s;
}

function readClipboardText(): string | null {
  const CF_UNICODETEXT = 13;
  if (!user32.symbols.OpenClipboard(null)) {
    return null;
  }
  try {
    const data = user32.symbols.GetClipboardData(CF_UNICODETEXT);
    if (!data) {
      return "";
    }
    const mem = kernel32.symbols.GlobalLock(data);
    if (!mem) {
      throw new Error(`GlobalLock failed: ${kernel32.symbols.GetLastError()}`);
    }
    try {
      const size = Number(kernel32.symbols.GlobalSize(data));
      const text = Buffer.from(toArrayBuffer(mem, 0, size)).toString("utf16le");
      const end = text.indexOf("\0");
      return end >= 0 ? text.slice(0, end) : text;
    } finally {
      kernel32.symbols.GlobalUnlock(data);
    }
  } finally {
    user32.symbols.CloseClipboard();
  }
}

export const CF_BITMAP = 2;
export const CF_DIB = 8;
export const CF_DIBV5 = 17;

// The formats on the clipboard, in the order they were put there (synthesized
// ones like CF_DIB from CF_BITMAP included). null when it can't be opened.
export function getClipboardFormats(): number[] | null {
  if (!user32.symbols.OpenClipboard(null)) {
    return null;
  }
  try {
    const out: number[] = [];
    for (let f = user32.symbols.EnumClipboardFormats(0); f !== 0; f = user32.symbols.EnumClipboardFormats(f)) {
      out.push(f);
    }
    return out;
  } finally {
    user32.symbols.CloseClipboard();
  }
}

// What a pasting app gets for CF_DIB: the bitmap's size and how many of its
// pixels are not black, read from the header and pixel bytes. null when there
// is no CF_DIB (or the clipboard can't be opened).
export function getClipboardDibInfo(): { width: number; height: number; bitCount: number; nonBlack: number } | null {
  if (IS_MAC) {
    return macClipboardImageInfo();
  }
  if (!user32.symbols.OpenClipboard(null)) {
    return null;
  }
  try {
    const h = user32.symbols.GetClipboardData(CF_DIB);
    if (!h) {
      return null;
    }
    const mem = kernel32.symbols.GlobalLock(h);
    if (!mem) {
      return null;
    }
    try {
      const size = Number(kernel32.symbols.GlobalSize(h));
      const buf = Buffer.from(toArrayBuffer(mem, 0, size));
      const hdrSize = buf.readUInt32LE(0);
      const width = buf.readInt32LE(4);
      const height = Math.abs(buf.readInt32LE(8));
      const bitCount = buf.readUInt16LE(14);
      const compression = buf.readUInt32LE(16);
      // BI_BITFIELDS puts three color masks after a BITMAPINFOHEADER
      const bitsAt = hdrSize + (compression === 3 && hdrSize === 40 ? 12 : 0);
      const bpp = bitCount / 8;
      const stride = Math.ceil((width * bitCount) / 32) * 4;
      let nonBlack = 0;
      if (bpp >= 3) {
        for (let y = 0; y < height; y++) {
          for (let x = 0; x < width; x++) {
            const i = bitsAt + y * stride + x * bpp;
            if (i + 2 < buf.length && (buf[i]! | buf[i + 1]! | buf[i + 2]!) !== 0) {
              nonBlack++;
            }
          }
        }
      }
      return { width, height, bitCount, nonBlack };
    } finally {
      kernel32.symbols.GlobalUnlock(h);
    }
  } finally {
    user32.symbols.CloseClipboard();
  }
}

// Puts `text` on the clipboard as CF_UNICODETEXT, verbatim (no line ending conversion).
export function setClipboardText(text: string): boolean {
  if (IS_MAC) {
    return Bun.spawnSync(["pbcopy"], { stdin: Buffer.from(text, "utf8") }).exitCode === 0;
  }
  const CF_UNICODETEXT = 13;
  const GMEM_MOVEABLE = 0x2;
  if (!user32.symbols.OpenClipboard(null)) {
    return false;
  }
  try {
    user32.symbols.EmptyClipboard();
    const src = wideZ(text);
    const h = kernel32.symbols.GlobalAlloc(GMEM_MOVEABLE, src.byteLength);
    if (!h) {
      return false;
    }
    const mem = kernel32.symbols.GlobalLock(h);
    if (!mem) {
      kernel32.symbols.GlobalFree(h);
      return false;
    }
    new Uint8Array(toArrayBuffer(mem, 0, src.byteLength)).set(new Uint8Array(src.buffer));
    kernel32.symbols.GlobalUnlock(h);
    if (!user32.symbols.SetClipboardData(CF_UNICODETEXT, h)) {
      kernel32.symbols.GlobalFree(h);
      return false;
    }
    return true;
  } finally {
    user32.symbols.CloseClipboard();
  }
}

// Changes on every clipboard update; reading it doesn't open the clipboard.
export function clipboardSeqNo(): number {
  if (IS_MAC) {
    // NSPasteboard's changeCount
    const r = Bun.spawnSync(
      ["osascript", "-l", "JavaScript", "-e", 'ObjC.import("AppKit"); $.NSPasteboard.generalPasteboard.changeCount'],
      { stdout: "pipe", stderr: "ignore" },
    );
    return Number(r.stdout.toString().trim()) || 0;
  }
  return user32.symbols.GetClipboardSequenceNumber();
}

// Windows only: an image (CF_BITMAP) is on the clipboard
export function clipboardHasImage(): boolean {
  const CF_BITMAP = 2;
  return user32.symbols.IsClipboardFormatAvailable(CF_BITMAP);
}

export function emptyClipboard(): boolean {
  if (IS_MAC) {
    const r = Bun.spawnSync(
      ["osascript", "-l", "JavaScript", "-e", 'ObjC.import("AppKit"); $.NSPasteboard.generalPasteboard.clearContents'],
      { stdout: "ignore", stderr: "ignore" },
    );
    return r.exitCode === 0;
  }
  if (!user32.symbols.OpenClipboard(null)) {
    return false;
  }
  try {
    return user32.symbols.EmptyClipboard();
  } finally {
    user32.symbols.CloseClipboard();
  }
}

// Keeps the clipboard open for `ms`, as a clipboard listener (rdpclip,
// clipboard history) does after a change.
export async function holdClipboard(ms: number): Promise<boolean> {
  // the macOS pasteboard has no open / close to hold
  if (IS_MAC) {
    await sleep(ms);
    return true;
  }
  if (!user32.symbols.OpenClipboard(null)) {
    return false;
  }
  try {
    await sleep(ms);
    return true;
  } finally {
    user32.symbols.CloseClipboard();
  }
}

export async function getClipboardText(timeoutMs = 1000): Promise<string> {
  if (IS_MAC) {
    const deadline = Date.now() + timeoutMs;
    let last = "";
    for (;;) {
      const r = Bun.spawnSync(["pbpaste"], { stdout: "pipe", stderr: "ignore" });
      last = r.stdout.toString();
      if (r.exitCode === 0 && last.length > 0) {
        return last;
      }
      if (Date.now() >= deadline) {
        return last;
      }
      await sleep(20);
    }
  }
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const text = readClipboardText();
    if (text !== null) {
      return text;
    }
    if (Date.now() >= deadline) {
      throw new Error(`OpenClipboard failed: ${kernel32.symbols.GetLastError()}`);
    }
    await sleep(10);
  }
}

// Text of a control (Edit, Static, ...) in another process. GetWindowTextW only
// returns the caption of foreign windows, so child controls come back empty --
// WM_GETTEXT is marshalled across processes by user32 and does work.
export function getControlText(hwnd: number, maxChars = 1 << 20): string {
  const n = Number(sendMessage(hwnd, WM_GETTEXTLENGTH, 0, 0));
  if (n <= 0) {
    return "";
  }
  const cap = Math.min(n + 1, maxChars);
  const buf = new Uint16Array(cap);
  const got = Number(sendMessage(hwnd, WM_GETTEXT, cap, BigInt(ptr(buf))));
  let s = "";
  for (let i = 0; i < got; i++) {
    s += String.fromCharCode(buf[i]);
  }
  return s;
}

// Full window text (large buffer). For child controls of another process use
// getControlText instead.
export function getWindowTextFull(hwnd: number, maxChars = 16384): string {
  const buf = new Uint16Array(maxChars);
  const n = user32.symbols.GetWindowTextW(hwnd, ptr(buf), maxChars);
  let s = "";
  for (let i = 0; i < n; i++) {
    s += String.fromCharCode(buf[i]);
  }
  return s;
}

// window rectangle in screen coordinates (vs getClientRect's client-relative one)
export function getWindowRect(hwnd: number): Rect {
  if (IS_MAC) {
    // TestWindows already has every frame and tool window. Aiming TestLayout
    // at a tool window's id finds no frame and reports an empty rect.
    const listed = macWindows().find((m) => (hwnd > 0 ? m.hwnd === hwnd : !m.toolName));
    if (listed) {
      return listed.rect;
    }
    const text = String(macControlRequest(TestLayout, [])[1] ?? "");
    const m = /window rect=(-?\d+),(-?\d+),(-?\d+),(-?\d+)/.exec(text);
    if (!m) {
      return { left: 0, top: 0, right: 0, bottom: 0 };
    }
    const x = Number(m[1]);
    const y = Number(m[2]);
    return { left: x, top: y, right: x + Number(m[3]), bottom: y + Number(m[4]) };
  }
  const buf = new Int32Array(4);
  user32.symbols.GetWindowRect(hwnd, ptr(buf));
  return { left: buf[0], top: buf[1], right: buf[2], bottom: buf[3] };
}

// the part of the window DWM shows (window rect minus invisible resize borders),
// in screen coordinates; it's what Alt+PrtScn captures
export function getExtendedFrameBounds(hwnd: number): Rect {
  const DWMWA_EXTENDED_FRAME_BOUNDS = 9;
  const buf = new Int32Array(4);
  dwmapi.symbols.DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, ptr(buf), buf.byteLength);
  return { left: buf[0]!, top: buf[1]!, right: buf[2]!, bottom: buf[3]! };
}

// A hidden window keeps its last rect, so getWindowRect can't tell you whether a
// control is actually on screen (e.g. layout code that collapses a control hides
// it rather than resizing it to nothing). Ask the OS instead.
export function isWindowVisible(hwnd: number): boolean {
  if (IS_MAC) {
    return hwnd > 1 ? !!macWindow(hwnd)?.visible : macFrameVisible();
  }
  return user32.symbols.IsWindowVisible(hwnd);
}

export function isWindowEnabled(hwnd: number): boolean {
  return user32.symbols.IsWindowEnabled(hwnd);
}

export const GW_HWNDFIRST = 0;
export const GW_HWNDNEXT = 2;
const GW_OWNER = 4;

export function getWindow(hwnd: number, cmd: number): number {
  return Number(user32.symbols.GetWindow(hwnd, cmd));
}

export function getWindowOwner(hwnd: number): number {
  if (IS_MAC) {
    return macWindow(hwnd)?.owner ?? 0;
  }
  return Number(user32.symbols.GetWindow(hwnd, GW_OWNER));
}

// true if a is higher in the top-level Z order than b
export function isWindowAbove(a: number, b: number): boolean {
  let h = getWindow(a, GW_HWNDFIRST);
  while (h) {
    if (h === a) {
      return true;
    }
    if (h === b) {
      return false;
    }
    h = getWindow(h, GW_HWNDNEXT);
  }
  return false;
}

// The top-level window that owns whatever is drawn at this screen point, i.e.
// what a click there would hit. Use it to check that the window you are about
// to read pixels from is really the one on screen at that spot -- another
// (possibly always-on-top) window covering it is otherwise indistinguishable
// from your window not painting.
export function windowFromPoint(x: number, y: number): number {
  const pt = (BigInt(y >>> 0) << 32n) | BigInt(x >>> 0);
  return Number(user32.symbols.WindowFromPoint(pt));
}

export function topLevelWindowFromPoint(x: number, y: number): number {
  // macOS: the app's frame there, 0 for another app's window or none
  if (IS_MAC) {
    const origin = macClientToScreen(0, 0);
    return Number(macControlRequest(TestWindows, ["at", x - origin.x, y - origin.y])[1] ?? 0);
  }
  const h = windowFromPoint(x, y);
  if (!h) {
    return 0;
  }
  return getRootWindow(h);
}

export function getRootWindow(hwnd: number): number {
  const GA_ROOT = 2;
  return Number(user32.symbols.GetAncestor(hwnd, GA_ROOT)) || hwnd;
}

// the window's DPI: 96 at 100% scaling
export function getDpiForWindow(hwnd: number): number {
  // macOS: a test's client pixels are dips
  if (IS_MAC) {
    return 96;
  }
  return user32.symbols.GetDpiForWindow(hwnd) || 96;
}

export function getParentWindow(hwnd: number): number {
  const GA_PARENT = 1;
  return Number(user32.symbols.GetAncestor(hwnd, GA_PARENT));
}

export function setForegroundWindow(hwnd: number): boolean {
  if (IS_MAC) {
    const name = macWindow(hwnd)?.toolName;
    return name ? macActivateToolWindow(name) : true;
  }
  return user32.symbols.SetForegroundWindow(hwnd);
}

// the full rectangle (not the work area) of the monitor the window is on
export function monitorRectOfWindow(hwnd: number): Rect {
  const MONITOR_DEFAULTTONEAREST = 2;
  const mon = user32.symbols.MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
  // MONITORINFO: cbSize, rcMonitor, rcWork, dwFlags
  const buf = new Int32Array(10);
  buf[0] = 40;
  user32.symbols.GetMonitorInfoW(mon, ptr(buf));
  return { left: buf[1], top: buf[2], right: buf[3], bottom: buf[4] };
}

// the window the user is currently working with (across processes). Use it to
// assert that something didn't steal activation
export function getForegroundWindow(): number {
  return Number(user32.symbols.GetForegroundWindow());
}

export function getSystemMetrics(index: number): number {
  return user32.symbols.GetSystemMetrics(index);
}

// Opt this process into per-monitor-v2 DPI awareness. Bun is DPI-virtualized by
// default, which makes window rects and window-DC pixel coordinates disagree
// when reading a DPI-aware window like SumatraPDF's on a scaled display (see
// project memory dpi-aware-probe-trick). No-op at 100% scaling.
//
// This is process-wide and cannot be undone, so only call it from tests that
// read pixels or physical geometry, not from every test.
export function setProcessDpiAware(): boolean {
  if (!IS_WIN) {
    return false;
  }
  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4
  return user32.symbols.SetProcessDpiAwarenessContext(-4n as unknown as number);
}

// Touch injection: unlike SendInput mouse/keyboard, it reaches the app on this
// machine. Coordinates are screen pixels (physical once setProcessDpiAware()).
export const POINTER_FLAG_DOWN = 0x10000;
export const POINTER_FLAG_UPDATE = 0x20000;
export const POINTER_FLAG_UP = 0x40000;
const POINTER_FLAG_INRANGE = 0x2;
const POINTER_FLAG_INCONTACT = 0x4;
const PT_TOUCH = 2;
const TOUCH_FEEDBACK_NONE = 3;
// sizeof(POINTER_TOUCH_INFO) on x64; ptPixelLocation is at 32
const kPointerTouchInfoSize = 144;
let touchInjectionReady = false;

export function injectTouch(x: number, y: number, flag: number): boolean {
  if (!IS_WIN) {
    return false;
  }
  if (!touchInjectionReady) {
    touchInjectionReady = user32.symbols.InitializeTouchInjection(1, TOUCH_FEEDBACK_NONE);
  }
  const buf = new Uint8Array(kPointerTouchInfoSize);
  const v = new DataView(buf.buffer);
  v.setUint32(0, PT_TOUCH, true);
  const contact = flag === POINTER_FLAG_UP ? 0 : POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
  v.setUint32(12, flag | contact, true);
  v.setInt32(32, x, true);
  v.setInt32(36, y, true);
  return user32.symbols.InjectTouchInput(1, ptr(buf));
}

// Pen injection through a synthetic pointer device (Windows 10 1809+).
// flag is POINTER_FLAG_DOWN / UPDATE / UP; an UPDATE with contact false is
// the pen hovering in range, with inRange false too it leaves. A pen flips
// to its eraser end only out of range.
export const PEN_FLAG_BARREL = 0x1;
// the eraser end; Windows adds PEN_FLAG_ERASER while it touches
export const PEN_FLAG_INVERTED = 0x2;
export type PenOpts = { contact?: boolean; inRange?: boolean; penFlags?: number };
const PT_PEN = 3;
const POINTER_FLAG_FIRSTBUTTON = 0x10;
const POINTER_FLAG_SECONDBUTTON = 0x20;
const POINTER_FEEDBACK_NONE = 3;
// sizeof(POINTER_TYPE_INFO) on x64: type, padding, then the POINTER_PEN_INFO
// union member (POINTER_INFO is 96 bytes, penFlags follows it)
const kPointerTypeInfoSize = 152;
const kPenInfoOffset = 8;
let penDevice = 0n;

export function injectPen(x: number, y: number, flag: number, opts: PenOpts = {}): boolean {
  if (!IS_WIN) {
    return false;
  }
  if (!penDevice) {
    penDevice = BigInt(user32.symbols.CreateSyntheticPointerDevice(PT_PEN, 1, POINTER_FEEDBACK_NONE));
    if (!penDevice) {
      return false;
    }
  }
  const penFlags = opts.penFlags ?? 0;
  const contact = flag !== POINTER_FLAG_UP && (opts.contact ?? true);
  let flags = flag;
  if (opts.inRange ?? true) {
    flags |= POINTER_FLAG_INRANGE;
  }
  if (contact) {
    flags |= POINTER_FLAG_INCONTACT;
    flags |= penFlags & PEN_FLAG_BARREL ? POINTER_FLAG_SECONDBUTTON : POINTER_FLAG_FIRSTBUTTON;
  }
  const buf = new Uint8Array(kPointerTypeInfoSize);
  const v = new DataView(buf.buffer);
  v.setUint32(0, PT_PEN, true);
  const o = kPenInfoOffset;
  v.setUint32(o, PT_PEN, true);
  v.setUint32(o + 12, flags, true);
  v.setInt32(o + 32, x, true);
  v.setInt32(o + 36, y, true);
  v.setUint32(o + 96, penFlags, true);
  // PEN_MASK_PRESSURE, half way
  v.setUint32(o + 100, 1, true);
  v.setUint32(o + 104, contact ? 512 : 0, true);
  return user32.symbols.InjectSyntheticPointerInput(penDevice as unknown as number, ptr(buf), 1);
}

// The real cursor position, in screen (physical, when this process is DPI
// aware) coordinates.
// Without an interactive desktop (a disconnected RDP session) SetCursorPos
// fails or the cursor stays put, so a test that hovers by moving the real
// cursor can't run. Moves it by a pixel and back to find out.
export function canMoveCursor(): boolean {
  const was = getCursorPos();
  const probe = { x: was.x === 1 ? 2 : 1, y: was.y === 1 ? 2 : 1 };
  if (!setCursorPos(probe.x, probe.y)) {
    return false;
  }
  const now = getCursorPos();
  setCursorPos(was.x, was.y);
  return now.x === probe.x && now.y === probe.y;
}

export function getCursorPos(): { x: number; y: number } {
  if (IS_MAC) {
    return macCursor;
  }
  const buf = new Int32Array(2);
  if (!user32.symbols.GetCursorPos(ptr(buf))) {
    return { x: 0, y: 0 };
  }
  return { x: buf[0]!, y: buf[1]! };
}

// True when this session can actually move the pointer. A locked screen or a
// disconnected RDP session cannot: SetCursorPos returns FALSE and the cursor
// stays at 0,0, so anything the app reads back with GetCursorPos() (hover,
// tooltips, WM_SETCURSOR handlers) cannot be driven from a test. Reconnect to
// the console -- `tscon <id> /dest:console` hands an RDP session back to it --
// and unlock before running those.
//
// Ask SetCursorPos itself, with a move to where the cursor already is. Poking
// at the input desktop is not equivalent: an elevated process opens Winlogon's
// desktop happily, and a disconnected session still names "Default" as the
// input desktop while refusing to move the pointer.
export function hasInteractiveDesktop(): boolean {
  if (!IS_WIN) {
    return true;
  }
  const at = getCursorPos();
  return user32.symbols.SetCursorPos(at.x, at.y);
}

// Windows can enumerate speech voices even without a playback device.
export function hasAudioOutput(): boolean {
  const winmm = dlopen("winmm.dll", { waveOutGetNumDevs: { args: [], returns: FFIType.u32 } });
  try {
    return winmm.symbols.waveOutGetNumDevs() > 0;
  } finally {
    winmm.close();
  }
}

// Taskbar auto-hide, via SHAppBarMessage. Takes effect immediately (no Explorer
// restart). Worth toggling in a test because auto-hide makes the monitor work
// area equal the whole screen, so a MAXIMIZED window's client rect matches a
// full-screen one -- which is a distinct code path in SumatraPDF's
// ExitFullScreen (issue #5866). Always restore the previous value in a finally.
const ABM_GETSTATE = 0x4;
const ABM_SETSTATE = 0xa;
const ABM_GETAUTOHIDEBAREX = 0xb;
const ABS_AUTOHIDE = 0x1;
const ABS_ALWAYSONTOP = 0x2;
const ABE_BOTTOM = 3;

function appBarData(lParam: number): Uint8Array {
  const buf = new Uint8Array(48); // x64 APPBARDATA
  const dv = new DataView(buf.buffer);
  dv.setUint32(0, 48, true); // cbSize
  dv.setBigInt64(40, BigInt(lParam), true); // lParam
  return buf;
}

function taskbarState(): number {
  return Number(shell32.symbols.SHAppBarMessage(ABM_GETSTATE, ptr(appBarData(0))));
}

export function getTaskbarAutoHide(): boolean {
  return (taskbarState() & ABS_AUTOHIDE) !== 0;
}

export function hasBottomAutoHideTaskbar(hwnd: number): boolean {
  const { left, top, right, bottom } = monitorRectOfWindow(hwnd);
  const buf = appBarData(0);
  const dv = new DataView(buf.buffer);
  dv.setUint32(20, ABE_BOTTOM, true);
  for (const [i, edge] of [left, top, right, bottom].entries()) {
    dv.setInt32(24 + i * 4, edge, true);
  }
  return shell32.symbols.SHAppBarMessage(ABM_GETAUTOHIDEBAREX, ptr(buf)) !== 0n;
}

export function setTaskbarAutoHide(on: boolean): void {
  // preserve always-on-top; only flip the auto-hide bit
  const onTop = taskbarState() & ABS_ALWAYSONTOP;
  const next = on ? ABS_AUTOHIDE | onTop : onTop;
  shell32.symbols.SHAppBarMessage(ABM_SETSTATE, ptr(appBarData(next)));
}

// GetPixel returns this (DWORD)-1 when it cannot read the pixel. Callers that
// compare samples must treat it as "no data", not as a color (issue #5866 test
// was failing on these alone while the UI looked correct).
export const CLR_INVALID = 0xffffffff;

type WindowDC = ReturnType<typeof openWindowDCNow>;

let gHeldDC: { hwnd: number; src: WindowDC } | null = null;

// Runs fn with one DC of hwnd held: every read of hwnd inside it shares one
// capture instead of a PrintWindow of an ng window per readWindowDCColumn call.
export function withWindowDC<T>(hwnd: number, fn: () => T): T {
  if (gHeldDC) {
    return fn();
  }
  const src = openWindowDCNow(hwnd);
  gHeldDC = { hwnd, src };
  try {
    return fn();
  } finally {
    gHeldDC = null;
    src.close();
  }
}

function openWindowDC(hwnd: number): WindowDC {
  if (gHeldDC && gHeldDC.hwnd === hwnd) {
    return { ...gHeldDC.src, close: () => {} };
  }
  return openWindowDCNow(hwnd);
}

// A DC with what a window shows. ng's gpui windows are flip swapchains without
// a redirection bitmap, so their window DC is empty: PrintWindow them instead
// (current when called from another process, unlike from inside the app).
function openWindowDCNow(hwnd: number) {
  if (!isNgGpuiWindow(hwnd)) {
    const dc = user32.symbols.GetWindowDC(hwnd);
    const r = getWindowRect(hwnd);
    return { dc, w: r.right - r.left, h: r.bottom - r.top, close: () => user32.symbols.ReleaseDC(hwnd, dc) };
  }
  const r = getWindowRect(hwnd);
  const w = r.right - r.left;
  const h = r.bottom - r.top;
  const screenDC = user32.symbols.GetWindowDC(0);
  const dc = gdi32.symbols.CreateCompatibleDC(screenDC);
  const bmp = gdi32.symbols.CreateCompatibleBitmap(screenDC, w, h);
  user32.symbols.ReleaseDC(0, screenDC);
  const oldObj = gdi32.symbols.SelectObject(dc, bmp);
  user32.symbols.PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT);
  const close = () => {
    gdi32.symbols.SelectObject(dc, oldObj);
    gdi32.symbols.DeleteObject(bmp);
    gdi32.symbols.DeleteDC(dc);
  };
  return { dc, w, h, close };
}

// Read a vertical run of pixels straight out of a window's DC, as 0x00bbggrr
// COLORREFs. Coordinates are window-relative, so 0,0 is the top-left of the
// NON-client area -- which is what makes this usable for checking that native
// scrollbars actually painted (PrintWindow leaves the NC area blank).
// Retries briefly on CLR_INVALID: concurrent DWM/paint can make GetPixel fail
// for a frame without meaning the chrome is wrong.
export function readWindowDCColumn(hwnd: number, x: number, y: number, count: number): number[] {
  const src = openWindowDC(hwnd);
  const dc = src.dc;
  const out: number[] = [];
  for (let i = 0; i < count; i++) {
    let c = gdi32.symbols.GetPixel(dc, x, y + i) >>> 0;
    for (let attempt = 0; c === CLR_INVALID && attempt < 4; attempt++) {
      c = gdi32.symbols.GetPixel(dc, x, y + i) >>> 0;
    }
    out.push(c);
  }
  src.close();
  return out;
}

// Like readWindowDCColumn but a horizontal run of pixels. Handy for checking
// that centered text (a "Couldn't render page N" message, a notification, ...)
// actually painted: scan the rows around the middle and count non-background
// pixels.
export function readWindowDCRow(hwnd: number, x: number, y: number, count: number): number[] {
  const src = openWindowDC(hwnd);
  const dc = src.dc;
  const out: number[] = [];
  for (let i = 0; i < count; i++) {
    let c = gdi32.symbols.GetPixel(dc, x + i, y) >>> 0;
    for (let attempt = 0; c === CLR_INVALID && attempt < 4; attempt++) {
      c = gdi32.symbols.GetPixel(dc, x + i, y) >>> 0;
    }
    out.push(c);
  }
  src.close();
  return out;
}

// Grab a window's client-area pixels via PrintWindow into a 32bpp DIB and hand
// them back as BGRA bytes (4 per pixel, top-down). Unlike GetPixel on a window
// DC this works for occluded / background windows, and unlike captureWindowToPng
// it needs no PNG decoder to assert on what was painted.
// "window" includes the non-client area, even parts off the screen (a
// maximized window's borders hang over the monitor's edges).
export function captureWindowPixels(
  hwnd: number,
  area: "client" | "window" = "client",
): { w: number; h: number; data: Uint8Array } | null {
  // the app draws the window into a PNG; there is no non-client area
  if (IS_MAC) {
    return macCaptureClientPixels(hwnd);
  }
  const rc = area === "client" ? getClientRect(hwnd) : getWindowRect(hwnd);
  const w = rc.right - rc.left;
  const h = rc.bottom - rc.top;
  if (w <= 0 || h <= 0) {
    return null;
  }
  const screenDC = user32.symbols.GetWindowDC(0);
  const memDC = gdi32.symbols.CreateCompatibleDC(screenDC);
  // BITMAPINFOHEADER, negative height = top-down rows
  const bmi = new ArrayBuffer(40);
  const dv = new DataView(bmi);
  dv.setUint32(0, 40, true); // biSize
  dv.setInt32(4, w, true); // biWidth
  dv.setInt32(8, -h, true); // biHeight
  dv.setUint16(12, 1, true); // biPlanes
  dv.setUint16(14, 32, true); // biBitCount
  dv.setUint32(16, 0, true); // biCompression = BI_RGB
  const bitsPtr = new BigUint64Array(1);
  const bmp = gdi32.symbols.CreateDIBSection(memDC, ptr(bmi), 0 /*DIB_RGB_COLORS*/, ptr(bitsPtr), 0n, 0);
  if (!bmp || !bitsPtr[0]) {
    gdi32.symbols.DeleteDC(memDC);
    user32.symbols.ReleaseDC(0, screenDC);
    return null;
  }
  const oldObj = gdi32.symbols.SelectObject(memDC, bmp);
  const flags = area === "client" ? PW_CLIENTONLY | PW_RENDERFULLCONTENT : PW_RENDERFULLCONTENT;
  user32.symbols.PrintWindow(hwnd, memDC, flags);
  gdi32.symbols.SelectObject(memDC, oldObj);

  // bun wants the pointer as a number, not the bigint CreateDIBSection wrote
  const nBytes = w * h * 4;
  const bits = Number(bitsPtr[0]) as unknown as Parameters<typeof toArrayBuffer>[0];
  const data = new Uint8Array(toArrayBuffer(bits, 0, nBytes)).slice();

  gdi32.symbols.DeleteObject(bmp);
  gdi32.symbols.DeleteDC(memDC);
  user32.symbols.ReleaseDC(0, screenDC);
  return { w, h, data };
}

// Copy a window-DC region into a 32bpp top-down DIB and return its BGRA bytes.
// Unlike PrintWindow this reads the pixels currently displayed by the window,
// but avoids thousands of slow GetPixel FFI calls when a test needs a region.
export function captureWindowDCRegionPixels(
  hwnd: number,
  x: number,
  y: number,
  w: number,
  h: number,
): Uint8Array | null {
  if (w <= 0 || h <= 0) {
    return null;
  }
  // macOS: that region of the window's capture. A tool window's capture is
  // the client; window-DC coords include the title bar.
  if (IS_MAC) {
    const cap = macCaptureClientPixels(hwnd);
    if (!cap) {
      return null;
    }
    const inset = macWindow(hwnd)?.toolName ? macToolInset(hwnd) : { x: 0, y: 0 };
    const out = new Uint8Array(w * h * 4);
    for (let row = 0; row < h; row++) {
      const sy = y + row - inset.y;
      if (sy < 0 || sy >= cap.h) {
        continue;
      }
      for (let col = 0; col < w; col++) {
        const sx = x + col - inset.x;
        if (sx < 0 || sx >= cap.w) {
          continue;
        }
        out.set(cap.data.subarray((sy * cap.w + sx) * 4, (sy * cap.w + sx) * 4 + 4), (row * w + col) * 4);
      }
    }
    return out;
  }
  const src = openWindowDC(hwnd);
  const winDC = src.dc;
  const memDC = gdi32.symbols.CreateCompatibleDC(winDC);
  const bmi = new ArrayBuffer(40);
  const dv = new DataView(bmi);
  dv.setUint32(0, 40, true);
  dv.setInt32(4, w, true);
  dv.setInt32(8, -h, true);
  dv.setUint16(12, 1, true);
  dv.setUint16(14, 32, true);
  const bitsPtr = new BigUint64Array(1);
  const bmp = gdi32.symbols.CreateDIBSection(memDC, ptr(bmi), 0, ptr(bitsPtr), 0n, 0);
  if (!bmp || !bitsPtr[0]) {
    gdi32.symbols.DeleteDC(memDC);
    src.close();
    return null;
  }
  const oldObj = gdi32.symbols.SelectObject(memDC, bmp);
  const copied = gdi32.symbols.BitBlt(memDC, 0, 0, w, h, winDC, x, y, SRCCOPY);
  gdi32.symbols.SelectObject(memDC, oldObj);

  const bits = Number(bitsPtr[0]) as unknown as Parameters<typeof toArrayBuffer>[0];
  const data = copied ? new Uint8Array(toArrayBuffer(bits, 0, w * h * 4)).slice() : null;
  gdi32.symbols.DeleteObject(bmp);
  gdi32.symbols.DeleteDC(memDC);
  src.close();
  return data;
}

// Toolbar (ToolbarWindow32) helpers. A button is addressed by its command id.
export const TB_GETSTATE = 0x0412;
export const TB_COMMANDTOINDEX = 0x0419;
export const TBSTATE_HIDDEN = 0x08;

// button state bits, or -1 when the toolbar has no button for that command
export function tbGetState(toolbar: number, cmdId: number): number {
  return Number(sendMessage(toolbar, TB_GETSTATE, BigInt(cmdId), 0n));
}

export function tbIsButtonVisible(toolbar: number, cmdId: number): boolean {
  const state = tbGetState(toolbar, cmdId);
  return state >= 0 && (state & TBSTATE_HIDDEN) === 0;
}

// position of a button in the toolbar, -1 when there is no button for that
// command. Messages that write through a pointer (TB_GETRECT) can't be used
// across processes, but this one only returns a number.
export function tbGetButtonIndex(toolbar: number, cmdId: number): number {
  return Number(sendMessage(toolbar, TB_COMMANDTOINDEX, BigInt(cmdId), 0n));
}

// set a window's text via WM_SETTEXT (works on edit controls cross-process,
// unlike SendInput typing). Synchronous, so the wide buffer stays alive.
export function sendText(hwnd: number, text: string): void {
  // ng's gpui windows take it through the control channel; native ones (file
  // dialogs, message boxes) get the message
  if (IS_MAC || ngInputTarget(hwnd)) {
    macSendText(text);
    return;
  }
  const buf = wideZ(text);
  sendMessage(hwnd, WM_SETTEXT, 0, ptr(buf));
}

// PNG encoder CLSID {557CF406-1A04-11D3-9A73-0000F81EF32E}
const PNG_ENCODER_CLSID = new Uint8Array([
  0x06, 0xf4, 0x7c, 0x55, 0x04, 0x1a, 0xd3, 0x11, 0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e,
]);

let gdiplusStarted = false;
function ensureGdiplus(): void {
  if (gdiplusStarted) {
    return;
  }
  const input = new Uint8Array(24); // GdiplusStartupInput, rest zeroed
  new DataView(input.buffer).setUint32(0, 1, true); // GdiplusVersion = 1
  const token = new BigUint64Array(1);
  const st = gdiplus.symbols.GdiplusStartup(ptr(token), ptr(input), 0);
  if (st === 0) {
    gdiplusStarted = true; // only mark done if it actually initialized
  }
}

// Capture a window (by its full bounds) to a PNG file via PrintWindow. Works
// for occluded / non-foreground / background windows -- the main reason to use
// this over a screen grab. Returns true on success.
export function captureWindowToPng(hwnd: number, outPath: string): boolean {
  ensureGdiplus();
  const r = getWindowRect(hwnd);
  const w = r.right - r.left;
  const h = r.bottom - r.top;
  if (w <= 0 || h <= 0) {
    return false;
  }
  const winDC = user32.symbols.GetWindowDC(hwnd);
  const memDC = gdi32.symbols.CreateCompatibleDC(winDC);
  const bmp = gdi32.symbols.CreateCompatibleBitmap(winDC, w, h);
  const oldObj = gdi32.symbols.SelectObject(memDC, bmp);
  user32.symbols.PrintWindow(hwnd, memDC, PW_RENDERFULLCONTENT);
  gdi32.symbols.SelectObject(memDC, oldObj);

  const gpBmp = new BigUint64Array(1);
  gdiplus.symbols.GdipCreateBitmapFromHBITMAP(bmp, 0n, ptr(gpBmp));
  const status = gdiplus.symbols.GdipSaveImageToFile(gpBmp[0], ptr(wideZ(outPath)), ptr(PNG_ENCODER_CLSID), 0);
  gdiplus.symbols.GdipDisposeImage(gpBmp[0]);

  gdi32.symbols.DeleteObject(bmp);
  gdi32.symbols.DeleteDC(memDC);
  user32.symbols.ReleaseDC(hwnd, winDC);
  return status === 0;
}

// Capture a window by BitBlt-ing from its window DC instead of PrintWindow.
// Use this to verify NON-CLIENT drawing (native scrollbars, custom NC frames):
// PrintWindow re-renders the window's content and leaves the NC area blank,
// while the window DC holds what is actually on screen for that window. Under
// DWM this works for background windows too, but NOT for minimized ones.
export function captureWindowDCToPng(hwnd: number, outPath: string): boolean {
  ensureGdiplus();
  const src = openWindowDC(hwnd);
  const { w, h } = src;
  if (w <= 0 || h <= 0) {
    src.close();
    return false;
  }
  const winDC = src.dc;
  const memDC = gdi32.symbols.CreateCompatibleDC(winDC);
  const bmp = gdi32.symbols.CreateCompatibleBitmap(winDC, w, h);
  const oldObj = gdi32.symbols.SelectObject(memDC, bmp);
  gdi32.symbols.BitBlt(memDC, 0, 0, w, h, winDC, 0, 0, SRCCOPY);
  gdi32.symbols.SelectObject(memDC, oldObj);

  const gpBmp = new BigUint64Array(1);
  gdiplus.symbols.GdipCreateBitmapFromHBITMAP(bmp, 0n, ptr(gpBmp));
  const status = gdiplus.symbols.GdipSaveImageToFile(gpBmp[0], ptr(wideZ(outPath)), ptr(PNG_ENCODER_CLSID), 0);
  gdiplus.symbols.GdipDisposeImage(gpBmp[0]);

  gdi32.symbols.DeleteObject(bmp);
  gdi32.symbols.DeleteDC(memDC);
  src.close();
  return status === 0;
}

// Like captureWindowDCToPng but only a sub-rect (window-relative, so 0,0 is the
// top-left of the NON-client area), optionally magnified `zoom` times with
// nearest-neighbour so thin things like a scrollbar are legible in the PNG.
export function captureWindowDCRegionToPng(
  hwnd: number,
  x: number,
  y: number,
  w: number,
  h: number,
  outPath: string,
  zoom = 1,
): boolean {
  ensureGdiplus();
  if (w <= 0 || h <= 0) {
    return false;
  }
  const src = openWindowDC(hwnd);
  const winDC = src.dc;
  const memDC = gdi32.symbols.CreateCompatibleDC(winDC);
  const bmp = gdi32.symbols.CreateCompatibleBitmap(winDC, w * zoom, h * zoom);
  const oldObj = gdi32.symbols.SelectObject(memDC, bmp);
  gdi32.symbols.SetStretchBltMode(memDC, COLORONCOLOR);
  gdi32.symbols.StretchBlt(memDC, 0, 0, w * zoom, h * zoom, winDC, x, y, w, h, SRCCOPY);
  gdi32.symbols.SelectObject(memDC, oldObj);

  const gpBmp = new BigUint64Array(1);
  gdiplus.symbols.GdipCreateBitmapFromHBITMAP(bmp, 0n, ptr(gpBmp));
  const status = gdiplus.symbols.GdipSaveImageToFile(gpBmp[0], ptr(wideZ(outPath)), ptr(PNG_ENCODER_CLSID), 0);
  gdiplus.symbols.GdipDisposeImage(gpBmp[0]);

  gdi32.symbols.DeleteObject(bmp);
  gdi32.symbols.DeleteDC(memDC);
  src.close();
  return status === 0;
}

// The cursor shape currently displayed on the desktop, as an HCURSOR (0 when
// the cursor is hidden). It is a per-desktop global, so this sees the shape the
// app under test asked for with SetCursor() even from another process.
export function getCurrentCursor(): bigint {
  // CURSORINFO { DWORD cbSize; DWORD flags; HCURSOR hCursor; POINT ptScreenPos; }
  const ci = new BigUint64Array(4);
  new Uint32Array(ci.buffer)[0] = 8 + 8 + 8; // cbSize (with padding after flags)
  if (!user32.symbols.GetCursorInfo(ptr(ci))) {
    return 0n;
  }
  return ci[1];
}

// Size in pixels of a cursor's image, from its color (or mask) bitmap.
export function getCursorSize(hcursor: bigint): { dx: number; dy: number } {
  // ICONINFO { BOOL fIcon; DWORD xHotspot; DWORD yHotspot; HBITMAP hbmMask; HBITMAP hbmColor; }
  const ii = new BigUint64Array(4);
  if (!user32.symbols.GetIconInfo(hcursor, ptr(ii))) {
    return { dx: 0, dy: 0 };
  }
  const hbmMask = ii[2];
  const hbmColor = ii[3];
  // BITMAP { LONG bmType; LONG bmWidth; LONG bmHeight; ... }
  const bm = new Int32Array(12);
  const hbm = hbmColor !== 0n ? hbmColor : hbmMask;
  gdi32.symbols.GetObjectW(hbm, 4 * 12, ptr(bm));
  const dx = bm[1];
  // a monochrome cursor's mask holds the AND and XOR halves stacked
  const dy = hbmColor !== 0n ? bm[2] : bm[2] / 2;
  if (hbmMask !== 0n) {
    gdi32.symbols.DeleteObject(hbmMask);
  }
  if (hbmColor !== 0n) {
    gdi32.symbols.DeleteObject(hbmColor);
  }
  return { dx, dy };
}

// Draw a cursor onto white and black squares side by side and save it as a PNG,
// magnified `zoom` times. Two backgrounds because a cursor with a soft alpha
// edge (e.g. the laser pointer dot) looks different over light and dark pages.
export function captureCursorToPng(hcursor: bigint, outPath: string, zoom = 4): boolean {
  ensureGdiplus();
  const { dx, dy } = getCursorSize(hcursor);
  if (dx <= 0 || dy <= 0) {
    return false;
  }
  const w = dx * 2;
  const h = dy;
  const screenDC = user32.symbols.GetWindowDC(0);
  const memDC = gdi32.symbols.CreateCompatibleDC(screenDC);
  const bmp = gdi32.symbols.CreateCompatibleBitmap(screenDC, w, h);
  const oldObj = gdi32.symbols.SelectObject(memDC, bmp);

  const fill = (x0: number, x1: number, color: number) => {
    const rc = new Int32Array([x0, 0, x1, h]);
    const brush = gdi32.symbols.CreateSolidBrush(color);
    user32.symbols.FillRect(memDC, ptr(rc), brush);
    gdi32.symbols.DeleteObject(brush);
  };
  fill(0, dx, 0x00ffffff); // white
  fill(dx, w, 0x00000000); // black

  const DI_NORMAL = 3;
  user32.symbols.DrawIconEx(memDC, 0, 0, hcursor, 0, 0, 0, 0n, DI_NORMAL);
  user32.symbols.DrawIconEx(memDC, dx, 0, hcursor, 0, 0, 0, 0n, DI_NORMAL);
  gdi32.symbols.SelectObject(memDC, oldObj);

  const zoomDC = gdi32.symbols.CreateCompatibleDC(screenDC);
  const zoomBmp = gdi32.symbols.CreateCompatibleBitmap(screenDC, w * zoom, h * zoom);
  const oldZoom = gdi32.symbols.SelectObject(zoomDC, zoomBmp);
  gdi32.symbols.SetStretchBltMode(zoomDC, COLORONCOLOR);
  gdi32.symbols.SelectObject(memDC, bmp);
  gdi32.symbols.StretchBlt(zoomDC, 0, 0, w * zoom, h * zoom, memDC, 0, 0, w, h, SRCCOPY);
  gdi32.symbols.SelectObject(memDC, oldObj);
  gdi32.symbols.SelectObject(zoomDC, oldZoom);

  const gpBmp = new BigUint64Array(1);
  gdiplus.symbols.GdipCreateBitmapFromHBITMAP(zoomBmp, 0n, ptr(gpBmp));
  const status = gdiplus.symbols.GdipSaveImageToFile(gpBmp[0], ptr(wideZ(outPath)), ptr(PNG_ENCODER_CLSID), 0);
  gdiplus.symbols.GdipDisposeImage(gpBmp[0]);

  gdi32.symbols.DeleteObject(zoomBmp);
  gdi32.symbols.DeleteDC(zoomDC);
  gdi32.symbols.DeleteObject(bmp);
  gdi32.symbols.DeleteDC(memDC);
  user32.symbols.ReleaseDC(0, screenDC);
  return status === 0;
}

// Simple display name of the Authenticode signer (e.g. "Krzysztof Kowalczyk",
// "Microsoft Windows"), or null if the file is unsigned / unreadable.
// Mirrors GetExecutableSignerTemp in src/base/Crypto.cpp.
export function getExecutableSigner(filePath: string): string | null {
  const pathW = wideZ(filePath);
  const hStore = new BigUint64Array(1);
  const hMsg = new BigUint64Array(1);
  const ok = crypt32.symbols.CryptQueryObject(
    CERT_QUERY_OBJECT_FILE,
    ptr(pathW),
    CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED,
    CERT_QUERY_FORMAT_FLAG_BINARY,
    0,
    null,
    null,
    null,
    ptr(hStore),
    ptr(hMsg),
    null,
  );
  if (!ok || hStore[0] === 0n || hMsg[0] === 0n) {
    return null;
  }

  try {
    const sizeBuf = new Uint32Array(1);
    if (!crypt32.symbols.CryptMsgGetParam(hMsg[0], CMSG_SIGNER_INFO_PARAM, 0, null, ptr(sizeBuf)) || sizeBuf[0] === 0) {
      return null;
    }
    const signerInfo = new Uint8Array(sizeBuf[0]);
    if (!crypt32.symbols.CryptMsgGetParam(hMsg[0], CMSG_SIGNER_INFO_PARAM, 0, ptr(signerInfo), ptr(sizeBuf))) {
      return null;
    }

    // x64 CMSG_SIGNER_INFO: Issuer CRYPTOAPI_BLOB at +8, SerialNumber at +24.
    // CERT_INFO for CERT_FIND_SUBJECT_CERT only needs SerialNumber (+8) and Issuer (+48).
    const certInfo = new Uint8Array(64);
    certInfo.set(signerInfo.subarray(24, 40), 8); // SerialNumber
    certInfo.set(signerInfo.subarray(8, 24), 48); // Issuer

    const certCtx = crypt32.symbols.CertFindCertificateInStore(
      hStore[0],
      X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
      0,
      CERT_FIND_SUBJECT_CERT,
      ptr(certInfo),
      null,
    );
    if (!certCtx) {
      return null;
    }
    try {
      const nameBuf = new Uint8Array(512);
      const n = crypt32.symbols.CertGetNameStringA(
        certCtx,
        CERT_NAME_SIMPLE_DISPLAY_TYPE,
        0,
        null,
        ptr(nameBuf),
        nameBuf.length,
      );
      if (n <= 1) {
        return null;
      }
      // n includes the trailing NUL
      return new TextDecoder().decode(nameBuf.subarray(0, n - 1));
    } finally {
      crypt32.symbols.CertFreeCertificateContext(certCtx);
    }
  } finally {
    crypt32.symbols.CryptMsgClose(hMsg[0]);
    crypt32.symbols.CertCloseStore(hStore[0], 0);
  }
}

// True if WinVerifyTrust accepts the embedded Authenticode signature.
// Mirrors IsPEFileSigned in src/base/Crypto.cpp.
export function isPeFileSigned(filePath: string): boolean {
  const pathW = wideZ(filePath);

  // WINTRUST_FILE_INFO (x64): cbStruct@0, pcwszFilePath@8, hFile@16, pgKnownSubject@24 → 32 bytes
  const fileInfo = new Uint8Array(32);
  const fi = new DataView(fileInfo.buffer);
  fi.setUint32(0, 32, true); // cbStruct
  fi.setBigUint64(8, BigInt(ptr(pathW)), true); // pcwszFilePath

  // WINTRUST_DATA (x64, with pSignatureSettings) → 88 bytes
  // cbStruct@0, pPolicy@8, pSIP@16, dwUIChoice@24, fdwRevocation@28,
  // dwUnionChoice@32, pFile@40, dwStateAction@48, hWVTStateData@56,
  // pwszURLReference@64, dwProvFlags@72, dwUIContext@76, pSignatureSettings@80
  const trustData = new Uint8Array(88);
  const td = new DataView(trustData.buffer);
  td.setUint32(0, 88, true); // cbStruct
  td.setUint32(24, WTD_UI_NONE, true); // dwUIChoice
  td.setUint32(28, WTD_REVOKE_NONE, true); // fdwRevocationChecks
  td.setUint32(32, WTD_CHOICE_FILE, true); // dwUnionChoice
  td.setBigUint64(40, BigInt(ptr(fileInfo)), true); // pFile
  td.setUint32(48, WTD_STATEACTION_IGNORE, true); // dwStateAction
  td.setUint32(72, WTD_SAFER_FLAG, true); // dwProvFlags

  const status = wintrust.symbols.WinVerifyTrust(null, ptr(WINTRUST_ACTION_GENERIC_VERIFY_V2), ptr(trustData));
  return status === ERROR_SUCCESS;
}

// Launch a process fully detached from this one (via CreateProcessW) and return
// its pid, WITHOUT waiting for it to exit. Unlike Bun.spawn, the child is not
// placed in Bun's job object, so it keeps running after this script exits.
// Use for launching a long-lived GUI app from a short-lived launcher script.
export function launchDetached(exePath: string, args: string[] = []): number {
  const quoted = `"${exePath}"` + (args.length ? " " + args.map((a) => `"${a}"`).join(" ") : "");
  const appW = wideZ(exePath);
  const cmdW = wideZ(quoted); // CreateProcessW may modify this buffer in place

  const si = new Uint8Array(104); // STARTUPINFOW (x64)
  new DataView(si.buffer).setUint32(0, 104, true); // cb = sizeof(STARTUPINFOW)
  const pi = new Uint8Array(24); // PROCESS_INFORMATION (x64)

  const ok = kernel32.symbols.CreateProcessW(
    ptr(appW),
    ptr(cmdW),
    null,
    null,
    false,
    DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
    null,
    null,
    ptr(si),
    ptr(pi),
  );
  if (!ok) {
    const err = kernel32.symbols.GetLastError();
    throw new Error(`CreateProcessW('${exePath}') failed, GetLastError=${err}`);
  }

  const dv = new DataView(pi.buffer);
  const hProcess = dv.getBigUint64(0, true);
  const hThread = dv.getBigUint64(8, true);
  const pid = dv.getUint32(16, true);
  kernel32.symbols.CloseHandle(hProcess); // we don't wait on the child
  kernel32.symbols.CloseHandle(hThread);
  return pid;
}

const TH32CS_SNAPPROCESS = 0x2;
const INVALID_HANDLE_VALUE = 0xffffffffffffffffn;
const PROCESS_TERMINATE = 0x0001;
const SYNCHRONIZE = 0x00100000;
const WAIT_OBJECT_0 = 0;
// x64 PROCESSENTRY32W: DWORD fields, then ULONG_PTR, then WCHAR szExeFile[MAX_PATH]
const PROCESSENTRY32W_SIZE = 568;
const PROCESSENTRY32W_PID = 8;
const PROCESSENTRY32W_EXE = 44;

function readWideZ(buf: Uint8Array, byteOff: number): string {
  const u16 = new Uint16Array(buf.buffer, buf.byteOffset + byteOff, (buf.byteLength - byteOff) >> 1);
  let s = "";
  for (let i = 0; i < u16.length && u16[i]; i++) {
    s += String.fromCharCode(u16[i]!);
  }
  return s;
}

// PIDs whose image name matches (case-insensitive), e.g. "SumatraPDF.exe"
export function listPidsByExeName(exeName: string): number[] {
  const snap = kernel32.symbols.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (!snap || snap === INVALID_HANDLE_VALUE) {
    return [];
  }
  try {
    const buf = new Uint8Array(PROCESSENTRY32W_SIZE);
    const dv = new DataView(buf.buffer);
    dv.setUint32(0, PROCESSENTRY32W_SIZE, true);
    if (!kernel32.symbols.Process32FirstW(snap, ptr(buf))) {
      return [];
    }
    const want = exeName.toLowerCase();
    const pids: number[] = [];
    for (;;) {
      if (readWideZ(buf, PROCESSENTRY32W_EXE).toLowerCase() === want) {
        pids.push(dv.getUint32(PROCESSENTRY32W_PID, true));
      }
      if (!kernel32.symbols.Process32NextW(snap, ptr(buf))) {
        break;
      }
    }
    return pids;
  } finally {
    kernel32.symbols.CloseHandle(snap);
  }
}

const TH32CS_SNAPMODULE = 0x00000008;
// x64 MODULEENTRY32W: szModule (WCHAR[256]) at 48, szExePath (WCHAR[260]) after it
const MODULEENTRY32W_SIZE = 1080;
const MODULEENTRY32W_NAME = 48;

// lower-case names of the DLLs loaded in pid, e.g. "sapi.dll"
export function listProcessModules(pid: number): string[] {
  const snap = kernel32.symbols.CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
  if (!snap || snap === INVALID_HANDLE_VALUE) {
    return [];
  }
  try {
    const buf = new Uint8Array(MODULEENTRY32W_SIZE);
    new DataView(buf.buffer).setUint32(0, MODULEENTRY32W_SIZE, true);
    const names: string[] = [];
    for (
      let ok = kernel32.symbols.Module32FirstW(snap, ptr(buf));
      ok;
      ok = kernel32.symbols.Module32NextW(snap, ptr(buf))
    ) {
      names.push(readWideZ(buf, MODULEENTRY32W_NAME).toLowerCase());
    }
    return names;
  } finally {
    kernel32.symbols.CloseHandle(snap);
  }
}

// Terminate a pid and block until it is gone. Already-exited is success.
export function killPid(pid: number, timeoutMs = 5000): boolean {
  if (!pid) {
    return true;
  }
  const h = kernel32.symbols.OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, false, pid);
  if (!h) {
    return true;
  }
  try {
    kernel32.symbols.TerminateProcess(h, 1);
    return kernel32.symbols.WaitForSingleObject(h, timeoutMs) === WAIT_OBJECT_0;
  } finally {
    kernel32.symbols.CloseHandle(h);
  }
}

export type KillableProc = {
  pid?: number | null;
  kill?: (signal?: number | string) => unknown;
  exitCode?: number | null;
};

// Kill a spawned process (Bun.Subprocess or node ChildProcess) and wait until
// the OS says it has exited. Replaces proc.kill()+sleep and taskkill /F.
export async function killAndWait(proc: KillableProc | undefined | null, timeoutMs = 5000): Promise<boolean> {
  if (!proc) {
    return true;
  }
  if (proc.exitCode !== null && proc.exitCode !== undefined) {
    return true;
  }
  if (!IS_WIN) {
    try {
      proc.kill?.("SIGKILL");
    } catch {
      /* already gone */
    }
    const deadline = Date.now() + timeoutMs;
    while ((proc.exitCode === null || proc.exitCode === undefined) && Date.now() < deadline) {
      await sleep(20);
    }
    return proc.exitCode !== null && proc.exitCode !== undefined;
  }
  const pid = proc.pid ?? 0;
  try {
    proc.kill?.();
  } catch {
    /* already gone */
  }
  return killPid(pid, timeoutMs);
}

// taskkill /F /IM <exe> replacement: terminate every matching process and wait
export async function killProcessesNamed(exeName: string, timeoutMs = 5000): Promise<number> {
  if (!IS_WIN) {
    const name = exeName.replace(/\.exe$/i, "");
    const listed = Bun.spawnSync(["pgrep", "-x", name]);
    const pids = listed.stdout
      .toString()
      .trim()
      .split(/\s+/)
      .filter(Boolean)
      .map((s) => parseInt(s, 10));
    let n = 0;
    for (const pid of pids) {
      if (!pid || pid === process.pid) {
        continue;
      }
      try {
        process.kill(pid, "SIGKILL");
        n++;
      } catch {
        /* already gone */
      }
    }
    return n;
  }
  let n = 0;
  for (const pid of listPidsByExeName(exeName)) {
    if (pid === process.pid) {
      continue;
    }
    if (killPid(pid, timeoutMs)) {
      n++;
    }
  }
  return n;
}

// --- menus

// MN_GETHMENU: the HMENU behind a popup-menu window (class #32768, which is
// what waitForContextMenu returns). 0n if the window isn't a menu (any more).
export function getPopupMenuHandle(hwndPopup: number): bigint {
  return BigInt(sendMessage(hwndPopup, 0x01e1, 0, 0));
}

export function getMenuItemCount(hmenu: bigint): number {
  return user32.symbols.GetMenuItemCount(hmenu);
}

// command id of the item at `pos`, 0 if it's a separator or a submenu
export function getMenuItemId(hmenu: bigint, pos: number): number {
  return user32.symbols.GetMenuItemID(hmenu, pos);
}

export function getSubMenu(hmenu: bigint, pos: number): bigint {
  return BigInt(user32.symbols.GetSubMenu(hmenu, pos));
}

// text of the item at `pos`, with the & accelerator markers stripped; the
// shortcut after the tab is dropped, so this is just the label
export function getMenuItemText(hmenu: bigint, pos: number): string {
  const buf = new Uint16Array(512);
  const n = user32.symbols.GetMenuStringW(hmenu, pos, ptr(buf), 512, MF_BYPOSITION);
  if (n <= 0) {
    return "";
  }
  const s = Buffer.from(buf.buffer, 0, n * 2).toString("utf16le");
  return s.split("\t")[0].replace(/&/g, "");
}

export const MF_BYPOSITION = 0x400;
export const MF_GRAYED = 0x0001;
export const MF_CHECKED = 0x0008;
export const MF_DISABLED = 0x0002;

// the shortcut a menu item advertises (the part after the tab), "" if none
export function getMenuItemAccel(hmenu: bigint, pos: number): string {
  const buf = new Uint16Array(512);
  const n = user32.symbols.GetMenuStringW(hmenu, pos, ptr(buf), 512, MF_BYPOSITION);
  if (n <= 0) {
    return "";
  }
  const s = Buffer.from(buf.buffer, 0, n * 2).toString("utf16le");
  const parts = s.split("\t");
  return parts.length > 1 ? parts[1]!.replace(/&/g, "") : "";
}

export type MenuItem = { text: string; accel?: string; items?: MenuItem[]; disabled?: boolean; checked?: boolean };

export function getMenuItemDisabled(hmenu: bigint, pos: number): boolean {
  const st = user32.symbols.GetMenuState(hmenu, pos, MF_BYPOSITION);
  if (st === 0xffffffff) {
    return false;
  }
  return (st & (MF_GRAYED | MF_DISABLED)) !== 0;
}

export function getMenuItemChecked(hmenu: bigint, pos: number): boolean {
  const st = user32.symbols.GetMenuState(hmenu, pos, MF_BYPOSITION);
  return st !== 0xffffffff && (st & MF_CHECKED) !== 0;
}

// the whole menu tree, submenus included. Separators (empty labels) are skipped
export function readMenuTree(hmenu: bigint): MenuItem[] {
  const out: MenuItem[] = [];
  const n = getMenuItemCount(hmenu);
  for (let i = 0; i < n; i++) {
    const text = getMenuItemText(hmenu, i);
    const sub = getSubMenu(hmenu, i);
    if (sub) {
      out.push({ text, items: readMenuTree(sub) });
    } else if (text) {
      const item: MenuItem = { text };
      const accel = getMenuItemAccel(hmenu, i);
      if (accel) {
        item.accel = accel;
      }
      if (getMenuItemDisabled(hmenu, i)) {
        item.disabled = true;
      }
      if (getMenuItemChecked(hmenu, i)) {
        item.checked = true;
      }
      out.push(item);
    }
  }
  return out;
}

// --- virtual desktops: the shell's IVirtualDesktopManager over raw COM ---

const COINIT_APARTMENTTHREADED = 2;
const CLSCTX_ALL = 23;
const CLSID_VIRTUAL_DESKTOP_MANAGER = "AA509086-5CA9-4C25-8F95-589D3C07B48A";
const IID_VIRTUAL_DESKTOP_MANAGER = "A5CD92FF-29BE-454C-8D04-D82879FB3F1B";
// vtable slots after IUnknown's QueryInterface / AddRef / Release
const VTBL_RELEASE = 2;
const VTBL_GET_WINDOW_DESKTOP_ID = 4;

// "AA509086-5CA9-4C25-..." -> the 16 bytes of a GUID struct (Data1..3 little-endian)
function guidBytes(s: string): Uint8Array {
  const hex = s.replace(/[{}-]/g, "");
  const b = new Uint8Array(16);
  const dv = new DataView(b.buffer);
  dv.setUint32(0, parseInt(hex.slice(0, 8), 16), true);
  dv.setUint16(4, parseInt(hex.slice(8, 12), 16), true);
  dv.setUint16(6, parseInt(hex.slice(12, 16), 16), true);
  for (let i = 0; i < 8; i++) {
    b[8 + i] = parseInt(hex.slice(16 + i * 2, 18 + i * 2), 16);
  }
  return b;
}

// GUID struct bytes -> "{AA509086-5CA9-4C25-8F95-589D3C07B48A}", as StringFromGUID2 prints it
function guidString(b: Uint8Array): string {
  const dv = new DataView(b.buffer, b.byteOffset);
  const hex = (v: number, digits: number) => v.toString(16).toUpperCase().padStart(digits, "0");
  const tail = Array.from(b.subarray(8), (x) => hex(x, 2));
  return `{${hex(dv.getUint32(0, true), 8)}-${hex(dv.getUint16(4, true), 4)}-${hex(dv.getUint16(6, true), 4)}-${tail.slice(0, 2).join("")}-${tail.slice(2).join("")}}`;
}

// the virtual desktop a top-level window is on, as "{GUID}"; "" when the shell
// can't tell (no virtual desktop support in this session, hidden window)
export function getWindowVirtualDesktopId(hwnd: number): string {
  ole32.symbols.CoInitializeEx(null, COINIT_APARTMENTTHREADED);
  const clsid = guidBytes(CLSID_VIRTUAL_DESKTOP_MANAGER);
  const iid = guidBytes(IID_VIRTUAL_DESKTOP_MANAGER);
  const out = new BigUint64Array(1);
  const hr = ole32.symbols.CoCreateInstance(ptr(clsid), null, CLSCTX_ALL, ptr(iid), ptr(out));
  const obj = Number(out[0]);
  if (hr < 0 || !obj) {
    return "";
  }
  const vtbl = read.ptr(obj, 0);
  const getDesktopId = new CFunction({
    ptr: read.ptr(vtbl, VTBL_GET_WINDOW_DESKTOP_ID * 8),
    args: [FFIType.ptr, FFIType.ptr, FFIType.ptr],
    returns: FFIType.i32,
  });
  const release = new CFunction({ ptr: read.ptr(vtbl, VTBL_RELEASE * 8), args: [FFIType.ptr], returns: FFIType.u32 });
  const guid = new Uint8Array(16);
  const hr2 = getDesktopId(obj, hwnd, ptr(guid));
  release(obj);
  if (hr2 < 0 || guid.every((x) => x === 0)) {
    return "";
  }
  return guidString(guid);
}

// --- DDE client (DDEML): a request as a DDE client like Acrobat's would send ---

const APPCMD_CLIENTONLY = 0x10;
const CP_WINUNICODE = 1200;
const CF_UNICODETEXT = 13;
const XTYP_REQUEST = 0x20b0;
const kDdeTimeoutMs = 5000;

const ddeml = IS_WIN
  ? dlopen("user32.dll", {
      DdeInitializeW: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.u32], returns: FFIType.u32 },
      DdeUninitialize: { args: [FFIType.u32], returns: FFIType.i32 },
      DdeCreateStringHandleW: { args: [FFIType.u32, FFIType.ptr, FFIType.i32], returns: FFIType.u64 },
      DdeFreeStringHandle: { args: [FFIType.u32, FFIType.u64], returns: FFIType.i32 },
      DdeConnect: { args: [FFIType.u32, FFIType.u64, FFIType.u64, FFIType.ptr], returns: FFIType.u64 },
      DdeDisconnect: { args: [FFIType.u64], returns: FFIType.i32 },
      DdeClientTransaction: {
        args: [FFIType.ptr, FFIType.u32, FFIType.u64, FFIType.u64, FFIType.u32, FFIType.u32, FFIType.u32, FFIType.ptr],
        returns: FFIType.u64,
      },
      DdeGetData: { args: [FFIType.u64, FFIType.ptr, FFIType.u32, FFIType.u32], returns: FFIType.u32 },
      DdeFreeDataHandle: { args: [FFIType.u64], returns: FFIType.i32 },
      DdeNameService: { args: [FFIType.u32, FFIType.u64, FFIType.u64, FFIType.u32], returns: FFIType.u64 },
      DdeCmpStringHandles: { args: [FFIType.u64, FFIType.u64], returns: FFIType.i32 },
      PeekMessageW: { args: [FFIType.ptr, FFIType.ptr, FFIType.u32, FFIType.u32, FFIType.u32], returns: FFIType.i32 },
      DispatchMessageW: { args: [FFIType.ptr], returns: FFIType.i64 },
    })
  : null;

// Sends one XTYP_REQUEST for `item` to the SUMATRA / control DDE server and
// returns the answer, or null if there is no server or it doesn't answer.
export function ddeRequest(item: string, service = "SUMATRA", topic = "control"): string | null {
  if (!ddeml) {
    return null;
  }
  const dde = ddeml.symbols;
  const cb = new JSCallback(() => 0n, {
    args: [FFIType.u32, FFIType.u32, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.u64],
    returns: FFIType.u64,
  });
  const inst = new Uint32Array(1);
  if (dde.DdeInitializeW(ptr(inst), cb.ptr, APPCMD_CLIENTONLY, 0) !== 0) {
    cb.close();
    return null;
  }
  const wz = (s: string) => Buffer.from(s + "\0", "utf16le");
  const hszService = dde.DdeCreateStringHandleW(inst[0]!, ptr(wz(service)), CP_WINUNICODE);
  const hszTopic = dde.DdeCreateStringHandleW(inst[0]!, ptr(wz(topic)), CP_WINUNICODE);
  const hszItem = dde.DdeCreateStringHandleW(inst[0]!, ptr(wz(item)), CP_WINUNICODE);
  let answer: string | null = null;
  const conv = dde.DdeConnect(inst[0]!, hszService, hszTopic, null);
  if (conv) {
    const data = dde.DdeClientTransaction(null, 0, conv, hszItem, CF_UNICODETEXT, XTYP_REQUEST, kDdeTimeoutMs, null);
    if (data) {
      const n = dde.DdeGetData(data, null, 0, 0);
      const buf = Buffer.alloc(n);
      dde.DdeGetData(data, ptr(buf), n, 0);
      answer = buf.toString("utf16le").replace(/\0+$/, "");
      dde.DdeFreeDataHandle(data);
    }
    dde.DdeDisconnect(conv);
  }
  for (const h of [hszService, hszTopic, hszItem]) {
    dde.DdeFreeStringHandle(inst[0]!, h);
  }
  dde.DdeUninitialize(inst[0]!);
  cb.close();
  return answer;
}

// --- DDE server: an application SumatraPDF tells about selections (DdeNotifyServer) ---

const XTYP_CONNECT = 0x1062;
const XTYP_EXECUTE = 0x4050;
const DDE_FACK = 0x8000;
const DNS_REGISTER = 1;
const PM_REMOVE = 1;

export type DdeServer = {
  // the [...] commands executed on it, in order
  received: string[];
  // runs this thread's message loop, which DDE needs, for ms
  pump(ms: number): Promise<void>;
  close(): void;
};

// Registers `service` and takes execute transactions on `topic`.
export function startDdeServer(service: string, topic: string): DdeServer | null {
  if (!ddeml) {
    return null;
  }
  const dde = ddeml.symbols;
  const received: string[] = [];
  const wz = (s: string) => Buffer.from(s + "\0", "utf16le");
  const inst = new Uint32Array(1);
  let hszTopic = 0n;
  const cb = new JSCallback(
    (type: number, _fmt: number, _conv: bigint, hsz1: bigint, _hsz2: bigint, data: bigint) => {
      if (type === XTYP_CONNECT) {
        return dde.DdeCmpStringHandles(hsz1, hszTopic) === 0 ? 1n : 0n;
      }
      if (type === XTYP_EXECUTE && data) {
        const n = dde.DdeGetData(data, null, 0, 0);
        const buf = Buffer.alloc(n);
        dde.DdeGetData(data, ptr(buf), n, 0);
        received.push(buf.toString("utf16le").replace(/\0+$/, ""));
        return BigInt(DDE_FACK);
      }
      return 0n;
    },
    {
      args: [FFIType.u32, FFIType.u32, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.u64, FFIType.u64],
      returns: FFIType.u64,
    },
  );
  if (dde.DdeInitializeW(ptr(inst), cb.ptr, 0, 0) !== 0) {
    cb.close();
    return null;
  }
  const hszService = dde.DdeCreateStringHandleW(inst[0]!, ptr(wz(service)), CP_WINUNICODE);
  hszTopic = dde.DdeCreateStringHandleW(inst[0]!, ptr(wz(topic)), CP_WINUNICODE);
  dde.DdeNameService(inst[0]!, hszService, 0n, DNS_REGISTER);
  const msg = Buffer.alloc(48);
  return {
    received,
    async pump(ms: number) {
      const end = Date.now() + ms;
      while (Date.now() < end) {
        while (dde.PeekMessageW(ptr(msg), null, 0, 0, PM_REMOVE)) {
          dde.DispatchMessageW(ptr(msg));
        }
        await sleep(10);
      }
    },
    close() {
      dde.DdeFreeStringHandle(inst[0]!, hszService);
      dde.DdeFreeStringHandle(inst[0]!, hszTopic);
      dde.DdeUninitialize(inst[0]!);
      cb.close();
    },
  };
}
