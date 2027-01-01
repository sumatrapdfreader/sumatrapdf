// gen-settings.ts - replaces Go "-gen-settings" flag
// Generates src/Settings.h, src/Settings.cpp, the default settings fixture, and website docs.

import { existsSync, readFileSync, writeFileSync, mkdirSync } from "node:fs";
import { sidebarViews, zoomValues } from "./helper/settings-descriptions";
import { gLangs } from "./regenerate-translation-languages.ts";
import { join, dirname, resolve } from "node:path";
import { extractSumatraVersion, clangFormatFiles, runLogged, isGitClean, websiteDocsDir } from "./util";

async function runCapture(cmd: string, args: string[], cwd?: string): Promise<string> {
  const proc = Bun.spawn([cmd, ...args], { stdout: "pipe", stderr: "pipe", cwd });
  const exitCode = await proc.exited;
  if (exitCode !== 0) {
    throw new Error(`${cmd} failed with exit code ${exitCode}`);
  }
  return await new Response(proc.stdout).text();
}

function writeFileMust(path: string, data: string): void {
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, data, "utf-8");
}

interface Type {
  name: string;
  ctype: string;
}

class Field {
  Name: string;
  Type: Type;
  Default: any;
  Comment: string;
  NotSaved = false;
  CName: string;
  // saved & deserialized like any setting, but hidden from the advanced
  // settings dialog (app-managed / deprecated-for-migration values)
  Internal = false;
  // a credential: left out of crash reports and not edited in the dialog
  Secret = false;
  // not written by genStructMarkdown or genStructHTML. .internal() does not do this
  OmitFromDocs = false;
  DocComment: string;
  Version = "2.3";
  StructName = "";
  // see enum() / emptyMeans()
  EnumValues: string[] | null = null;
  EnumEmpty: string | null = null;

  constructor(name: string, typ: Type, def: any, comment: string) {
    this.Name = name;
    this.Type = typ;
    this.Default = def;
    this.Comment = comment;
    this.CName = name !== "" ? toCName(name) : "";
    this.DocComment = comment;
  }

  // fluent modifiers, chainable: field(...).ver("3.6").internal()
  ver(v: string): this {
    this.Version = v;
    return this;
  }
  internal(): this {
    this.Internal = true;
    return this;
  }
  secret(): this {
    this.Secret = true;
    return this;
  }
  omitFromDocs(): this {
    this.OmitFromDocs = true;
    return this;
  }
  notSaved(): this {
    this.NotSaved = true;
    return this;
  }
  doc(s: string): this {
    this.DocComment = s;
    return this;
  }
  // a string setting restricted to these values; the docs list them and
  // loading replaces anything else with the default
  enum(values: string[]): this {
    this.EnumValues = values;
    return this;
  }
  // an enum that may also be empty; `meaning` says what empty stands for
  emptyMeans(meaning: string): this {
    this.EnumEmpty = meaning;
    return this;
  }
  structName(structName: string): this {
    this.StructName = structName;
    if (this.Type.name === "Array") {
      this.Type.ctype = `Vec<${structName}*>*`;
    }
    if (this.Type.name === "Struct" || this.Type.name === "Compact") {
      this.Type.ctype = structName;
    }
    if (this.Type.name === "StructPtr") {
      this.Type.ctype = `${structName} *`;
    }
    return this;
  }
}

const Bool: Type = { name: "Bool", ctype: "bool" };
const Color: Type = { name: "Color", ctype: "Str" };
const Float: Type = { name: "Float", ctype: "float" };
const Int: Type = { name: "Int", ctype: "int" };
const Str: Type = { name: "String", ctype: "Str" };
const Comment: Type = { name: "Comment", ctype: "" };

function toCName(name: string): string {
  if (name === "URL") return "url";
  // "AIChat..." -> "aiChat..." (not "aIChat...")
  if (name.startsWith("AI") && name.length > 2) {
    return "ai" + name.slice(2);
  }
  return name[0].toLowerCase() + name.slice(1);
}

function field(name: string, typ: Type, def: any, comment: string): Field {
  return new Field(name, typ, def, comment);
}

function struct(name: string, fields: Field[], comment: string): Field {
  const typ: Type = { name: "Struct", ctype: name };
  const res = field(name, typ, fields, comment);
  res.StructName = name;
  return res;
}

function compactStruct(name: string, fields: Field[], comment: string): Field {
  const res = struct(name, fields, comment);
  res.Type.name = "Compact";
  return res;
}

// an optional sub-struct: a pointer that is null until the user sets it, and
// isn't written out at all while it's null. use it for a block that only some
// instances of a much-repeated struct (e.g. FileState) ever have
function structPtr(name: string, structName: string, fields: Field[], comment: string): Field {
  const typ: Type = { name: "StructPtr", ctype: `${structName} *` };
  const res = field(name, typ, fields, comment);
  res.StructName = structName;
  return res;
}

function array(name: string, fields: Field[], comment: string): Field {
  let structName = name;
  if (structName.endsWith("s")) {
    structName = structName.slice(0, -1);
  }
  const ctype = `Vec<${structName}*>*`;
  const typ: Type = { name: "Array", ctype };
  const res = field(name, typ, fields, comment);
  res.StructName = structName;
  return res;
}

function compactArray(name: string, typ: Type, def: any, comment: string): Field {
  const typ2: Type = { name: `${typ.name}Array`, ctype: `Vec<${typ.ctype}>*` };
  return field(name, typ2, def, comment);
}

function comment(text: string): Field {
  return field("", Comment, null, text);
}

function emptyLine(): Field {
  return comment("");
}

// values of the DisplayMode settings; page aspect is a default-only choice
const kDisplayModes = [
  "automatic",
  "single page",
  "facing",
  "book view",
  "continuous",
  "continuous facing",
  "continuous book view",
];
const kDefaultDisplayModes = [...kDisplayModes, "page aspect"];
const kToolbarModes = ["show", "hide", "overlay"];

function rgb(r: number, g: number, b: number): string {
  const hex = (n: number) => n.toString(16).padStart(2, "0");
  return `#${hex(r)}${hex(g)}${hex(b)}`;
}

function rgba(r: number, g: number, b: number, a: number): string {
  const hex = (n: number) => n.toString(16).padStart(2, "0");
  return `#${hex(a)}${hex(r)}${hex(g)}${hex(b)}`;
}

function isComment(f: Field): boolean {
  return f.Type.name === "Comment";
}

const ebookUI: Field[] = [
  field(
    "FontName",
    Str,
    "",
    "default font family for ebooks (e.g. Segoe UI, Georgia, Microsoft YaHei). " +
      "empty uses the engine default (typically a serif). applied as user CSS " +
      "with !important, which beats the document's own font-family even when it " +
      "comes from an inline style attribute; leave empty to keep the publisher's " +
      "fonts. wrapping quotes are stripped. a name that can't be loaded is " +
      "reported with a notification when the document opens",
  ).ver("3.7"),
  field(
    "FontSize",
    Float,
    0,
    "Base font size in points. Use a value greater than 6 and less than 256. At 0, the default is 11 " +
      "for EPUB and 8 for other reflowable formats.",
  ),
  compactArray(
    "Margin",
    Float,
    null,
    "white space around the text, in points (not screen pixels), like LayoutDx. " +
      "one number sets all four sides, two are top/bottom and left/right, four " +
      "are top, right, bottom, left - the same order as in CSS. empty keeps the " +
      "default (3 em above and below, 2 em left and right, so it follows the font " +
      "size); 0 leaves no margin at all. each value can be up to 200",
  ).ver("3.7"),
  field(
    "LineSpacing",
    Float,
    0,
    "line-height multiplier for ebook text (e.g. 1.5); 0 keeps the document or engine default. " +
      "values from 0.5 to 5 are accepted",
  ).ver("3.7"),
  field(
    "LayoutDx",
    Float,
    0,
    "Page width for ebook layout in points. Values up to 100 use the default width of 420 points.",
  ),
  field(
    "LayoutDy",
    Float,
    0,
    "Page height for ebook layout in points. Set a value above 100 for a fixed height. Otherwise the " +
      "height follows the window proportions at opening, with a fallback of 595 points.",
  ),
  field(
    "IgnoreDocumentCSS",
    Bool,
    false,
    "If true, ignore the publisher's style sheets. Ebook font, margin and line spacing settings and " +
      "CustomCSS still apply.",
  ),
  field(
    "CustomCSS",
    Str,
    null,
    "additional CSS applied to ebooks; set IgnoreDocumentCSS = true if the document's own CSS overrides it",
  ),
  field(
    "WindowBgCol",
    Color,
    "",
    "if given, sets the canvas background color for ebook documents (epub, mobi etc.)",
  ).ver("3.7"),
  field(
    "DefaultDisplayMode",
    Str,
    "",
    "Page layout for ebooks without a saved view. An empty value or page aspect uses the global " + "layout.",
  )
    .enum(kDefaultDisplayModes)
    .emptyMeans("the global DefaultDisplayMode")
    .ver("3.7"),
];

// the colors after LinkColor are optional: when empty they're derived from
// TextColor / BackgroundColor / ControlBackgroundColor. That's said in each of
// their doc comments because it's the main thing you need to know when writing
// a custom theme
const theme: Field[] = [
  field("Name", Str, "", "name of the theme, as shown in the Settings / Theme menu"),
  field("TextColor", Color, "", "color of text in menus, toolbar, tabs and sidebars"),
  field("BackgroundColor", Color, "", "background color of the window around the document"),
  field("ControlBackgroundColor", Color, "", "background color of toolbar, tabs, sidebars and dialogs"),
  field(
    "TabBarBackgroundColor",
    Color,
    "",
    "background of the tab bar behind the tabs and new tab button. Defaults to ControlBackgroundColor",
  ).ver("3.7"),
  field(
    "ActiveTabTextColor",
    Color,
    "",
    "text color of the active tab. Leave empty to adjust TextColor for contrast against the tab background",
  ).ver("3.7"),
  field(
    "ActiveTabBackgroundColor",
    Color,
    "",
    "background color of the active tab; if empty, uses ControlBackgroundColor",
  ).ver("3.7"),
  field(
    "InactiveTabBackgroundColor",
    Color,
    "",
    "background color of inactive tabs; if empty, derived from ControlBackgroundColor",
  ).ver("3.7"),
  field("LinkColor", Color, "", "color of clickable links in the UI"),
  field(
    "DisabledTextColor",
    Color,
    "",
    "color of disabled (grayed out) text; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "DarkerTextColor",
    Color,
    "",
    "color of secondary / muted text like the page label; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "HotBackgroundColor",
    Color,
    "",
    "background color of a control the mouse is over; if empty, derived from the colors above",
  ).ver("3.7"),
  field("EdgeColor", Color, "", "color of control borders and separators; if empty, derived from the colors above").ver(
    "3.7",
  ),
  field(
    "HotEdgeColor",
    Color,
    "",
    "border color of a control the mouse is over; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "DisabledEdgeColor",
    Color,
    "",
    "border color of a disabled control; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "ErrorBackgroundColor",
    Color,
    "",
    "background color of error messages; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "NotificationBackgroundColor",
    Color,
    "",
    "background color of notification tips; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "NotificationHighlightColor",
    Color,
    "",
    "background color of a highlighted notification tip; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "NotificationHighlightTextColor",
    Color,
    "",
    "text color of a highlighted notification tip; if empty, derived from the colors above",
  ).ver("3.7"),
  field(
    "HoverPreviewBackgroundColor",
    Color,
    "",
    "background of the citation hover preview's frame; if empty, pale yellow in light themes, HotBackgroundColor in dark ones",
  ).ver("3.7"),
  field(
    "HoverPreviewEdgeColor",
    Color,
    "",
    "border color of the citation hover preview; if empty, uses HotEdgeColor",
  ).ver("3.7"),
  field("ColorizeControls", Bool, false, "if true, apply the theme colors to Windows controls and window areas too"),
];

const stripGroupFields: Field[] = [
  field("Group", Int, 0, "tabs with the same number form a group in the tab strip; 0 if the tab is in none").ver("3.7"),
  field("GroupName", Str, null, "name of the tab's group").ver("3.7"),
  field("GroupColor", Color, "", "color of the tab's group").ver("3.7"),
  field("GroupCollapsed", Bool, false, "if true, the tab's group was collapsed").ver("3.7"),
];

const tabFile: Field[] = [field("Path", Str, "", "path of the document"), ...stripGroupFields];

const tabGroup: Field[] = [
  field("Name", Str, "", "name of the tab group, as shown when restoring it"),
  field("IsPinned", Bool, false, "show this saved tab group on the Home page").ver("3.7"),
  field("CoverImage", Str, null, "optional path to an image for this group's Home page cover").ver("3.7"),
  array("TabFiles", tabFile, "documents that belong to this tab group"),
  field(
    "AutoSync",
    Bool,
    false,
    "if true, the group follows the tabs of the window it was saved from or restored into",
  ).ver("3.7"),
];

// screen coordinates in real (already DPI-scaled) pixels: these are saved from
// the actual window, not authored by hand, so they must not be scaled again
const windowPos: Field[] = [
  field("X", Int, 0, "x coordinate of the top-left corner, in screen pixels"),
  field("Y", Int, 0, "y coordinate of the top-left corner, in screen pixels"),
  field("Dx", Int, 0, "width, in screen pixels"),
  field("Dy", Int, 0, "height, in screen pixels"),
];

const windowSize: Field[] = [
  field("Dx", Int, 0, "width, in screen pixels"),
  field("Dy", Int, 0, "height, in screen pixels"),
];

const pointPos: Field[] = [
  field("X", Int, 0, "x coordinate, in screen pixels"),
  field("Y", Int, 0, "y coordinate, in screen pixels"),
];

const keyboardShortcut: Field[] = [
  field(
    "Cmd",
    Str,
    "",
    "command to run, e.g. CmdOpenFile. See [the list of commands](https://www.sumatrapdfreader.org/docs/Commands)",
  ),
  field("Key", Str, "", "keyboard shortcut (e.g. Ctrl-Alt-F)"),
  field("Name", Str, null, "Name to show in the command palette.").ver("3.6"),
  field("ToolbarText", Str, null, "Text for an optional button on the main toolbar.").ver("3.6"),
  field(
    "ToolbarSvgIcon",
    Str,
    null,
    "SVG icon for the main toolbar button. If set, the icon takes precedence over ToolbarText.",
  ).ver("3.7"),
  field("CmdId", Int, null, "command id").ver("3.6").notSaved(),
];

// fractions (0 to 1) of the page's media box
const userCrop: Field[] = [
  field("X", Float, 0, "left edge, as a fraction of the page width"),
  field("Y", Float, 0, "top edge, as a fraction of the page height"),
  field("Dx", Float, 0, "width, as a fraction of the page width"),
  field("Dy", Float, 0, "height, as a fraction of the page height"),
];

const scrollPos: Field[] = [
  field("X", Float, 0, "horizontal scroll offset, in document units"),
  field("Y", Float, 0, "vertical scroll offset, in document units"),
];

// -1 means "not stored" so old favorites without ScrollPos keep jumping to the
// top of the page (GetScrollState / SetScrollState use the same sentinel)
const favoriteScrollPos: Field[] = [
  field("X", Float, -1, "horizontal position on the page, in document units; -1 if not stored"),
  field("Y", Float, -1, "vertical position on the page, in document units; -1 if not stored"),
];

// a Windows FILETIME (100-nanosecond intervals since 1601-01-01), split in two
// because the settings file has no 64-bit integer type
const fileTime: Field[] = [
  field("DwHighDateTime", Int, 0, "high 32 bits of the FILETIME"),
  field("DwLowDateTime", Int, 0, "low 32 bits of the FILETIME"),
];

const pdfHeadersFooters: Field[] = [
  field(
    "HeaderLeft",
    Str,
    null,
    "Text at the top left. Use %date, %user, %file, %page or %lastpage in any of the six fields.",
  ),
  field("HeaderCenter", Str, null, "Text at the top center."),
  field("HeaderRight", Str, null, "Text at the top right."),
  field("FooterLeft", Str, null, "Text at the bottom left."),
  field("FooterCenter", Str, "%page / %lastpage", "Text at the bottom center."),
  field("FooterRight", Str, null, "Text at the bottom right."),
  field("FontSize", Float, 10, "Text size in points."),
  field("Margin", Float, 30, "Distance from the edge of the page in points."),
];

const printerDefaults: Field[] = [
  field(
    "PrinterName",
    Str,
    null,
    "Printer to select in the classic Windows print dialog. Enter its full Windows name. " +
      "If unavailable, the Windows default is used. Leave blank to remember the last printer used during this session.",
  ).ver("3.7"),
  field(
    "PrintScale",
    Str,
    "shrink",
    "Use shrink to reduce oversized pages, fit to enlarge or reduce pages to the printable area, or " +
      "none to print at actual size.",
  ).enum(["shrink", "fit", "none"]),
  field(
    "Collate",
    Str,
    "default",
    "Order of multiple copies. collate prints complete sets, nocollate groups copies of each page, " +
      "and default uses the printer setting.",
  )
    .enum(["default", "collate", "nocollate"])
    .ver("3.7"),
  field(
    "PrintDpi",
    Float,
    0,
    "resolution to assume for the document when printing at original size (e.g. 300 for a 300 dpi scan whose file doesn't say); 0 uses the resolution recorded in the file",
  ).ver("3.7"),
  field(
    "AutoRotate",
    Bool,
    true,
    "default for the Print dialog's Rotate wide pages to fit the paper: if true, a page wider than it is tall is turned 90° to fill the paper",
  ).ver("3.7"),
  field(
    "PageAlign",
    Str,
    "center",
    "where a page smaller than the paper is printed: centered, at the top (centered horizontally) or in the top left corner. Not used when PrintScale is none",
  )
    .enum(["center", "top", "topleft"])
    .ver("3.7"),
];

// HighlightOffset / HighlightWidth are in document units (multiplied by the
// current zoom when drawn), not screen pixels, so they must not be DPI-scaled
const forwardSearch: Field[] = [
  field(
    "HighlightOffset",
    Int,
    0,
    "if greater than 0, the forward search result is marked with a bar down the left " +
      "side of the page instead of highlighting the matched text. The value is how far " +
      "the bar sits from the left edge of the page, in document units",
  ),
  field(
    "HighlightWidth",
    Int,
    15,
    "width of that bar in document units (only used when HighlightOffset is greater than 0)",
  ),
  field("HighlightColor", Color, rgb(0x65, 0x81, 0xff), "color used for the forward search highlight"),
  field(
    "HighlightPermanent",
    Bool,
    false,
    "if true, the highlight stays visible until the next mouse click instead of fading away after a few seconds",
  ),
];

// WindowMargin / PageSpacing are pixels at 100% display scaling: DisplayModel
// ::SetUiDpi() scales them to the dpi of the window showing the document
const windowMarginFixedPageUI: Field[] = [
  field("Top", Int, 2, "space between the top of the window and the document, in pixels at 100% display scaling"),
  field("Right", Int, 4, "space between the right of the window and the document, in pixels at 100% display scaling"),
  field("Bottom", Int, 2, "space between the bottom of the window and the document, in pixels at 100% display scaling"),
  field("Left", Int, 4, "space between the left of the window and the document, in pixels at 100% display scaling"),
];

const windowMarginComicBookUI: Field[] = [
  field("Top", Int, 0, "space between the top of the window and the document, in pixels at 100% display scaling"),
  field("Right", Int, 0, "space between the right of the window and the document, in pixels at 100% display scaling"),
  field("Bottom", Int, 0, "space between the bottom of the window and the document, in pixels at 100% display scaling"),
  field("Left", Int, 0, "space between the left of the window and the document, in pixels at 100% display scaling"),
];

const pageSpacing: Field[] = [
  field("Dx", Int, 4, "horizontal gap between two pages, in pixels at 100% display scaling"),
  field("Dy", Int, 4, "vertical gap between two pages, in pixels at 100% display scaling"),
];

const pageGrid: Field[] = [
  field("Width", Float, 72, "distance between major vertical grid lines, in PDF points (1/72 inch)").ver("3.7"),
  field("Height", Float, 72, "distance between major horizontal grid lines, in PDF points").ver("3.7"),
  field(
    "Subdivisions",
    Int,
    4,
    "Number of equal intervals along each side of a major grid cell. For example, 4 gives three " +
      "minor lines between major lines. Use 1 for major lines only.",
  ).ver("3.7"),
  field("OffsetX", Float, 0, "horizontal origin offset from the left of the page, in PDF points").ver("3.7"),
  field("OffsetY", Float, 0, "vertical origin offset from the bottom of the page, in PDF points").ver("3.7"),
  field(
    "Slant",
    Float,
    90,
    "Angle of the grid's vertical lines in degrees from the rightward horizontal, from 15 to 165. " +
      "Use 90 for upright lines or 52 to 60 for a rightward slant.",
  ).ver("3.7"),
  field("Color", Color, rgb(128, 128, 255), "color of the page grid overlay").ver("3.7"),
  field("Style", Str, "dots", "grid overlay style: dots (marks at intersections), dotted (dotted lines), or solid")
    .enum(["dots", "dotted", "solid"])
    .ver("3.7"),
  field(
    "Units",
    Str,
    "in",
    "Display units in Configure Page Grid. Width, height and offsets are always stored in PDF " + "points.",
  )
    .enum(["pt", "in", "mm", "cm"])
    .ver("3.7"),
];

const fixedPageUI: Field[] = [
  field("Grayscale", Bool, false, "if true, render document pages in grayscale. Toggle with CmdToggleGrayscale").ver(
    "3.7",
  ),
  field(
    "NightLight",
    Bool,
    false,
    "if true, render document pages warmer, with less blue light, like Windows' night light. Toggle with CmdToggleNightLight",
  ).ver("3.7"),
  field("NightLightStrength", Int, 50, "how warm the night light makes pages, from 0 (not at all) to 100").ver("3.7"),
  field(
    "TextColor",
    Color,
    rgb(0x00, 0x00, 0x00),
    "Replaces black in rendered pages, including ebooks. A custom text or background color takes " +
      "precedence over the theme's page colors.",
  ),
  field(
    "BackgroundColor",
    Color,
    rgb(0xff, 0xff, 0xff),
    "Replaces white in rendered pages, including ebooks. A custom text or background color takes " +
      "precedence over the theme's page colors.",
  ),
  field(
    "SelectionColor",
    Color,
    rgb(0xff, 0xff, 0x00),
    "color value for the text selection rectangle (also used to highlight found text). " +
      "Use an #aarrggbb value to control opacity: a smaller alpha (e.g. #40ffff00) makes the " +
      "selection more transparent so the selected text stays crisp; #rrggbb uses the default opacity",
  ).ver("2.4"),
  compactStruct(
    "WindowMargin",
    windowMarginFixedPageUI,
    "Space around the document in pixels at 100% display scaling. Enter four nonnegative values in " +
      "top, right, bottom, left order.",
  ),
  compactStruct(
    "PageSpacing",
    pageSpacing,
    "Horizontal gap between columns and vertical gap between rows of pages. Enter two nonnegative " +
      "values in pixels at 100% display scaling.",
  ).structName("Size"),
  compactArray(
    "GradientColors",
    Color,
    null,
    "Up to three space-separated colors for the background around the pages, for example #2828aa " +
      "#28aa28 #aa2828. The background changes as you scroll through the document.",
  ),
  field("WindowBgCol", Color, "", "if given, sets the canvas background color for PDF, DjVu and XPS files").ver("3.7"),
  struct(
    "PageGrid",
    pageGrid,
    "measurement grid overlay (View > Show > Page Grid). Spacing, slant and style are saved; showing the grid is session-only. Drag a grid line while Configure Page Grid is open, or Alt+drag, to resize cells with equal width and height",
  ).ver("3.7"),
];

const comicBookUI: Field[] = [
  compactStruct(
    "WindowMargin",
    windowMarginComicBookUI,
    "Space around the document in pixels at 100% display scaling. Enter four nonnegative values in " +
      "top, right, bottom, left order.",
  ),
  compactStruct(
    "PageSpacing",
    pageSpacing,
    "Horizontal gap between columns and vertical gap between rows of pages. Enter two nonnegative " +
      "values in pixels at 100% display scaling.",
  ).structName("Size"),
  field(
    "CbxMangaMode",
    Bool,
    false,
    "if true, documents that don't state their own reading direction default to manga mode, i.e. right to left. A document that states a direction (PDF ViewerPreferences/Direction, or an EPUB with page-progression-direction) is shown the way it asks for",
  ),
  field("WindowBgCol", Color, "", "if given, sets the canvas background color for comic book files").ver("3.7"),
  field(
    "LimitToWindowWidth",
    Bool,
    false,
    "if true, absolute zoom never makes a page wider than the window (each page is capped at Fit Width). " +
      "Useful for comics/manga with double-page spreads that are much wider than regular pages (issue #2197)",
  ).ver("3.7"),
  field(
    "LimitToWindowHeight",
    Bool,
    false,
    "if true, absolute zoom never makes a page taller than the window (each page is capped at Fit Height)",
  ).ver("3.7"),
  field(
    "AutoRotateWidePages",
    Bool,
    false,
    "if true, in single-page layouts a page wider than it is tall (a double-page spread) is rotated so " +
      "its long side follows the window's, and Fit Page shows it as large as the other pages. " +
      "With the document rotated 90 degrees the spread shows upright (issue #6305)",
  ).ver("3.7"),
  field(
    "DefaultDisplayMode",
    Str,
    "",
    "Page layout for comic books and image folders without a saved view. An empty value or page " +
      "aspect uses the global layout.",
  )
    .enum(kDefaultDisplayModes)
    .emptyMeans("the global DefaultDisplayMode")
    .ver("3.7"),
  field("DefaultZoom", Str, "", "Default zoom for comic books. Leave empty for fit page. " + zoomValues).ver("3.7"),
  field("DefaultZoomFloat", Float, 0, "value of DefaultZoom for internal usage").notSaved(),
  field(
    "LandscapeAsSpread",
    Bool,
    true,
    "if true, in facing and book view a landscape page (wider than tall) occupies the whole two-page row " +
      "instead of pairing with the next page. For comics that store double-page spreads as one image " +
      "(issues #1324, #872)",
  ).ver("3.7"),
];

const imageUI: Field[] = [
  field("WindowBgCol", Color, "", "if given, sets the canvas background color for image files").ver("3.7"),
  field("DefaultZoom", Str, "shrink to fit", "Default zoom for images. " + zoomValues).ver("3.7"),
  field("DefaultZoomFloat", Float, 0, "value of DefaultZoom for internal usage").notSaved(),
  field(
    "LimitToWindowWidth",
    Bool,
    false,
    "if true, absolute zoom never makes a page wider than the window (each page is capped at Fit Width). " +
      "Useful for image folders with mixed aspect ratios (issue #2197)",
  ).ver("3.7"),
  field(
    "LimitToWindowHeight",
    Bool,
    false,
    "if true, absolute zoom never makes a page taller than the window (each page is capped at Fit Height)",
  ).ver("3.7"),
  field(
    "LandscapeAsSpread",
    Bool,
    true,
    "if true, in facing and book view a landscape page (wider than tall) occupies the whole two-page row " +
      "instead of pairing with the next page (issues #1324, #872)",
  ).ver("3.7"),
];

const chmUI: Field[] = [
  field(
    "UseFixedPageUI",
    Bool,
    false,
    "If true, display CHM files as fixed pages. The fixed-page view is also used when the browser " +
      "view is unavailable.",
  ),
  field(
    "FontName",
    Str,
    null,
    "font family for the CHM fixed-page view (e.g. Segoe UI, Georgia, Microsoft YaHei). " +
      "empty uses EBookUI.FontName or the engine default. overrides fonts specified by the document; " +
      "wrapping quotes are stripped",
  ).ver("3.7"),
];

const markdownUI: Field[] = [
  field("MaxContentWidth", Int, 0, "maximum browser reading width in CSS pixels; 0 uses the default (980)").ver("3.7"),
  field("FontName", Str, "", "font family for Markdown prose").emptyMeans("the viewer default").ver("3.7"),
  field(
    "FontSize",
    Float,
    0,
    "Base text size in points. Enter a positive value below 256 or use 0 for the viewer or document " + "default.",
  ).ver("3.7"),
  field(
    "LineSpacing",
    Float,
    0,
    "prose line-height multiplier from 0.5 to 5; 0 keeps the viewer or document default",
  ).ver("3.7"),
  field(
    "UseFixedPageUI",
    Bool,
    false,
    "If true, render Markdown as fixed pages with MuPDF. If false, use the scrolling view when " + "available.",
  ),
  field(
    "PreserveLineBreaks",
    Bool,
    false,
    "if true, preserve source line breaks in Markdown; false uses standard Markdown paragraph wrapping",
  ).ver("3.7"),
];

const htmlUI: Field[] = [
  field("FontName", Str, "", "font family for HTML prose").emptyMeans("the viewer default").ver("3.7"),
  field(
    "FontSize",
    Float,
    0,
    "Base text size in points. Enter a positive value below 256 or use 0 for the viewer or document " + "default.",
  ).ver("3.7"),
  field(
    "LineSpacing",
    Float,
    0,
    "prose line-height multiplier from 0.5 to 5; 0 keeps the viewer or document default",
  ).ver("3.7"),
  field(
    "UseFixedPageUI",
    Bool,
    false,
    "If true, render HTML as fixed pages with MuPDF. If false, use the browser view when available.",
  ),
];

const codexBuild: Field[] = [
  field("Model", Str, "gpt-5.5", "Codex model ID for -m (e.g. gpt-5.5, gpt-5.4, o3)"),
  field(
    "Models",
    Str,
    "",
    "extra Codex model IDs for the dropdown, comma-separated; used in addition to models reported by Codex",
  ),
  field("Sandbox", Int, 1, "Codex sandbox mode: 0=read-only, 1=workspace-write, 2=danger-full-access"),
  field("SkipSandbox", Bool, false, "if true, bypass both approvals and the sandbox, overriding CodexBuild.Sandbox"),
  field("BgColor", Color, "#ffffff", "background color of the OpenAI Codex chat panel"),
];

const grokBuild: Field[] = [
  field("Model", Str, "grok-4.5", "Grok model ID for --model (e.g. grok-4.5)"),
  field(
    "Models",
    Str,
    "",
    "extra Grok model IDs for the dropdown, comma-separated; used in addition to models reported by Grok",
  ),
  field("Effort", Int, 1, "Grok effort level: 0=Low, 1=Medium, 2=High, 3=XHigh, 4=Max"),
  field("AlwaysApprove", Bool, false, "if true, pass --always-approve to Grok Build (auto-approve tool executions)"),
  field("BgColor", Color, "#ffffff", "background color of the Grok Build chat panel"),
];

const claudeCode: Field[] = [
  field(
    "Model",
    Str,
    "sonnet",
    "Claude model alias for --model (e.g. sonnet, opus, haiku); uses opus if not in the model list",
  ),
  field(
    "Models",
    Str,
    "",
    "extra Claude model aliases for the dropdown, comma-separated; documented Claude Code aliases are always included",
  ),
  field("Effort", Int, 1, "Claude effort level: 0=Low, 1=Medium, 2=High, 3=Max"),
  field("SkipPermissions", Bool, false, "if true, pass --dangerously-skip-permissions to Claude Code"),
  field("BgColor", Color, "#ffffff", "background color of the Claude Code chat panel"),
];

const antiGravity: Field[] = [
  field("Model", Str, "gemini-3.8-flash-medium", "Antigravity model ID for --model (e.g. gemini-3.8-flash-medium)"),
  field("Models", Str, "", "extra Antigravity model IDs for the dropdown, comma-separated"),
  field("Effort", Int, 1, "Antigravity effort level: 0=Low, 1=Medium, 2=High, 3=Max"),
  field(
    "AutoApprove",
    Bool,
    false,
    "if true, pass --dangerously-skip-permissions to Antigravity CLI, allowing all tool calls, " +
      "including file changes and command execution, without asking",
  ),
  field("BgColor", Color, "#ffffff", "background color of the Antigravity chat panel"),
];

const customAI: Field[] = [
  field("Name", Str, "Custom AI", "display name of the OpenAI-compatible chat provider"),
  field("BaseURL", Str, "", "OpenAI-compatible API base URL, such as https://api.deepseek.com/v1"),
  field(
    "AllowInsecureHTTP",
    Bool,
    false,
    "allow HTTP beyond localhost. HTTP sends the API key, chat and document text without encryption",
  ),
  field(
    "ApiKeyEnv",
    Str,
    "CUSTOM_AI_API_KEY",
    "name of the environment variable holding the API key. A non-empty value takes precedence over ApiKey",
  ),
  field(
    "ApiKey",
    Str,
    "",
    "API key stored in plain text in this file. To keep it out of the file, use the environment " +
      "variable named by ApiKeyEnv. Crash reports omit this field.",
  ).secret(),
  field("UseCredentialManager", Bool, false, "use the Windows credential saved for this API endpoint").internal(),
  field("Model", Str, "", "model ID accepted by the provider"),
  field("Models", Str, "", "additional model IDs, comma-separated"),
  field(
    "Context",
    Str,
    "none",
    "text to send with each question: none or current page. Entire document and page range are tab-only choices",
  ),
  field("BgColor", Color, "#ffffff", "background color of the custom AI chat panel"),
];

const aiChat: Field[] = [
  field("FontName", Str, "", "font of the chat messages; empty uses Segoe UI"),
  field("FontSize", Int, 0, "Chat text size in pixels, from 6 to 72. Set to 0 for the default of 13."),
  field(
    "LineSpacing",
    Float,
    0,
    "line-height multiplier for chat text (e.g. 1.6); 0 means the default (1.5). values from 1 to 3 are accepted",
  ),
  field(
    "MessagePadding",
    Int,
    -1,
    "Space inside each chat bubble in pixels, from 0 to 64. Use -1 for the default of 8.",
  ),
  field(
    "Bubbles",
    Bool,
    true,
    "if true, your questions and the replies are shown in message boxes; if false, as plain text separated by lines",
  ),
];

const readingBar: Field[] = [
  field(
    "Background",
    Color,
    rgba(255, 224, 130, 0x66),
    "fill of the reading bar in highlight mode. #aarrggbb sets opacity " +
      "(00 = transparent, FF = opaque); #rrggbb is fully opaque",
  ).ver("3.7"),
  field(
    "Invert",
    Bool,
    false,
    "if true, dim the page except the reading bar (screen mask); if false, draw a colored highlight band",
  ).ver("3.7"),
  field(
    "Height",
    Int,
    0,
    "height of the reading bar in pixels at 96 DPI; 0 uses a default of about three lines. " +
      "dragging the top or bottom edge of the bar also changes this",
  ).ver("3.7"),
];

const fullscreen: Field[] = [
  field(
    "ShowToolbar",
    Bool,
    false,
    "legacy bool for fullscreen toolbar, only read from a settings file without Fullscreen.Toolbar " +
      "(internal; use Fullscreen.Toolbar instead)",
  ).internal(),
  field(
    "Toolbar",
    Str,
    "hide",
    "toolbar mode in fullscreen: show (pinned), hide (no toolbar), overlay " +
      "(toolbar floats over the page, only shown when the mouse is near it)",
  )
    .enum(kToolbarModes)
    .ver("3.7"),
  field("ShowMenubar", Bool, false, "if true, show the menu bar in fullscreen mode"),
  field(
    "DisplayMode",
    Str,
    "",
    "page layout in presentation (Ctrl+L) and windowed fullscreen (Shift+Ctrl+L / F11). " +
      "empty keeps the current behavior: presentation uses single page, windowed fullscreen " +
      "keeps the existing layout",
  )
    .enum(kDisplayModes)
    .emptyMeans("single page in presentation, the current layout in windowed fullscreen")
    .ver("3.7"),
];

const externalViewer: Field[] = [
  field(
    "CommandLine",
    Str,
    null,
    "command line with which to call the external viewer, may contain " +
      '%p for page number and "%1" for the file name (add quotation ' +
      "marks around paths containing spaces)",
  ),
  field("Name", Str, null, "name of the external viewer to be shown in the menu (implied by CommandLine if missing)"),
  field(
    "Filter",
    Str,
    null,
    "optional filter for which file types the menu item is to be shown; separate multiple entries using ';' and don't include any spaces (e.g. *.pdf;*.xps for all PDF and XPS documents)",
  ),
  field("Key", Str, null, "Optional keyboard shortcut, for example Alt+7.").ver("3.6"),
  field("ToolbarText", Str, null, "Text for an optional button on the main toolbar.").ver("3.7"),
  field(
    "ToolbarSvgIcon",
    Str,
    null,
    "SVG icon for the main toolbar button. If set, the icon takes precedence over ToolbarText.",
  ).ver("3.7"),
];

const textSnippet: Field[] = [
  field("Name", Str, null, "name shown in the context menu and the command palette"),
  field("Text", Str, null, "text of the free text annotation it inserts; \\n starts a new line"),
  field("Key", Str, null, "keyboard shortcut"),
];

const stamp: Field[] = [
  field(
    "Text",
    Str,
    null,
    "text of the stamp; \\n starts a new line. ${date}, ${time} and ${user} are replaced when the stamp is placed",
  ),
  field("Color", Color, "", "color of the stamp's text and frame. If not set, red"),
  field("Key", Str, null, "keyboard shortcut"),
];

const selectionHandler: Field[] = [
  field(
    "URL",
    Str,
    null,
    "url to invoke for the selection. ${selection} is the selected text, ${userlang} the UI language (e.g. 'de'), ${selectionPosition} the selection's screen rect as x,y,dx,dy",
  ),
  field("Name", Str, null, "Name shown in the context menu when text is selected."),
  field("Key", Str, null, "keyboard shortcut").ver("3.6"),
  field(
    "Exe",
    Str,
    null,
    "Command line to run instead of opening URL. Use ${selectionfile} for the path to a temporary " +
      "UTF-8 file containing the selection, or ${selectionPosition} for its screen coordinates and " +
      "size (x,y,width,height).",
  ).ver("3.7"),
  field(
    "Method",
    Str,
    "GET",
    "how to send the selection. GET (default) puts it in the URL, which limits how much text " +
      "fits. POST sends it in the request body with no length limit and shows the response. " +
      "POST-VIA-BROWSER submits a form from your browser instead, so the service sees your " +
      "normal browser session (cookies, logins)",
  ).ver("3.7"),
  field(
    "Body",
    Str,
    null,
    "request body for POST / POST-VIA-BROWSER; the same ${selection}, ${selectionjson}, " +
      "${userlang} and ${selectionPosition} substitutions apply. If unset, the body is the raw selection",
  ).ver("3.7"),
  field(
    "ContentType",
    Str,
    null,
    "value of the Content-Type header for POST. Defaults to 'text/plain; charset=utf-8', which " +
      "matches the default raw-selection body. Use 'application/json' or " +
      "'application/x-www-form-urlencoded' when Body is in that format. Ignored by " +
      "POST-VIA-BROWSER, which always submits a form",
  ).ver("3.7"),
  field(
    "Headers",
    Str,
    null,
    "extra HTTP headers for POST, one per line as 'Name: value' (use \\n to separate them in " +
      "this file). Needed for services that authenticate with an api key, e.g. " +
      "'Authorization: Bearer sk-...'. Ignored by POST-VIA-BROWSER. Note that anything you put " +
      "here is stored in plain text in this settings file",
  ).ver("3.7"),
  field(
    "SelectToolbarNameOrSvg",
    Str,
    null,
    "if set, the handler also gets a button on the floating selection toolbar. " +
      "The value is the button's text, or, if it starts with '<svg', an icon to draw instead. " +
      "SVG buttons use Name as their tooltip and ToolbarSize as their icon size",
  ).ver("3.7"),
  field("ToolbarText", Str, null, "if set, the handler also gets a button on the main toolbar with this label").ver(
    "3.7",
  ),
  field(
    "ToolbarSvgIcon",
    Str,
    null,
    "optional SVG icon for that main-toolbar button; if both ToolbarSvgIcon and ToolbarText are set, the icon is used",
  ).ver("3.7"),
];

const annotations: Field[] = [
  field(
    "HighlightColor",
    Color,
    rgb(0xff, 0xff, 0x0),
    "color of newly created highlight annotations. Use an #aarrggbb value to set " +
      "default opacity (00 = transparent, FF = opaque); #rrggbb is fully opaque",
  ),
  field(
    "CommentColor",
    Color,
    "",
    "color of the highlight Add Comment makes. #aarrggbb sets its opacity as in HighlightColor. " +
      "If not set, HighlightColor is used",
  ).ver("3.7"),
  field(
    "UnderlineColor",
    Color,
    rgb(0x8b, 0xf0, 0x5d),
    "color of newly created underline annotations. #aarrggbb sets default opacity " + "the same way as HighlightColor",
  ),
  field(
    "SquigglyColor",
    Color,
    rgb(0xf1, 0x99, 0xd2),
    "color of newly created squiggly underline annotations. #aarrggbb sets default opacity " +
      "the same way as HighlightColor",
  ).ver("3.5"),
  field(
    "StrikeOutColor",
    Color,
    rgb(0xe2, 0x47, 0x45),
    "color of newly created strike out annotations. #aarrggbb sets default opacity " + "the same way as HighlightColor",
  ).ver("3.5"),
  field("FreeTextColor", Color, "", "text color of newly created free text annotations").ver("3.5"),
  field("FreeTextBackgroundColor", Color, "", "background color of newly created free text annotations").ver("3.6"),
  field(
    "FreeTextOpacity",
    Int,
    100,
    "opacity of free text annotation in percent (0-100); 0 - fully transparent (invisible), 50 - half transparent, 100 - fully opaque",
  ).ver("3.6"),
  // sizes are in PDF user space units (points), not screen pixels: they're
  // part of the document, so they must not be DPI-scaled
  field("FreeTextSize", Int, 12, "font size of free text annotations, in points").ver("3.5"),
  field("FreeTextBorderWidth", Int, 1, "border width of free text annotations, in points").ver("3.5"),
  field(
    "FreeTextAlignment",
    Str,
    "left",
    "Horizontal alignment of text in new free text annotations. Choose right for right-aligned text, " +
      "including Arabic, Hebrew or Persian.",
  )
    .enum(["left", "center", "right"])
    .ver("3.7"),
  field(
    "PresetColors",
    Str,
    "#ffff00 #8bf05d #99defa #f199d2 #e24745 #ff0000 #0000ff #000000",
    "colors offered by the drop-down on the annotation toolbar's buttons, separated by space. " +
      "Picking one sets the color of new annotations of that type. The color a button currently makes " +
      "annotations in is added when it is missing",
  ).ver("3.7"),
  field("TextIconColor", Color, "", "color of newly created text (sticky note) annotations"),
  field(
    "LineColor",
    Color,
    "",
    "color of newly created line annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "PolyLineColor",
    Color,
    "",
    "color of newly created polyline annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "SquareColor",
    Color,
    "",
    "color of newly created square annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "CircleColor",
    Color,
    "",
    "color of newly created circle annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "PolygonColor",
    Color,
    "",
    "color of newly created polygon annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "InkColor",
    Color,
    rgba(0xff, 0xff, 0x0, 0x66),
    "color of newly created ink annotations, as #aarrggbb: the alpha is how translucent the stroke is " +
      "(00 = transparent, FF = opaque), so the color is exactly what ends up on the page",
  ).ver("3.7"),
  field(
    "InkColors",
    Str,
    "#66ffff00 #668bf05d #6699defa #66f199d2 #66e24745",
    "colors offered by the ink button's drop-down, separated by space. Use #aarrggbb values: " +
      "the alpha is the stroke's opacity. The color ink currently draws in is added when it is missing",
  ).ver("3.7"),
  field("InkBorderWidth", Int, 16, "width of the stroke of new ink annotations, in points").ver("3.7"),
  field(
    "InkGroupDelay",
    Int,
    1000,
    "maximum pause in milliseconds between ink strokes on the same page with the same pen to group them " +
      "into one annotation. Set to 0 to keep each stroke separate",
  ).ver("3.7"),
  field(
    "StampColor",
    Color,
    "",
    "color of newly created stamp annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "CaretColor",
    Color,
    "",
    "color of newly created caret annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "FileAttachmentColor",
    Color,
    "",
    "color of newly created file attachment annotations. If not set, the PDF engine's default (red) is used",
  ).ver("3.7"),
  field(
    "TextIconType",
    Str,
    "note",
    "icon shown for text (sticky note) annotations: comment, help, insert, key, " +
      "new paragraph, note or paragraph. If not set, note is used",
  ).enum(["comment", "help", "insert", "key", "new paragraph", "note", "paragraph"]),
  field(
    "DefaultAuthor",
    Str,
    "",
    "Author of new annotations. Leave empty to use the current user name or enter (none) to omit the " + "author.",
  ).ver("3.4"),
  field(
    "SignatureImage",
    Str,
    null,
    "image (e.g. a transparent .png of your signature) that Sign with Image stamps on the page. " +
      "If not set, or the file is missing, Sign with Image asks for an image",
  ).ver("3.7"),
  field(
    "PopupFontSize",
    Int,
    0,
    "font size of the card that shows an annotation's text when it is clicked, in pixels; " +
      "0 uses UIFontSize. Not scaled by the display scaling",
  ).ver("3.7"),
];

const favorite: Field[] = [
  field("Name", Str, null, "name of this favorite as shown in the menu"),
  field("PageNo", Str, "1", "Bookmarked page number, or bm:<bookmark> for a location in a book with chapters."),
  field(
    "PageLabel",
    Str,
    null,
    "label for this page (only present if logical and physical page numbers are not the same)",
  ),
  compactStruct(
    "ScrollPos",
    favoriteScrollPos,
    "position on the page when the favorite was added (document units; -1 if not stored)",
  )
    .structName("PointF")
    .ver("3.7"),
  field("Floating", Bool, false, "follow scrolling after selecting this favorite or updating its position").ver("3.7"),
  field("RuntimeId", Int, 0, "identity for live menus, bookmarks and scrolling").notSaved(),
  // search-start mark ("/") from Find; session-only. Field is in metadata so
  // SerializeStruct can skip array elements with IsTemporary=true; the field
  // itself is never written (SettingsUtil) (issue #5862)
  field("IsTemporary", Bool, false, "If true, this favorite lasts only for the current session.").internal().ver("3.7"),
];

// per-document version of the EBookUI section. Every field means "unset" when
// it's empty / 0, in which case the global EBookUI value is used, so a document
// can override just the font and keep the rest.
const fileEBookUI: Field[] = [
  field(
    "FontName",
    Str,
    "",
    "font family for this document (e.g. Segoe UI, Microsoft YaHei); " + "empty uses EBookUI.FontName",
  ).ver("3.7"),
  field("FontSize", Float, 0, "font size in points for this document; 0 uses EBookUI.FontSize").ver("3.7"),
  compactArray(
    "Margin",
    Float,
    null,
    "white space around the text for this document, in points; one, two or four " +
      "values like EBookUI.Margin. empty uses EBookUI.Margin",
  ).ver("3.7"),
  field("LineSpacing", Float, 0, "line-height multiplier for this document (e.g. 1.5); 0 uses EBookUI.LineSpacing").ver(
    "3.7",
  ),
  field(
    "LayoutDx",
    Float,
    0,
    "width of the page this document is laid out into, in points; 0 uses EBookUI.LayoutDx",
  ).ver("3.7"),
  field(
    "LayoutDy",
    Float,
    0,
    "height of the page this document is laid out into, in points; 0 uses EBookUI.LayoutDy",
  ).ver("3.7"),
  field(
    "IgnoreDocumentCSS",
    Str,
    "",
    "whether the CSS in this document is ignored: true or false; " + "empty uses EBookUI.IgnoreDocumentCSS",
  ).ver("3.7"),
  field("CustomCSS", Str, "", "additional CSS applied to this document; empty uses EBookUI.CustomCSS").ver("3.7"),
];

const fileState: Field[] = [
  field("DocTitle", Str, null, "document title for Home search"),
  field("DocAuthor", Str, null, "document author for Home search"),
  field("FilePath", Str, null, "path of the document"),
  array("Favorites", favorite, "pages of this document bookmarked in the Favorites menu"),
  field("IsPinned", Bool, false, "If true, keep this document pinned on the home page as other files are opened."),
  field(
    "IsMissing",
    Bool,
    false,
    "if true, the document can no longer be found. State worth keeping is still " +
      "remembered, so the entry is hidden rather than removed",
  ).doc("If true, hide the missing file from the document history while retaining its saved information."),
  field(
    "OpenCount",
    Int,
    0,
    "how often the document was opened, halved every week so that the Frequently Read " +
      "list reflects what's relevant now instead of what used to be opened a lot",
  ).doc(
    "Number of times the file was opened, halved each week so recent opens count more when sorting " + "by frequency.",
  ),
  compactStruct("LastClosedTime", fileTime, "when this document was last closed; zero if never")
    .structName("FILETIME")
    .ver("3.7"),
  field(
    "DecryptionKey",
    Str,
    null,
    "hex encoded MD5 fingerprint of the file content (32 chars) followed by the " +
      "crypt key (64 chars); only applies to PDF documents",
  )
    .secret()
    .doc(
      "Saved key for reopening a protected PDF without entering its password again. Keep the settings " +
        "file private.",
    ),
  structPtr(
    "EBookUI",
    "FileEBookUI",
    fileEBookUI,
    "Ebook preferences for this document. Empty or zero values inherit the corresponding EBookUI " +
      "settings. Use FileStates.BgCol and FileStates.DisplayMode for the canvas color and layout.",
  ).ver("3.7"),
  field(
    "UseDefaultState",
    Bool,
    false,
    "If true, use the default view when opening this document. The saved page, zoom and layout are " + "ignored.",
  ),
  field(
    "DisplayMode",
    Str,
    "automatic",
    "how pages are laid out for this document. The string is the persisted form of " +
      "DisplayModel::displayMode, so it's parsed after deserialization and written back " +
      "before serialization",
  )
    .enum(kDisplayModes)
    .doc("layout of pages"),
  field("SplitView", Str, null, "layout and position of the second view of this document").ver("3.7"),
  compactStruct("ScrollPos", scrollPos, "Horizontal and vertical position on the page in document units.").structName(
    "PointF",
  ),
  field("PageNo", Str, "1", "Last page read, or bm:<bookmark> for a location in a book with chapters."),
  field(
    "PageCount",
    Int,
    0,
    "number of pages in the document when it was last open; 0 if unknown. Used to show reading progress on the home page",
  ).ver("3.7"),
  field("FlatPageNo", Int, 0, "last whole-book page for a chapter bookmark, or 0 if pagination was incomplete"),
  field("Zoom", Str, "fit page", "Saved zoom. " + zoomValues),
  field("Rotation", Int, 0, "how far pages have been rotated as a multiple of 90 degrees"),
  field(
    "WindowState",
    Int,
    0,
    "Saved window state. 0 means unset, 1 normal, 2 maximized, 3 fullscreen and 4 minimized.",
  ),
  compactStruct(
    "WindowPos",
    windowPos,
    "Saved window position and size in screen pixels. The window can be on any monitor.",
  ).structName("Rect"),
  field("ShowToc", Bool, true, "if true, show the table of contents (Bookmarks) sidebar when the document has one"),
  field(
    "SidebarView",
    Str,
    null,
    "what the sidebar's top panel shows: bookmarks (the default), thumbnails, favorites, signatures or layers",
  )
    .enum(sidebarViews)
    .emptyMeans("bookmarks")
    .ver("3.7"),
  field("SidebarDx", Int, 0, "width of the bookmarks / favorites sidebar in screen pixels, as last resized"),
  field("DisplayR2L", Bool, false, "if true, the document is displayed right-to-left in facing and book view modes"),
  field(
    "UniformPageWidth",
    Bool,
    false,
    "if true, percentage zoom scales every page to the width page 1 has at that zoom level",
  ).ver("3.7"),
  field(
    "Columns",
    Int,
    0,
    "number of pages shown side by side in facing / multi-column layouts: 0 uses the mode default " +
      "(1 single page, 2 facing), 2 to 8 is an explicit column count (View / Columns)",
  ).ver("3.7"),
  field(
    "AutomaticColumns",
    Bool,
    false,
    "if true, show as many pages side by side as fit in the window at the current zoom (View / Columns)",
  ).ver("3.7"),
  field("TrimEmptyMargins", Bool, false, "if true, empty margins around page content are trimmed from display").ver(
    "3.7",
  ),
  field(
    "TrimTopBottom",
    Bool,
    false,
    "if true, the empty space above and below each page's content is trimmed from display",
  ).ver("3.7"),
  field("TrimHeadersFooters", Bool, false, "if true, running headers and footers are trimmed from display too").ver(
    "3.7",
  ),
  field("TrimTop", Float, 0, "fraction of every page's height trimmed off its top by hand (0 to 0.45)").ver("3.7"),
  field("TrimBottom", Float, 0, "fraction of every page's height trimmed off its bottom by hand (0 to 0.45)").ver(
    "3.7",
  ),
  compactStruct(
    "UserCrop",
    userCrop,
    "Visible area of each page, set with CmdTrimPagesToSelection. The four values are left, top, " +
      "width and height as fractions of the page dimensions. All zeros show the entire page.",
  )
    .structName("RectF")
    .ver("3.7"),
  field(
    "FreePan",
    Bool,
    false,
    "if true, the view can be panned past the page edges, so any part of a page can be brought to the center of the window",
  ).ver("3.7"),
  field(
    "FacingStepOne",
    Bool,
    false,
    "If true, move one page at a time when displaying multiple columns. For example, pages 1 and 2 " +
      "are followed by pages 2 and 3.",
  ).ver("3.7"),
  field("Mirror", Bool, false, "if true, pages are shown (and printed) mirrored left to right").ver("3.7"),
  field(
    "ReadingAutoScrollSpeed",
    Float,
    0,
    "Automatically Scroll speed for this document, in pixels per second; 0 uses the global ReadingAutoScrollSpeed",
  ).ver("3.7"),
  field(
    "ReadColumns",
    Bool,
    false,
    "if true, scrolling reads a two-column page down its left column, then its right one (View / Read Columns)",
  ).ver("3.7"),
  field(
    "Brightness",
    Int,
    0,
    "brightness of rendered pages, -100 to 100; 0 leaves them unchanged. Set with CmdAdjustBrightness",
  ).ver("3.7"),
  field(
    "Contrast",
    Int,
    0,
    "contrast of rendered pages, -100 to 100; 0 leaves them unchanged. Set with CmdAdjustContrast",
  ).ver("3.7"),
  field(
    "BgCol",
    Color,
    "",
    "Background color around the pages of this document. Leave empty to use the usual canvas color.",
  ).ver("3.7"),
  field("TabCol", Color, "", "if given, overrides the tab color for this document").ver("3.7"),
  field(
    "LayerStates",
    Str,
    null,
    "visibility of the PDF's layers (optional content groups), if changed: 1 (shown) or 0 (hidden) for each layer, in document order",
  ).ver("3.7"),
  field("MeasurementScale", Float, 0, "calibrated measurement units per document coordinate; 0 uses points"),
  field("MeasurementUnit", Str, null, "unit name for calibrated measurements"),
  field("Measurements", Str, null, "finished measurements in page coordinates"),
  field(
    "ContentSha1",
    Str,
    null,
    "sha1 of the file's content, then its size and modification time when hashed, to match SumatraPDF Web files",
  )
    .ver("3.7")
    .internal()
    .omitFromDocs(),
  compactArray(
    "TocState",
    Int,
    null,
    "tocState is an array of ids for ToC items that have been toggled by " +
      "the user (i.e. aren't in their default expansion state). - " +
      "Note: We intentionally track toggle state as opposed to expansion state " +
      "so that only a diff has to be saved instead of all states for the whole " +
      "tree (which can be quite large) (internal)",
  ).doc("Saved expansion state of the document's bookmarks."),
  field(
    "Thumbnail",
    { name: "", ctype: "Pixmap *" },
    "NULL",
    "thumbnails are saved as PNG files in sumatrapdfcache directory",
  ).notSaved(),
  field("Index", Int, 0, "temporary value needed for FileHistory::cmpOpenCount").notSaved(),
  field("Himl", { name: "", ctype: "HIMAGELIST" }, "NULL", "image list holding the file's shell icon").notSaved(),
  field("IconIdx", Int, -1, "index of the file's shell icon in Himl, -1 if not loaded yet").notSaved(),
];

// Keep the frequently repeated FileState instances compact: pointers and
// strings first, followed by scalar values and finally the bools.
const fileStateLayout = [
  "Favorites",
  "EBookUI",
  "TocState",
  "Thumbnail",
  "Himl",
  "FilePath",
  "DocTitle",
  "DocAuthor",
  "DecryptionKey",
  "SidebarView",
  "DisplayMode",
  "Zoom",
  "BgCol",
  "TabCol",
  "LayerStates",
  "MeasurementUnit",
  "Measurements",
  "ContentSha1",
  "MeasurementScale",
  "OpenCount",
  "LastClosedTime",
  "PageNo",
  "PageCount",
  "FlatPageNo",
  "Rotation",
  "Brightness",
  "Contrast",
  "WindowState",
  "SidebarDx",
  "Index",
  "IconIdx",
  "SplitView",
  "ScrollPos",
  "WindowPos",
  "IsPinned",
  "IsMissing",
  "UseDefaultState",
  "ShowToc",
  "DisplayR2L",
  "UniformPageWidth",
  "TrimEmptyMargins",
  "UserCrop",
  "FreePan",
  "FacingStepOne",
  "Mirror",
  "ReadingAutoScrollSpeed",
  "ReadColumns",
  "TrimTopBottom",
  "TrimHeadersFooters",
  "TrimTop",
  "TrimBottom",
  "Columns",
  "AutomaticColumns",
];
fileState.sort((a, b) => fileStateLayout.indexOf(a.Name) - fileStateLayout.indexOf(b.Name));

const tabState: Field[] = [
  field("FilePath", Str, null, "path of the document"),
  field("TabName", Str, null, "custom name for this tab, set with Rename Tab").ver("3.7"),
  field("DisplayMode", Str, "automatic", "layout of pages in this tab").enum(kDisplayModes),
  field("PageNo", Str, "1", "Last page read, or bm:<bookmark> for a location in a book with chapters."),
  field("Zoom", Str, "fit page", "Saved zoom. " + zoomValues),
  field("Rotation", Int, 0, "how far pages have been rotated as a multiple of 90 degrees"),
  field("SplitView", Str, null, "layout and position of the second view of this document").ver("3.7"),
  compactStruct("ScrollPos", scrollPos, "Horizontal and vertical position on the page in document units.").structName(
    "PointF",
  ),
  field("ShowToc", Bool, true, "if true, the table of contents was shown when the document was closed"),
  field(
    "SidebarView",
    Str,
    null,
    "what the sidebar's top panel showed: bookmarks, thumbnails, favorites, signatures or layers",
  )
    .enum(sidebarViews)
    .emptyMeans("bookmarks")
    .ver("3.7"),
  compactArray("TocState", Int, null, "which table of contents items were expanded (see FileStates -> TocState)"),
  ...stripGroupFields,
  field("Columns", Int, 0, "number of pages shown side by side (see FileStates -> Columns)").ver("3.7"),
  field(
    "AutomaticColumns",
    Bool,
    false,
    "if true, the number of columns follows the window and zoom (see FileStates -> AutomaticColumns)",
  ).ver("3.7"),
];

const sessionData: Field[] = [
  array(
    "TabStates",
    tabState,
    "a subset of FileState required for restoring the state of a single tab " +
      "(required for handling documents being opened twice)",
  ).doc("Saved view for each tab in this window."),
  field("TabIndex", Int, 1, "index of the currently selected tab (1-based)"),
  field(
    "WindowState",
    Int,
    0,
    "Saved window state. 0 means unset, 1 normal, 2 maximized, 3 fullscreen and 4 minimized.",
  ),
  compactStruct(
    "WindowPos",
    windowPos,
    "Saved window position and size in screen pixels. The window can be on any monitor.",
  ).structName("Rect"),
  field("SidebarDx", Int, 0, "Saved sidebar width in screen pixels. A value of 0 uses the default width."),
  field(
    "VirtualDesktopId",
    Str,
    null,
    "GUID of the virtual desktop the window was on; the window is restored there (Windows 10+)",
  ),
];

const globalPrefs: Field[] = [
  comment(""),
  emptyLine(),

  field(
    "DefaultDisplayMode",
    Str,
    "automatic",
    "how pages are laid out by default. The string is the persisted form of " +
      "DefaultDisplayModeEnum, so it's parsed after deserialization and written back " +
      "before serialization",
  )
    .enum(kDefaultDisplayModes)
    .doc(
      "Default page layout. With page aspect, the first page of a PDF, XPS, DjVu, PostScript, DVI, " +
        "CAJ or OFD file sets the layout and zoom. Landscape uses single page and fit page. Portrait " +
        "or square uses continuous and fit width. Saved views take precedence.",
    ),
  field("DefaultZoom", Str, "fit page", "Default zoom for documents. " + zoomValues),
  field(
    "DefaultFacingStepOne",
    Bool,
    false,
    "If true, Next Page and Previous Page move by one page even when several pages appear side by " +
      "side. Applies to documents without a saved view.",
  ).ver("3.7"),
  field(
    "DisableJavaScript",
    Bool,
    false,
    "if true, JavaScript in PDF documents is disabled (e.g. form-field calculations won't run)",
  ).ver("3.7"),
  field(
    "AllowExternalImages",
    Bool,
    false,
    "if true, a PDF may load an image stored in a separate file referenced by name (an external " +
      "image stream); the file must sit next to the PDF. Off by default for security (matches Acrobat)",
  ).ver("3.7"),
  field(
    "EnableTeXEnhancements",
    Bool,
    false,
    "if true, show the SyncTeX inverse search command line in Settings -> Settings..., so a " +
      "double-click in the document can jump to the matching line in a LaTeX editor",
  ),
  field(
    "EscToExit",
    Bool,
    false,
    "If true, Esc closes the current window when there is nothing to cancel. In presentation or " +
      "fullscreen mode, Esc leaves that mode first.",
  ),
  field("FullPathInTitle", Bool, false, "show the full file path in tabs and the window title").ver("3.0"),
  field(
    "UseDocumentTitle",
    Bool,
    false,
    "prefer the document title from metadata in tabs and window titles, falling back to the file name or path",
  ).ver("3.7"),
  field(
    "DdeNotifyServer",
    Str,
    null,
    "DDE server of an application to tell about text you select and pages you click, with TextSelected and PageClicked DDE commands. Empty: none",
  ).ver("3.7"),
  field("DdeNotifyTopic", Str, "control", "DDE topic of DdeNotifyServer").ver("3.7"),
  field("InverseSearchCmdLine", Str, null, "pattern used to launch the LaTeX editor when doing inverse search"),
  field(
    "LazyLoading",
    Bool,
    false,
    "if true, restoring a session delays loading each document, and any access to its file, until its tab is selected",
  ).ver("3.6"),
  field(
    "MainWindowBackground",
    Color,
    rgba(0xff, 0xf2, 0x00, 0x80),
    "background color of the area around the document, traditionally yellow. Only applies to the " +
      'Light theme; the default #80fff200 is a marker meaning "use the theme\'s color", so setting ' +
      "any other value also colorizes the toolbar and sidebars",
  ),
  field("NoHomeTab", Bool, false, "If true, omit the Home tab from the tab bar."),
  field(
    "NoCaj2pdfConverterDownload",
    Bool,
    false,
    "if true, doesn't offer to download the caj2pdf converter. CAJ files open only if it's already downloaded",
  ),
  field(
    "HomePageSortBy",
    Str,
    "opened",
    "Sort the home page by when you last opened each file (opened), when you last closed it (closed), " +
      "or how often you open it, giving more weight to recent opens (frequency).",
  )
    .enum(["opened", "closed", "frequency"])
    .ver("3.7"),
  field(
    "HomePageViewMode",
    Str,
    "thumbnails",
    "Show the document history as a grid of page previews (thumbnails) or one row per file (list).",
  )
    .enum(["thumbnails", "list"])
    .ver("3.7"),
  field(
    "ThumbnailsType",
    Str,
    "full",
    "New installations use full. Upgrades keep legacy unless a preview type was already chosen. legacy crops the top of the first page to 212 by 150 pixels. full fits the " +
      "first page into 150 by 212 pixels. lastread fits the last page viewed and updates it when you " +
      "close the document. Changing this setting rebuilds previews for available files in the " +
      "background.",
  )
    .enum(["legacy", "full", "lastread"])
    .ver("3.7"),
  field(
    "ThumbnailCacheDir",
    Str,
    null,
    "directory for the home page thumbnails. Empty uses sumatrapdfcache in the directory of the " +
      "settings file. A relative path is relative to that directory. Clearing the cache deletes " +
      "only thumbnail files from it",
  ).ver("3.7"),
  field(
    "FilePicker",
    Str,
    "os",
    "Choose os for the system file picker or sumatrapdf for Navigate Files in Folder. You can also " +
      "switch with Settings > SumatraPDF File Picker.",
  )
    .enum(["os", "sumatrapdf"])
    .ver("3.7"),
  field(
    "PrinterUI",
    Str,
    "auto",
    "which dialog Print (Ctrl+P) opens: auto (the Windows 11 dialog with print " +
      "preview where it's available, the classic one everywhere else), modern (the Windows 11 " +
      "dialog), or classic (the classic dialog, whose Preferences button opens the printer " +
      "driver's own property sheet). modern falls back to the classic dialog when Windows " +
      "can't show the modern one",
  )
    .enum(["auto", "modern", "classic"])
    .ver("3.7"),
  field(
    "ReloadModifiedDocuments",
    Bool,
    true,
    "If true, automatically reload an open document when its file changes on disk.",
  ).ver("2.5"),
  field(
    "ShowSignatureStatus",
    Bool,
    true,
    "if true, opening a digitally signed PDF shows whether its signatures are valid",
  ).ver("3.7"),
  compactArray(
    "OfdTrustedCertificates",
    Str,
    null,
    "certificate files (DER or PEM) trusted as roots for OFD signatures",
  )
    .ver("3.7")
    .doc(
      "paths of certificate files (DER or PEM) trusted as roots when checking OFD signatures, in addition to " +
        "the Windows trusted root store (paths containing spaces must be quoted)",
    ),
  field(
    "TemporaryFileShowNotification",
    Bool,
    true,
    "if true, opening a file from a temporary folder (e.g. an Outlook attachment) shows a notification " +
      "offering to copy it to a permanent folder. Closing that notification sets this to false",
  ).ver("3.7"),
  field(
    "TemporaryFileDestDir",
    Str,
    null,
    "folder that files from a temporary folder are copied to. When empty or not a folder, " +
      "Copy Temporary File to Permanent Folder asks for one and remembers it here",
  ).ver("3.7"),
  field(
    "DownloadDirectory",
    Str,
    null,
    "folder that Open from URL... saves downloaded files to. When empty, the dialog offers the Downloads folder " +
      "and remembers the folder used here",
  ).ver("3.7"),
  field(
    "TemporaryFileAutoMove",
    Bool,
    true,
    "if true and TemporaryFileDestDir is set, a file from a temporary folder is copied there " +
      "when it opens, and opened from there",
  ).ver("3.7"),
  field(
    "RememberOpenedFiles",
    Bool,
    true,
    "If true, keep a history of opened documents. Required to save the session. " +
      "RememberStatePerDocument controls whether the history includes each document's view settings.",
  ),
  field(
    "RememberStatePerDocument",
    Bool,
    true,
    "If true, save each document's page, zoom, layout and other view settings in FileStates. Turning " +
      "this off keeps the file history, favorites and per-document ebook preferences when " +
      "RememberOpenedFiles is enabled.",
  ),
  field(
    "RestoreSession",
    Bool,
    true,
    "If true, reopen the windows and tabs saved in SessionData at startup. With UseTabs = false, " +
      "SumatraPDF restores the previous session only when you start it without opening a file. " +
      "Saving a session requires RememberOpenedFiles.",
  ),
  field(
    "KeepMissingSessionTabs",
    Bool,
    true,
    "if true, a document of the restored session that no longer exists keeps its tab, which shows " +
      "that the file is missing; if false, its tab is dropped at startup. A file in a temporary folder " +
      "(e.g. an Outlook attachment, deleted when Outlook closes) loses its tab either way",
  ).ver("3.7"),
  field(
    "ReuseInstance",
    Bool,
    true,
    "if true, open documents in the already running SumatraPDF instead of starting a new one",
  ),
  field(
    "OpenOnOtherDesktop",
    Str,
    "switch",
    "what happens when opening a document already open, or reusing a window, on another virtual " +
      "desktop: switch switches to that desktop, move pulls the window onto the current desktop, " +
      "copy opens the document again on the current desktop. a new window always opens on the " +
      "current desktop (Windows 10+)",
  )
    .enum(["switch", "move", "copy"])
    .ver("3.7"),
  field(
    "ShowMenubar",
    Bool,
    false,
    "show the menu bar with or without tabs. F9 toggles it. Fullscreen has its own setting",
  ).ver("2.5"),
  field("ShowPageNumberInTabs", Bool, false, "if true, show the current page as n/N after the file name on tabs").ver(
    "3.7",
  ),
  field(
    "ShowHomePageReadingProgress",
    Bool,
    true,
    "if true, show reading progress on home page thumbnails and list rows. Ebooks show chapter and page " +
      "when ShowChaptersInEbooks is enabled or whole-book pagination is unavailable",
  ).ver("3.7"),
  field(
    "ShowChaptersInEbooks",
    Bool,
    false,
    "if true, a document with chapters (EPUB, MOBI) shows the current place as a chapter and a page " +
      "within that chapter, in the toolbar, Go to Page and the page-info tip. if false, those show one " +
      "page number for the whole document. the saved position stays a chapter bookmark either way, and " +
      "next / previous page still cross chapters",
  ).ver("3.7"),
  field("ShowTips", Bool, true, "if true, show tips on the home page").ver("3.7"),
  field(
    "CustomColors",
    Str,
    null,
    "up to 13 custom colors for the background color picker, separated by space (e.g. '#ff0000 #00ff00 #0000ff')",
  )
    .internal()
    .ver("3.7"),
  field(
    "ShowToolbar",
    Bool,
    true,
    "legacy bool for toolbar, only read from a settings file without Toolbar (internal; use Toolbar instead)",
  ).internal(),
  field(
    "Toolbar",
    Str,
    "show",
    "toolbar mode: show (pinned), hide (no toolbar), overlay (toolbar floats over " +
      "the page, sized to its natural width and centered, only shown when the mouse is near it)",
  )
    .enum(kToolbarModes)
    .ver("3.7"),
  field("ToolbarPosition", Str, "top", "Position of the pinned or floating toolbar.")
    .enum(["top", "bottom"])
    .ver("3.7"),
  field(
    "PageInfoLocation",
    Str,
    "notification",
    "where Toggle Page Info (i) shows the page information: notification, a tip over the document; " +
      "bottom, a bar below the document with more about the file and the page; " +
      "bottom-overlay, the same bar drawn over the bottom of the document",
  )
    .enum(["notification", "bottom", "bottom-overlay"])
    .ver("3.7"),
  field(
    "ReadingProgressBarDy",
    Float,
    0,
    "height in points of a thin bar along the bottom of the document that shows how far into it the " +
      "current page is; 0 or less means no bar",
  ).ver("3.7"),
  field(
    "FindHistoryPerTab",
    Bool,
    false,
    "if true, each tab has its own list of the last 10 searches. By default all tabs and windows " +
      "share this list. Search history is never saved to disk",
  ).ver("3.7"),
  field(
    "SearchUI",
    Str,
    "compact",
    "Open Find in a compact bar (compact), a floating window with results (floating) or a docked results panel (sidebar). Each tab remembers its own choice.",
  )
    .enum(["compact", "floating", "sidebar"])
    .ver("3.7"),
  field(
    "ShowSidebarBottom",
    Bool,
    false,
    "If true, show the bottom sidebar panel. SidebarBottomView selects its contents.",
  ).ver("3.7"),
  field(
    "SidebarBottomView",
    Str,
    "favorites",
    "what the sidebar's bottom panel shows: favorites (the default), bookmarks or thumbnails",
  )
    .enum(["favorites", "bookmarks", "thumbnails"])
    .ver("3.7"),
  field(
    "ShowSidebarMiddle",
    Bool,
    false,
    "if true, and the sidebar's top and bottom panels are visible, show a middle panel between them " +
      "with the view neither of them shows",
  ).ver("3.7"),
  field(
    "FavoritesOrder",
    Str,
    "page",
    "Sort favorites within each file by page number (page) or alphabetically by name or page label (name). " +
      "Moving a favorite in Edit Favorites switches to manual order and adds new favorites at the end.",
  )
    .enum(["page", "name", "manual"])
    .ver("3.7"),
  field("ShowToc", Bool, true, "if true, show the table of contents (Bookmarks) sidebar when the document has one"),
  field(
    "AlwaysShowSidebar",
    Bool,
    false,
    "if true, every document with bookmarks opens with the Bookmarks sidebar, " +
      "even one that was closed with it hidden",
  ).ver("3.7"),
  field(
    "ShowThumbnailsIfNoToc",
    Bool,
    false,
    "if true, a document without bookmarks (and with more than one page) opens with " +
      "the sidebar showing page thumbnails",
  ).ver("3.7"),
  field(
    "SidebarOnOppositeSide",
    Bool,
    false,
    "if true, move the sidebar to the opposite side of the window. " +
      "The default is left for left-to-right languages and right for right-to-left languages.",
  ).ver("3.7"),
  field(
    "SidebarAutoHide",
    Bool,
    false,
    "If true, the sidebar slides over the document when the pointer reaches the window edge and " +
      "hides when the pointer leaves the sidebar.",
  ).ver("3.7"),
  field(
    "SidebarWindowSize",
    Str,
    "keep",
    "what showing / hiding the bookmarks / favorites sidebar does to the window: keep " +
      "(the window keeps its size and position, the document area shrinks), or grow (the window " +
      "grows by the sidebar width where the document can't spare it, and shrinks back on hide)",
  )
    .enum(["keep", "grow"])
    .ver("3.7"),
  field("ShowLinks", Bool, false, "if true, draw a blue border around links in the document").ver("3.6"),
  field(
    "ShowDocumentErrors",
    Bool,
    true,
    "If true, show a notification when a document opens with errors. Show Errors remains available " +
      "in the context menu either way.",
  ).ver("3.7"),
  field(
    "HighlightFormFields",
    Bool,
    true,
    "if true, highlight empty fillable PDF form fields in pale blue so they are easy to find",
  ).ver("3.7"),
  field(
    "ClickEdgeToTurnPage",
    Bool,
    false,
    "if true, a click (not a drag) on the left fifth of the page area goes to " +
      "the previous page and a click on the right fifth goes to the next page " +
      "(reversed in manga / right-to-left mode). Links, annotations and " +
      "presentation-mode clicks are unchanged",
  ).ver("3.7"),
  field(
    "DisableLinks",
    Bool,
    false,
    "if true, document links are ignored so you can select and read " +
      "(useful for drawings with many links); if false, clicking a link follows it",
  ).ver("3.7"),
  field(
    "MouseMode",
    Str,
    "default",
    "what dragging with the left mouse button does. default: selects text over text, pans " +
      "elsewhere. select: selects text everywhere. hand: pans everywhere. zoom: zooms to " +
      "the dragged rectangle, a click zooms in, Ctrl + click zooms out. In every mode " +
      "Shift + left drag and right drag pan and Ctrl + left drag selects a rectangle. " +
      "CmdSetMouseMode changes it (zoom only until SumatraPDF is closed)",
  )
    .enum(["default", "select", "hand", "zoom"])
    .ver("3.7"),
  field(
    "ExplorerQuickLook",
    Bool,
    false,
    "if true, Space in File Explorer (or on the desktop) previews the selected " +
      "file in a popup window, like macOS Quick Look. Esc or Space closes it; " +
      "Left / Right open the previous / next file in the folder. Starts a small " +
      "background helper at logon so it works even when SumatraPDF is not open",
  ).ver("3.7"),
  field(
    "RememberViewOffsetOnPageTurn",
    Bool,
    false,
    "if true, next/previous page keeps the same view position on the page " +
      "instead of jumping to the top (useful when zoomed in on similarly sized pages)",
  ).ver("3.7"),
  field(
    "PreviousPageAtBottom",
    Bool,
    false,
    "if true, Previous Page opens the previous page or spread at the bottom in single page, facing and book views. " +
      "RememberViewOffsetOnPageTurn takes precedence",
  ).ver("3.7"),
  field(
    "MouseWheelTurnsPage",
    Bool,
    false,
    "if true, one mouse-wheel notch goes to the next / previous page instead of scrolling; " +
      "combine with RememberViewOffsetOnPageTurn to read zoomed-in pages without touching the keyboard. " +
      "Alt + wheel still scrolls, Shift + wheel scrolls horizontally and Ctrl + wheel zooms",
  ).ver("3.7"),
  field(
    "InvertMouseWheel",
    Bool,
    false,
    "if true, the mouse wheel scrolls (and turns pages) the other way, as natural scrolling does; " +
      "Ctrl + wheel zoom is unchanged",
  ).ver("3.7"),
  field(
    "ScrollEdgeTurnsPage",
    Bool,
    true,
    "if true, in single page / facing / book view, scrolling past the top or bottom of a " +
      "zoomed-in page goes to the previous / next page; if false, scrolling stops at the edge " +
      "and the page is changed only by the keyboard, toolbar or scrollbar. A page that fits the " +
      "window has nothing to scroll, so a wheel notch turns it either way",
  ).ver("3.7"),
  field(
    "ShowDocumentFocusIndicator",
    Bool,
    false,
    "if true, draw a focus ring around the document when it has keyboard focus (Tab to the page area)",
  ).ver("3.7"),
  field(
    "ShowAnnotationWindowOnOpen",
    Bool,
    false,
    "if true, open the Find Annotation window when opening a PDF that has annotations to list",
  ).ver("3.7"),
  field(
    "ShowFileNavigateHint",
    Bool,
    true,
    "if true, show a hint at the end of a file with the shortcut to open the next file in the folder. Click the file name to open it directly. Closing the hint sets it to false",
  ).ver("3.7"),
  field(
    "ShowAnnotationAuthorInTooltip",
    Bool,
    false,
    'if true, show the author at the bottom of an annotation tooltip as "Author: <author>"',
  ).ver("3.7"),
  field(
    "ShowTocPageNumbers",
    Bool,
    true,
    "if true, show page numbers (labels) right-aligned on bookmark / table-of-contents entries",
  ).ver("3.7"),
  field(
    "TocWrapText",
    Bool,
    false,
    "if true, long bookmark / table-of-contents entries wrap to the sidebar's width instead of being cut off",
  ).ver("3.7"),
  field(
    "AutoGenerateTOC",
    Bool,
    false,
    "if true, a PDF without an outline gets a table of contents built from numbered headings in its text, and an EPUB without one from the headings of its chapters (Generate Table of Contents command does it on demand)",
  ).ver("3.7"),
  field(
    "ShowStartPage",
    Bool,
    true,
    "If true, show the document history on the home page when RememberOpenedFiles is enabled. " +
      "HomePageViewMode controls the layout and HomePageSortBy controls the order.",
  ),
  field("DisableCrashReports", Bool, false, "keep crash reports local and disable automatic diagnostic uploads").ver(
    "3.7",
  ),
  field(
    "SidebarDx",
    Int,
    0,
    "Last width of the sidebar in screen pixels. A value of 0 uses the default width.",
  ).internal(),
  field(
    "Scrollbars",
    Str,
    "windows",
    "scrollbar mode: windows (standard Windows scrollbar), smart (overlay scrollbar with auto-hide), overlay (always visible overlay scrollbar), hidden (no scrollbars)",
  )
    .enum(["windows", "smart", "overlay", "hidden"])
    .ver("3.7"),
  field("ScrollbarInSinglePage", Bool, false, "if true, show a scrollbar in single page mode as well").ver("3.6"),
  field(
    "SmoothScroll",
    Bool,
    true,
    "if true, smooth mouse-wheel and arrow-key scrolling (exponential chase of the target; continuous input stays fluid)",
  ).ver("3.6"),
  field(
    "MiddleClickScrollAcceleration",
    Float,
    0,
    "middle-click auto-scroll acceleration from 0 to 10. Use 0 for linear scrolling, 2.5 for moderate acceleration or 8 for fast scrolling. The speed multiplier doubles this many times per canvas width or height, up to 16x.",
  ).ver("3.7"),
  field(
    "ScrollLineAmount",
    Int,
    16,
    "distance, in screen pixels at 96 DPI, scrolled by an arrow-key press or one mouse-wheel line; values below 1 use 16",
  ).ver("3.7"),
  field(
    "SaveMemory",
    Int,
    50,
    "how hard to free unused page and image caches to save RAM (0 to 100). 0 keeps them until an allocation fails; 100 drops them as soon as a page is off-screen",
  ).ver("3.7"),
  field(
    "PaddingAfterLastPage",
    Bool,
    false,
    "if true, continuous view has extra scroll room after the last page so you can scroll the end of the document to the top of the window",
  ).ver("3.7"),
  field(
    "ContinuousScrollFollowsRotation",
    Bool,
    false,
    "if true, continuous view stacks the next page where the bottom of a rotated page points: left after Rotate Right, right after Rotate Left, up after a half turn. Off, the next page stays below",
  ).ver("3.7"),
  field(
    "IgnoreDestinationZoom",
    Bool,
    false,
    "If true, following a bookmark or internal link keeps the current zoom while moving to the " +
      "specified page and position.",
  ).ver("3.7"),
  field(
    "HighlightLinkDestination",
    Bool,
    false,
    "if true, following an internal link or bookmark flashes a highlight at the " +
      "destination so you can see where you landed (a bibliography entry, figure, " +
      "or named destination). The color and fade match ForwardSearch. Off when the " +
      "destination is only a page with no position",
  ).ver("3.7"),
  field(
    "FlashFindMatch",
    Int,
    1,
    "Number of times Find Next or Find Previous flashes a ring around the match, from 0 to 10. Set " +
      "to 0 to disable the flash. The ring uses ForwardSearch.HighlightColor.",
  ).ver("3.7"),
  field(
    "CitationHoverDelay",
    Int,
    -1,
    "How long to hover over an internal link before seeing a preview of its destination, in " +
      "milliseconds. Use a negative value to disable previews or 300 for a short delay.",
  ).ver("3.7"),
  field(
    "CitationHoverMaxWidth",
    Int,
    0,
    "Maximum width of citation previews in DPI-scaled pixels (64 to 8192). Use 0 for automatic sizing.",
  ).ver("3.7"),
  field(
    "CitationHoverMaxHeight",
    Int,
    0,
    "Maximum height of citation previews in DPI-scaled pixels (64 to 8192). Use 0 for automatic sizing.",
  ).ver("3.7"),
  field(
    "OfficeUseExternalConverter",
    Bool,
    false,
    "on Windows, allow Office automation to open DOC, WPS, PPT and DPS files and to preserve slide layout when opening PPTX files. Uses installed Microsoft Office or WPS Office. PPTX still opens with MuPDF if conversion is unavailable.",
  ).ver("3.7"),
  field(
    "OcrEngine",
    Str,
    "auto",
    "OCR engine for pages, rectangular selections and searchable PDF copies. Auto uses the system engine when it supports the requested language, and Tesseract otherwise. Windows and mac require their respective platforms. RapidOCR and PaddleOCR use an installed Python environment.",
  )
    .enum(["auto", "tesseract", "windows", "mac", "rapidocr", "paddleocr"])
    .ver("3.7"),
  field(
    "OcrLanguage",
    Str,
    "eng",
    "default language for OCR on pages, rectangular selections, Find and searchable PDF copies. Choose an installed language from the OCR language picker or enter a code. Join codes with + for engines that support multiple languages.",
  ).ver("3.7"),
  field(
    "ReadAloudVoiceId",
    Str,
    null,
    "Voice identifier for Read Aloud, saved when you select a voice from the menu. Leave empty for " +
      "the system default.",
  ).ver("3.7"),
  field(
    "ReadAloudSpeed",
    Float,
    1,
    "Read Aloud playback speed from 0.5 to 3.5 times normal speed. Use 1 for normal speed.",
  ).ver("3.7"),
  field(
    "ReadAloudUseEpubNarration",
    Bool,
    true,
    "on Windows, use an EPUB book's recorded narration when available. Set to false to use text-to-speech for the whole book. Reading a selection always uses text-to-speech.",
  ).ver("3.7"),
  field(
    "ReadAloudSentenceColor",
    Color,
    "#3b82f6",
    "color of the line Read Aloud draws under the sentence being read (beside it in vertical text)",
  ).ver("3.7"),
  field(
    "ReadAloudWordColor",
    Color,
    "#f59e0b",
    "color of the line Read Aloud draws under the word being read (beside it in vertical text)",
  ).ver("3.7"),
  field(
    "ReadingAutoScrollSpeed",
    Float,
    40,
    "pixels per second for Automatically Scroll (View menu / Ctrl+Shift+H). 1 to 320; also changed from the auto-scroll bar and the arrow keys while scrolling",
  ).ver("3.7"),
  field(
    "ReadingAutoScrollMinutes",
    Float,
    0,
    "Automatically Scroll pauses after scrolling this many minutes; 0 scrolls until the end of the document",
  ).ver("3.7"),
  struct(
    "ReadingBar",
    readingBar,
    "reading bar (View menu): a horizontal band on the page to keep your place. Highlight fills the band; Invert dims everything else",
  ).ver("3.7"),
  field(
    "FastScrollOverScrollbar",
    Bool,
    false,
    "if true, mouse wheel scrolling is faster when mouse is over a scrollbar",
  ).ver("3.6"),
  field(
    "PreventSleepInFullscreen",
    Bool,
    true,
    "if true, prevents the screen from turning off when in fullscreen or presentation mode",
  ),
  field(
    "TypePageNumber",
    Bool,
    false,
    "If true, type a page number and press Enter to go to that page without pressing G first. " +
      "The first digit goes into the toolbar's page box or the Go To Page dialog. " +
      "With ShowChaptersInEbooks enabled, type the chapter number first.",
  ).ver("3.7"),
  field(
    "TabWidth",
    Int,
    300,
    "Maximum width of a horizontal tab in pixels at 100% display scaling. The minimum setting is 60. " +
      "Use VerticalTabsWidth for vertical tabs.",
  ),
  field(
    "TabsEqualWidth",
    Bool,
    true,
    "If true, horizontal tabs have equal widths. If false, each tab fits its file name up to " + "TabWidth.",
  ).ver("3.7"),
  field(
    "TabActiveIndicator",
    Bool,
    false,
    "Show a thin line along the top of the active tab, or along its leading edge for vertical tabs.",
  ).ver("3.7"),
  field(
    "TabAlwaysShowCloseOnHover",
    Bool,
    false,
    "By default, hovering over an inactive tab shows its close button only if the tab is wider than " +
      "64 pixels at 100% display scaling. Set this to true to show it on hover even on narrow tabs.",
  ).ver("3.7"),
  field("VerticalTabs", Bool, false, "show tabs in a scrollable column beside the document").ver("3.7"),
  field(
    "VerticalTabsWidth",
    Int,
    220,
    "width of the vertical tab column in pixels at 100% display scaling (120 to 600)",
  ).ver("3.7"),
  // Built-in names must stay in sync with themesTxt in src/shared/Theme.cpp (plus System)
  field(
    "Theme",
    Str,
    "Light",
    "Choose a custom theme from Themes or a built-in theme. System follows the operating system's light " +
      "or dark appearance using LastLightTheme and LastDarkTheme. Built-in themes include Light, Dark, " +
      "Light Warm, Dark from 3.5, Charcoal, Solarized Light, " +
      "Solarized Dark, Dracula, Nebula, Greeny, Choco, Purpy, One Dark, Monokai, Nord, " +
      "GitHub Dark, Catppuccin Mocha, Tokyo Night, Gruvbox, Night Owl, Ayu and Palenight.",
  ).ver("3.5"),
  field(
    "HelpTheme",
    Str,
    "app",
    "color theme of the in-app manual (F1): app (follow the app's theme), light or dark. " +
      "The switch in the manual's top-right corner changes it",
  )
    .enum(["app", "light", "dark"])
    .ver("3.7"),
  // remembered by the light/dark toggle and System theme; not user-facing knobs
  field("LastLightTheme", Str, "", "the light theme the light/dark toggle and the System theme switch to")
    .internal()
    .ver("3.7"),
  field("LastDarkTheme", Str, "", "the dark theme the light/dark toggle and the System theme switch to")
    .internal()
    .ver("3.7"),
  // Full text is shown in Advanced Settings and Advanced-options-settings.md
  // (do not use a short .doc() here — that would replace this description).
  field(
    "DocumentColorsFollowTheme",
    Str,
    "off",
    "Use off to keep the document's colors, smart to recolor text and backgrounds while preserving " +
      "images, or legacy to recolor images too. Custom FixedPageUI text and background colors take " +
      "precedence over theme colors. Invert Colors (Shift+I) swaps the page colors for the current " +
      "session.",
  )
    .enum(["off", "smart", "legacy"])
    .ver("3.7"),
  field(
    "TocDy",
    Int,
    0,
    "Height of the top sidebar panel in screen pixels when both top and bottom panels are visible.",
  ).internal(),
  field(
    "SidebarMiddleDy",
    Int,
    0,
    "if the sidebar's middle panel is visible, this is its height, in screen pixels",
  ).internal(),
  field(
    "ToolbarCustomLayout",
    Str,
    "",
    "the toolbar's built-in buttons, in the order you want them, e.g. " +
      "CmdOpenFile CmdPrint PageInfo | CmdFindFirst. Leave a button out to hide it. " +
      "| is a separator and PageInfo is the page number box. Empty (the default) means " +
      "the standard layout. Buttons you added yourself (see Shortcuts) still come last",
  ).ver("3.7"),
  field(
    "ToolbarSize",
    Int,
    18,
    "Toolbar icon size in pixels at 100% display scaling, from 8 to 64. Use 0 for the default of 18.",
  ).ver("3.4"),
  field(
    "TreeFontName",
    Str,
    "automatic",
    "font name for bookmarks and favorites tree views. automatic means Windows default",
  ),
  // font sizes are used as-is at every dpi (see GetAppMenuFontSizeForDpi):
  // a user who picks a size wants that size, not a scaled one
  field(
    "TreeFontSize",
    Int,
    0,
    "font size for bookmarks and favorites tree views, in pixels; 0 means UIFontSize, else the Windows " +
      "default. Not scaled by the display scaling",
  ).ver("3.3"),
  field(
    "UIFontSize",
    Int,
    0,
    "font size of the main window's text (menu bar, tabs, toolbar, sidebar, find bar and notifications), " +
      "in pixels; 0 means the Windows default. Drop-down menus and dialogs keep their own size. " +
      "Not scaled by the display scaling",
  ).ver("3.6"),
  field(
    "DisableAntiAlias",
    Bool,
    false,
    "if true, render MuPDF-based documents (PDF, XPS, DjVu, EPUB etc.) without anti-aliasing, " +
      "giving sharper but jagged edges",
  ).ver("3.6"),
  field(
    "EngineeringDrawingEnhance",
    Str,
    "off",
    "CAD/engineering PDF line rendering: off, auto (enhance if a CAD drawing is detected) or on",
  )
    .enum(["off", "auto", "on"])
    .ver("3.7"),
  field(
    "ShowLineWeights",
    Bool,
    true,
    "if false, lines in documents are drawn one pixel wide, whatever their width, like Acrobat's " +
      "Line Weights turned off. Only on screen. Toggle with CmdToggleLineWeights",
  ).ver("3.7"),
  field(
    "LineWeightLevel",
    Int,
    10,
    "on-screen stroke width when ShowLineWeights is true. 1 turns off ShowLineWeights for one-pixel lines, 10 keeps the original " +
      "widths and 2 to 9 blend the two. Printing and export keep the original widths",
  ).ver("3.7"),
  field(
    "DisableAutoLinks",
    Bool,
    false,
    "if true, disables auto-linking of URLs and email addresses found in PDF text",
  ).ver("3.7"),
  field(
    "UseSysColors",
    Bool,
    false,
    "On Windows, refresh document colors when the system colors change. Set page colors with " +
      "FixedPageUI.TextColor, FixedPageUI.BackgroundColor or DocumentColorsFollowTheme.",
  ),
  field("UseTabs", Bool, true, "if true, documents are opened in tabs instead of new windows").ver("3.0"),
  field(
    "ShowCaption",
    Bool,
    true,
    "show the caption; when hidden, hover at the top to reveal it. Toggle with Shift+F8",
  ).ver("3.7"),
  field(
    "SelectionToolbar",
    Bool,
    true,
    "if true, a small floating toolbar with selection actions (copy, read aloud, highlight etc.) pops up after selecting text. Set to false to disable it",
  ).ver("3.7"),
  field(
    "SelectionToolbarLayout",
    Str,
    "",
    "which built-in buttons the selection toolbar has and in what order, e.g. " +
      "CmdCopySelection | CmdCreateAnnotHighlight. | or Separator inserts a separator. Leave a button " +
      "out to hide it. Empty (the default) is the standard set. Use | alone for no built-in buttons. SelectionHandlers with " +
      "SelectToolbarNameOrSvg still come last",
  ).ver("3.7"),
  field(
    "TabsMru",
    Bool,
    false,
    "If true, Ctrl+Tab and Ctrl+Shift+Tab list tabs in most recently used order. CtrlTabSimple " +
      "bypasses the switcher and uses tab order.",
  ).ver("3.7"),
  field(
    "CtrlTabSimple",
    Bool,
    false,
    "if true, Ctrl+Tab and Ctrl+Shift+Tab immediately switch to the next / previous tab in tab-strip order " +
      "(the behavior before version 3.6) instead of showing the tab switcher",
  ).ver("3.7"),
  compactArray(
    "ZoomLevels",
    Float,
    "",
    "Space-separated zoom percentages for Zoom In and Zoom Out, from 8.33 to 1000000. Leave empty " +
      "for the built-in steps. Adding a value above 6400 raises the maximum zoom to the largest value " +
      "listed.",
  ),
  compactArray("ZoomLevelsCmdIds", Int, "", "command id assigned to each entry of ZoomLevels").notSaved(),
  field(
    "ZoomIncrement",
    Float,
    0,
    "Percentage of the current zoom added by Zoom In. Zoom Out reverses that change. Set to 0 or " +
      "less to step through ZoomLevels. For mouse wheel zoom, see ZoomWheelIncrement.",
  ),
  field(
    "ZoomWheelIncrement",
    Float,
    0,
    "how much one mouse wheel notch (with Ctrl or the right button held) changes the zoom, " +
      "as a percentage of the current zoom level, e.g. 5 or 2.5. If 0 or negative, the wheel " +
      "steps through ZoomLevels, or by 10% if ZoomIncrement is above 0",
  ).ver("3.7"),
  field(
    "FitWidthPercent",
    Int,
    100,
    "Fit Width (and Fit Visible) fit the pages to this percentage of the window's width, " +
      "centered: e.g. 40 to read in the middle of a wide screen. 20 to 100",
  ).ver("3.7"),

  emptyLine(),

  struct(
    "FixedPageUI",
    fixedPageUI,
    "Page colors, margins, spacing and rendering options for fixed-page documents. Some settings " +
      "also apply to ebooks.",
  ),
  emptyLine(),
  struct(
    "EBookUI",
    ebookUI,
    "customization options for the ebook UI (EPUB, MOBI, FB2, PDB and plain text). " +
      "text and page colors are FixedPageUI.TextColor and BackgroundColor",
  ),
  emptyLine(),
  struct("ComicBookUI", comicBookUI, "Page layout and display options for comic books."),
  emptyLine(),
  struct("ImageUI", imageUI, "Display options for image files."),
  emptyLine(),
  struct("ChmUI", chmUI, "Viewer and font options for compiled HTML Help files."),
  emptyLine(),
  struct("MarkdownUI", markdownUI, "Text formatting and choice of viewer for Markdown files."),
  emptyLine(),
  struct("HtmlUI", htmlUI, "Text formatting and choice of viewer for HTML files.").ver("3.7"),
  emptyLine(),
  struct("ClaudeCode", claudeCode, "settings for the Claude Code chat sidebar").ver("3.7"),
  emptyLine(),
  struct("GrokBuild", grokBuild, "settings for the Grok Build chat sidebar").ver("3.7"),
  emptyLine(),
  struct("CodexBuild", codexBuild, "settings for the OpenAI Codex chat sidebar").ver("3.7"),
  emptyLine(),
  struct("AntiGravity", antiGravity, "settings for the Antigravity chat sidebar").ver("3.7"),
  emptyLine(),
  struct("CustomAI", customAI, "settings for an OpenAI-compatible Chat Completions provider").ver("3.7"),
  emptyLine(),
  struct("AIChat", aiChat, "appearance of the AI chat sidebar, shared by all backends").ver("3.7"),
  emptyLine(),
  field(
    "AIChatSidebarDx",
    Int,
    0,
    "Width of the chat sidebar in pixels, shared by all AI providers. Set to 0 for the default.",
  )
    .internal()
    .ver("3.7"),
  emptyLine(),
  field(
    "TranslateToLang",
    Str,
    "",
    "target language of Translate Selection, as an English language name such as Korean. Translate Selection also saves the language picked in its dialog here",
  )
    .emptyMeans("the OS UI language")
    .ver("3.7"),
  field("TranslateFromLang", Str, "", "remembered source language for selection translation; empty means Auto")
    .internal()
    .ver("3.7"),
  field(
    "TranslateEngine",
    Str,
    "",
    "remembered engine for Translate Selection: Google, DeepL, Grok Build, Claude Code, OpenAI Codex, Antigravity or Custom AI. Custom AI sends the selected text to the provider set in CustomAI",
  )
    .enum(["Google", "DeepL", "Grok Build", "Claude Code", "OpenAI Codex", "Antigravity", "Custom AI"])
    .emptyMeans("the first available engine")
    .internal()
    .ver("3.7"),
  field(
    "TranslateClaudeModel",
    Str,
    "haiku",
    "model that Claude Code uses for Translate Selection. The AI chat panel uses ClaudeCode.Model",
  )
    .emptyMeans("haiku")
    .ver("3.7"),
  emptyLine(),
  struct("Annotations", annotations, "default values for annotations in PDF documents").ver("3.3"),
  emptyLine(),
  array(
    "ExternalViewers",
    externalViewer,
    "list of additional external viewers for various file types. " +
      "See [docs for more information](https://www.sumatrapdfreader.org/docs/Customize-external-viewers)",
  ),
  emptyLine(),
  struct(
    "ForwardSearch",
    forwardSearch,
    "customization options for how forward search results are shown (used from LaTeX editors)",
  ),
  emptyLine(),
  struct("PdfHeadersFooters", pdfHeadersFooters, "Last values used in Add Headers and Footers").ver("3.7"),
  struct("PrinterDefaults", printerDefaults, "these override the default settings in the Print dialog"),
  emptyLine(),
  struct("Fullscreen", fullscreen, "options for fullscreen mode").ver("3.7"),
  emptyLine(),
  array(
    "SelectionHandlers",
    selectionHandler,
    "list of handlers for selected text, shown in context menu when text selection is active. See [docs for more information](https://www.sumatrapdfreader.org/docs/Customize-search-translation-services)",
  ),
  emptyLine(),
  array(
    "TextSnippets",
    textSnippet,
    "predefined text inserted as a free text annotation from the context menu or the command palette",
  ).ver("3.7"),
  emptyLine(),
  array(
    "Stamps",
    stamp,
    "custom text stamps, placed from the context menu or the command palette. Edit them with Manage Stamps",
  ).ver("3.7"),
  emptyLine(),
  array("Shortcuts", keyboardShortcut, "custom keyboard shortcuts"),
  emptyLine(),
  array("Themes", theme, "color themes").ver("3.6"),
  emptyLine(),
  array("TabGroups", tabGroup, "saved groups of tabs").ver("3.7"),
  emptyLine(),

  field(
    "CustomScreenDPI",
    Int,
    0,
    "Screen resolution in dots per inch used to display pages at their physical size at 100% zoom. " +
      "Set to 0 to use the system's reported resolution.",
  ).ver("2.5"),
  emptyLine(),

  field(
    "DebugDetectBlockedUI",
    Bool,
    false,
    "on Windows pre-releases, log a stack trace when the interface stops responding. Restart to apply.",
  ).ver("3.7"),
  emptyLine(),

  comment("You're not expected to change those manually"),
  compactArray("DefaultPasswords", Str, null, "passwords to try when opening a password protected document")
    .secret()
    .ver("2.4")
    .doc(
      "Space-separated passwords to try when opening protected documents. Quote passwords containing " +
        "spaces. These passwords are stored in plain text in the settings file.",
    ),
  field("UiLanguage", Str, null, "SumatraPDF language code for the user interface").doc(
    "Language code for the user interface, such as en for English or de for German.",
  ),
  field("VersionToSkip", Str, null, "SumatraPDF won't offer to update to this version again"),
  field("WindowState", Int, 1, "default state of new windows (same as the last closed)").doc(
    "default state of the window. 1 is normal, 2 is maximized, " + "3 is fullscreen, 4 is minimized",
  ),
  compactStruct(
    "WindowPos",
    windowPos,
    "Saved window position and size in screen pixels. The window can be on any monitor.",
  )
    .structName("Rect")
    .doc("default position (x, y) and size (width, height) of the window"),
  compactStruct(
    "SearchUIWindowPos",
    windowPos,
    "Default position and size of the floating Find window in a tab.",
  ).structName("Rect"),
  field(
    "AnnotationsWindowShowNote",
    Bool,
    false,
    "if true, the Annotations window shows the selected annotation's note under the list",
  ).ver("3.7"),
  field(
    "AnnotationsWindowExpanded",
    Bool,
    false,
    "if true, the Annotations window shows every annotation expanded: author, date and the full comment",
  ).ver("3.7"),
  field(
    "AnnotationsWindowFollowPage",
    Bool,
    false,
    "if true, the Annotations window scrolls its list to the annotations of the page being read",
  ).ver("3.7"),
  field(
    "AnnotationsWindowNoteLines",
    Int,
    6,
    "height of the note preview under the Annotations window's list, in text lines; drag its top edge to change it",
  ).ver("3.7"),
  compactStruct("HelpWindowPos", windowPos, "position/size of the in-app Help: Manual window")
    .structName("Rect")
    .ver("3.7")
    .internal(),
  compactStruct("AnnotationsWindowPos", windowPos, "position/size of the floating Annotations window")
    .structName("Rect")
    .ver("3.7")
    .internal(),

  array(
    "FileStates",
    fileState,
    "Document history, most recently opened first. Closing a file leaves it in the history until it " +
      "is removed or the history is cleared.",
  ),
  array(
    "SessionData",
    sessionData,
    "Windows and tabs open when SumatraPDF last closed. RestoreSession controls whether they reopen " + "at startup.",
  ).ver("3.1"),

  compactArray(
    "ReopenOnce",
    Str,
    null,
    "a list of paths for files to be reopened at the next start " +
      'or the string "SessionData" if this data is saved in SessionData ' +
      "(needed for auto-updating)",
  )
    .ver("3.0")
    .doc("Files to reopen once after an automatic update."),
  compactStruct("TimeOfLastUpdateCheck", fileTime, "timestamp of the last update check")
    .structName("FILETIME")
    .doc("Time of the last update check, stored as the high and low parts of a Windows FILETIME."),

  field("OpenCountWeek", Int, 0, 'week count since 2011-01-01 needed to "age" openCount values in file history').doc(
    "Week when the file history's open counts were last adjusted. Each elapsed week halves the " + "counts.",
  ),
  compactStruct("LastPrefUpdate", fileTime, "modification time of the preferences file when it was last read")
    .structName("FILETIME")
    .notSaved(),
  field(
    "DefaultDisplayModeEnum",
    { name: "", ctype: "DisplayMode" },
    "DM_AUTOMATIC",
    "value of DefaultDisplayMode for internal usage",
  ).notSaved(),
  field("DefaultZoomFloat", Float, -1, "value of DefaultZoom for internal usage").notSaved(),
  compactStruct("PropWinPos", pointPos, "position of the document properties window").structName("Point"),
  // saved & honored, but hidden from the advanced settings dialog (edited via
  // the "Automatically check for updates" checkbox in Options instead)
  field("CheckForUpdates", Bool, true, "if true, check once a day whether an update is available").internal(),
  field(
    "OnlineApiKey",
    Str,
    null,
    "API key for SumatraPDF Web. Set from File / Link SumatraPDF Web. Do not share the settings file.",
  )
    .secret()
    .internal()
    .ver("3.7")
    .omitFromDocs(),
  field("OnlineServer", Str, null, "an empty value means the public SumatraPDF Web site. The dialog does not edit it.")
    .internal()
    .ver("3.7")
    .omitFromDocs(),
  emptyLine(),
  comment("Settings below are not recognized by the current version"),
];

const globalPrefsLayout = [
  "ZoomLevels",
  "ZoomLevelsCmdIds",
  "ExternalViewers",
  "Shortcuts",
  "Themes",
  "TabGroups",
  "DefaultPasswords",
  "FileStates",
  "SessionData",
  "ReopenOnce",
  "DefaultDisplayMode",
  "DefaultZoom",
  "InverseSearchCmdLine",
  "HomePageViewMode",
  "ThumbnailsType",
  "ThumbnailCacheDir",
  "FilePicker",
  "CustomColors",
  "Toolbar",
  "ToolbarPosition",
  "PageInfoLocation",
  "Scrollbars",
  "ReadAloudVoiceId",
  "Theme",
  "LastLightTheme",
  "LastDarkTheme",
  "HelpTheme",
  "DocumentColorsFollowTheme",
  "ToolbarCustomLayout",
  "TreeFontName",
  "EngineeringDrawingEnhance",
  "SelectionToolbarLayout",
  "TranslateToLang",
  "TranslateFromLang",
  "TranslateEngine",
  "TranslateClaudeModel",
  "UiLanguage",
  "VersionToSkip",
  "ChmUI",
  "MainWindowBackground",
  "PrinterUI",
  "PdfHeadersFooters",
  "PrinterDefaults",
  "ForwardSearch",
  "Fullscreen",
  "ImageUI",
  "ClaudeCode",
  "GrokBuild",
  "CodexBuild",
  "AntiGravity",
  "CustomAI",
  "AIChat",
  "EBookUI",
  "ComicBookUI",
  "FixedPageUI",
  "Annotations",
  "SidebarDx",
  "MiddleClickScrollAcceleration",
  "ScrollLineAmount",
  "SaveMemory",
  "CitationHoverDelay",
  "CitationHoverMaxWidth",
  "CitationHoverMaxHeight",
  "ReadAloudSpeed",
  "ReadAloudSentenceColor",
  "ReadAloudWordColor",
  "ReadingAutoScrollSpeed",
  "ReadingAutoScrollMinutes",
  "ReadingBar",
  "TabWidth",
  "TabsEqualWidth",
  "TabActiveIndicator",
  "TabAlwaysShowCloseOnHover",
  "VerticalTabs",
  "VerticalTabsWidth",
  "TocDy",
  "SidebarMiddleDy",
  "ToolbarSize",
  "TreeFontSize",
  "UIFontSize",
  "ZoomIncrement",
  "ZoomWheelIncrement",
  "FitWidthPercent",
  "AIChatSidebarDx",
  "CustomScreenDPI",
  "WindowState",
  "OpenCountWeek",
  "DefaultDisplayModeEnum",
  "DefaultZoomFloat",
  "TimeOfLastUpdateCheck",
  "LastPrefUpdate",
  "PropWinPos",
  "WindowPos",
  "SearchUIWindowPos",
  "HelpWindowPos",
  "AnnotationsWindowPos",
  "DisableJavaScript",
  "AllowExternalImages",
  "EnableTeXEnhancements",
  "EscToExit",
  "FullPathInTitle",
  "UseDocumentTitle",
  "LazyLoading",
  "NoHomeTab",
  "NoCaj2pdfConverterDownload",
  "HomePageSortBy",
  "ReloadModifiedDocuments",
  "ShowSignatureStatus",
  "OfdTrustedCertificates",
  "TemporaryFileShowNotification",
  "TemporaryFileDestDir",
  "DownloadDirectory",
  "TemporaryFileAutoMove",
  "RememberOpenedFiles",
  "RememberStatePerDocument",
  "RestoreSession",
  "KeepMissingSessionTabs",
  "ReuseInstance",
  "OpenOnOtherDesktop",
  "ShowMenubar",
  "ShowTips",
  "ShowPageNumberInTabs",
  "ShowHomePageReadingProgress",
  "ShowChaptersInEbooks",
  "ShowToolbar",
  "SearchUI",
  "ShowSidebarBottom",
  "ShowSidebarMiddle",
  "FavoritesOrder",
  "ShowToc",
  "AlwaysShowSidebar",
  "ShowThumbnailsIfNoToc",
  "SidebarOnOppositeSide",
  "SidebarAutoHide",
  "SidebarWindowSize",
  "ShowLinks",
  "HighlightFormFields",
  "ClickEdgeToTurnPage",
  "DisableLinks",
  "MouseMode",
  "ExplorerQuickLook",
  "RememberViewOffsetOnPageTurn",
  "PreviousPageAtBottom",
  "MouseWheelTurnsPage",
  "InvertMouseWheel",
  "ScrollEdgeTurnsPage",
  "ShowDocumentFocusIndicator",
  "ShowAnnotationWindowOnOpen",
  "ShowFileNavigateHint",
  "ShowAnnotationAuthorInTooltip",
  "ShowTocPageNumbers",
  "TocWrapText",
  "ShowStartPage",
  "DisableCrashReports",
  "ScrollbarInSinglePage",
  "SmoothScroll",
  "PaddingAfterLastPage",
  "ContinuousScrollFollowsRotation",
  "IgnoreDestinationZoom",
  "HighlightLinkDestination",
  "FlashFindMatch",
  "FastScrollOverScrollbar",
  "PreventSleepInFullscreen",
  "DisableAntiAlias",
  "DisableAutoLinks",
  "UseSysColors",
  "UseTabs",
  "ShowCaption",
  "SelectionToolbar",
  "TabsMru",
  "CtrlTabSimple",
  "MarkdownUI",
  "HtmlUI",
  "CheckForUpdates",
  "OnlineApiKey",
  "OnlineServer",
];

const globalPrefsStruct = struct("Settings", globalPrefs, "Preferences are persisted in SumatraPDF-settings.txt");

const themes: Field[] = [array("Themes", theme, "color themes").ver("3.6")];
const themesStruct = struct("Themes", themes, "for parsing themes");

// ---------------------------------------------------------------------------
// C code generation
// ---------------------------------------------------------------------------

function formatComment(comment: string, start: string): string[] {
  const lines: string[] = [];
  const parts = comment.split(" ");
  let line = start;
  for (const part of parts) {
    if (line.length + part.length > 71) {
      lines.push(line);
      line = start;
    }
    line += " " + part;
  }
  if (line !== start) {
    lines.push(line);
  }
  return lines;
}

function formatArrayLines(data: string[][]): string[] {
  // trailing FieldInfo members (internal, enumValues, enumEmpty) are only
  // emitted when a field sets them; otherwise their defaults apply
  return data.map((ld) => `\t{ ${ld.join(", ")} },`);
}

// the C array of an enum field's values; empty is a value when emptyMeans() is set
function enumArrayName(fullName: string, field: Field): string {
  return `gEnum${fullName}${field.Name}`;
}

function enumArrayDef(fullName: string, field: Field): string {
  const values = field.EnumEmpty !== null ? ["", ...field.EnumValues!] : field.EnumValues!;
  const items = values.map((v) => `"${escapeCStr(v)}"`).join(", ");
  return `static const char* ${enumArrayName(fullName, field)}[] = { ${items}, nullptr };`;
}

// the docs list an enum's values after its description
function enumDoc(field: Field): string {
  if (!field.EnumValues) {
    return "";
  }
  let s = `Valid values are ${field.EnumValues.join(", ")}.`;
  if (field.EnumEmpty !== null) {
    s += ` An empty value means ${field.EnumEmpty}.`;
  }
  return s;
}

function docWithEnum(field: Field): string {
  const e = enumDoc(field);
  if (e === "") {
    return field.DocComment;
  }
  const doc = field.DocComment;
  if (!doc) {
    return e;
  }
  return doc + (doc.endsWith(".") ? " " : ". ") + e;
}

// escape a string so it can be embedded in a C string literal
function escapeCStr(s: string): string {
  return s
    .replace(/\\/g, "\\\\")
    .replace(/"/g, '\\"')
    .replace(/\r/g, "\\r")
    .replace(/\n/g, "\\n")
    .replace(/\t/g, "\\t");
}

function cdefault(f: Field, built: Record<string, number>): string {
  if (f.Type === Bool) {
    return `${f.Default}`;
  }
  if (f.Type === Color) {
    return `(intptr_t)"${f.Default}"`;
  }
  if (f.Type === Float) {
    return `(intptr_t)"${f.Default}"`;
  }
  if (f.Type === Int) {
    return `${f.Default}`;
  }
  if (f.Type === Str) {
    if (f.Default === null || f.Default === undefined) {
      return "0";
    }
    return `(intptr_t)"${escapeCStr(f.Default)}"`;
  }
  const typeName = f.Type.name;
  if (["Struct", "StructPtr", "Array", "Compact"].includes(typeName)) {
    let idStr = "";
    const id = built[f.StructName] || 0;
    if (id > 0) {
      idStr = `_${id}_`;
    }
    return `(intptr_t)&g${f.StructName}${idStr}Info`;
  }
  if (["ColorArray", "FloatArray", "IntArray"].includes(typeName)) {
    if (f.Default === null || f.Default === undefined) {
      return "0";
    }
    return `(intptr_t)"${f.Default}"`;
  }
  if (typeName === "StringArray") {
    if (f.Default === null || f.Default === undefined) {
      return "0";
    }
    return `(intptr_t)"${f.Default}"`;
  }
  if (typeName === "Comment") {
    if (f.Comment === "") {
      return "0";
    }
    return `(intptr_t)"${f.Comment}"`;
  }
  throw new Error(`Unknown type name: '${typeName}'`);
}

function initDefault(f: Field): string {
  if (f.Type === Bool) {
    return `${f.Name} = ${f.Default}`;
  }
  if (f.Type === Color) {
    return `${f.Name} = ${f.Default as string}`;
  }
  if (f.Type === Float) {
    return `${f.Name} = ${f.Default}`;
  }
  if (f.Type === Int) {
    return `${f.Name} = ${f.Default}`;
  }
  if (f.Type === Str) {
    if (f.Default !== null && f.Default !== undefined) {
      return `${f.Name} = ${f.Default}`;
    }
    return ` ${f.Name} =`;
  }
  const typeName = f.Type.name;
  if (typeName === "Compact") {
    const fields = f.Default as Field[];
    const vals: string[] = [];
    for (const field of fields) {
      const v = initDefault(field);
      const parts = v.split(" = ");
      vals.push(parts.slice(1).join(" = "));
    }
    return `${f.Name} = ${vals.join(" ")}`;
  }
  if (["ColorArray", "FloatArray", "IntArray"].includes(typeName)) {
    if (f.Default !== null && f.Default !== undefined) {
      return `${f.Name} = ${f.Default}`;
    }
    return ` ${f.Name} =`;
  }
  if (typeName === "StringArray") {
    if (f.Default !== null && f.Default !== undefined) {
      return `${f.Name} = ${f.Default}`;
    }
    return ` ${f.Name} =`;
  }
  throw new Error(`initDefault: unknown type '${typeName}'`);
}

// Match EscapeStr in src/base/SettingsUtil.cpp for SquareTree string values.
function escapeSetting(s: string): string {
  const prefix = /^[ \t\v\f]/.test(s) ? "$" : "";
  const suffix = /[ \t\v\f\r\n]$/.test(s) ? "$" : "";
  return (
    prefix +
    s
      .replaceAll("$", () => "$$")
      .replaceAll("\r", "$r")
      .replaceAll("\n", "$n") +
    suffix
  );
}

// AppSettingsTest compares this byte-for-byte with SerializeStruct. Use the
// original app's defaults and field order, including app-managed settings.
function genDefaultSettings(): string {
  const lines: string[] = [];
  function emit(fields: Field[], indent: string) {
    for (const f of fields) {
      const type = f.Type.name;
      if (f.NotSaved || type === "StructPtr") continue;
      if (isComment(f)) {
        lines.push(f.Comment ? indent + "# " + f.Comment : "");
      } else if (type === "Struct" || type === "Array") {
        lines.push(indent + f.Name + " [");
        // Arrays start empty. Their fields describe an element, not a default entry.
        if (type === "Struct") emit(f.Default, indent + "\t");
        lines.push(indent + "]");
      } else if (f.Type === Str || f.Type === Color) {
        if (f.Default) lines.push(indent + f.Name + " = " + escapeSetting(f.Default));
      } else if (f.Default != null) {
        // A compact array with an explicit empty default still writes "Name = ".
        lines.push(indent + initDefault(f));
      }
    }
  }
  emit(globalPrefs, "");
  return "\uFEFF" + lines.join("\r\n") + "\r\n";
}

function buildStruct(struc: Field, built: Record<string, number>): string {
  const lines: string[] = [];
  const required: string[] = [];
  if (struc.Comment !== "") {
    const comments = formatComment(struc.Comment, "//");
    lines.push(...comments);
  }
  lines.push(`struct ${struc.StructName} {`);
  let fields = struc.Default as Field[];
  if (struc.StructName === "Settings") {
    fields = fields
      .filter((field) => !isComment(field))
      .sort((a, b) => globalPrefsLayout.indexOf(a.Name) - globalPrefsLayout.indexOf(b.Name));
  }
  for (const field of fields) {
    if (isComment(field)) continue;
    const comments = formatComment(field.Comment, "\t//");
    lines.push(...comments);
    if (field.Type.name === "Color") {
      // a color setting is its text plus the parse of it; see ParsedColor
      lines.push(`\tParsedColor ${field.CName};`);
    } else {
      lines.push(`\t${field.Type.ctype} ${field.CName};`);
    }
    if (["Struct", "Compact", "Array"].includes(field.Type.name)) {
      const name = field.Name;
      if (name === field.StructName || name === field.StructName + "s") {
        if (built[name] === undefined) {
          const s = buildStruct(field, built);
          required.push(s, "");
          built[name] = (built[name] || 0) + 1;
        }
      }
    } else if (field.Type.name === "StructPtr") {
      const name = field.StructName;
      if (built[name] === undefined) {
        const s = buildStruct(field, built);
        required.push(s, "");
        built[name] = (built[name] || 0) + 1;
      }
    }
  }
  lines.push("};", "");
  const s1 = required.join("\n");
  const s2 = lines.join("\n");
  return s1 + s2;
}

// Settings.cpp defines the metadata for (de)serializing the structs; the tables
// code outside it uses are declared extern in Settings.h, the rest stay static
const exportedMetadata = [
  "gSettingsInfo",
  "gThemesInfo",
  "gFileStateInfo",
  "gFileStateFields",
  "gSessionDataInfo",
  "gTabStateInfo",
  "gFavoriteInfo",
  "gFileEBookUIInfo",
];

// extern declarations of exportedMetadata, filled by buildMetaData
const metadataExterns: string[] = [];

function metadataStorage(name: string): string {
  return exportedMetadata.includes(name) ? "" : "static ";
}

function buildMetaData(struc: Field, built: Record<string, number>): string {
  const lines: string[] = [];
  const names: string[] = [];
  const comments: string[] = [];
  const data: string[][] = [];
  const enumArrays: string[] = [];
  let suffix = "";
  const n = built[struc.StructName] || 0;
  if (n > 0) {
    suffix = `_${n}_`;
  }
  const fullName = struc.StructName + suffix;
  const fields = struc.Default as Field[];
  // everything following the "You're not expected to change those manually"
  // marker comment is app-managed state; mark it internal so it's hidden from
  // the advanced settings dialog (without needing a runtime comment check)
  let internalRest = false;
  for (const field of fields) {
    if (field.NotSaved) continue;
    if (field.Type.name === "Comment" && field.Comment.startsWith("You're not expected to change")) {
      internalRest = true;
    }
    const dataLine: string[] = [];
    dataLine.push(`offsetof(${struc.StructName}, ${field.CName})`);
    dataLine.push(`SettingType::${field.Type.name}`);
    dataLine.push(cdefault(field, built));
    names.push(field.Name);
    // per-field doc comment, aligned with names; used by the advanced settings
    // dialog to describe the selected setting
    comments.push(field.DocComment || "");
    if (["Struct", "StructPtr", "Compact", "Array"].includes(field.Type.name)) {
      const sublines = buildMetaData(field, built);
      lines.push(sublines, "");
      built[field.StructName] = (built[field.StructName] || 0) + 1;
    } else if (field.Type.name === "Comment") {
      dataLine[0] = "(size_t)-1";
    }
    if (field.Internal || internalRest) {
      dataLine.push("true");
    }
    // positional FieldInfo initializers: internal, secret, enumValues, enumEmpty
    if (field.Secret) {
      while (dataLine.length < 4) dataLine.push("false");
      dataLine.push("true");
    }
    if (field.EnumValues) {
      if (field.Type !== Str) {
        throw new Error(`${field.Name}: only a string setting can be an enum`);
      }
      enumArrays.push(enumArrayDef(fullName, field));
      while (dataLine.length < 5) dataLine.push("false");
      dataLine.push(enumArrayName(fullName, field));
      dataLine.push(field.EnumEmpty !== null ? `"${escapeCStr(field.EnumEmpty)}"` : "nullptr");
    }
    data.push(dataLine);
  }
  const fieldsName = `g${fullName}Fields`;
  if (exportedMetadata.includes(fieldsName)) {
    // with its size: callers take dimof() of it
    metadataExterns.push(`extern const FieldInfo ${fieldsName}[${data.length}];`);
  }
  lines.push(...enumArrays);
  lines.push(`${metadataStorage(fieldsName)}const FieldInfo ${fieldsName}[] = {`);
  lines.push(...formatArrayLines(data));
  lines.push("};");
  const constStr = fullName !== "FileState" ? "const " : "";
  const namesStr = names.join("\\0");
  const commentsStr = comments.map(escapeCStr).join("\\0");
  // true if metadata includes Bool IsTemporary (SerializeStruct skips those array elements)
  let couldBeTemporary = false;
  for (const field of fields) {
    if (field.NotSaved || isComment(field)) {
      continue;
    }
    if (field.Name === "IsTemporary" && field.Type.name === "Bool") {
      couldBeTemporary = true;
      break;
    }
  }
  const infoName = `g${fullName}Info`;
  if (exportedMetadata.includes(infoName)) {
    metadataExterns.push(`extern ${constStr}StructInfo ${infoName};`);
  }
  lines.push(
    `${metadataStorage(infoName)}${constStr}StructInfo ${infoName} = { sizeof(${struc.StructName}), (u16)dimof(${fieldsName}), ${fieldsName}, "${namesStr}", "${commentsStr}", ${couldBeTemporary} };`,
    // the field names are walked fieldCount times: they must match the fields
    `static_assert(dimof(${fieldsName}) == ${names.length});`,
  );
  return lines.join("\n");
}

const settingsStructsHeader = `// !!!!! This file is auto-generated by cmd/gen-settings.ts

/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING) */

struct Pixmap;

enum class DisplayMode {
\t// automatic means: the continuous form of single page, facing or
\t// book view - depending on the document's desired PageLayout
\tAutomatic = 0,
\tSinglePage,
\tFacing,
\tBookView,
\tContinuous,
\tContinuousFacing,
\tContinuousBookView,
};

constexpr float kZoomFitPage = -1.F;
constexpr float kZoomFitWidth = -2.F;
constexpr float kZoomFitContent = -3.F;
constexpr float kZoomShrinkToFit = -4.F;
constexpr float kZoomFitByOrientation = -5.F;
constexpr float kZoomFitHeight = -6.F;
constexpr float kZoomFitVisible = -7.F;
constexpr float kZoomActualSize = 100.0F;
constexpr float kZoomMaxDefault = 6400.F;     /* max zoom in %, unless ZoomLevels raises it */
constexpr float kZoomMaxAllowed = 1000000.F;  /* the highest ZoomLevels can raise it to */
extern float kZoomMax;                        /* the max zoom in % in force, see DisplayMode.cpp */
constexpr float kZoomMin = 8.33F;  /* min zoom in % */
constexpr float kInvalidZoom = -99.0F;

// NOLINTBEGIN(modernize-use-designated-initializers)

{{structDef}}

// NOLINTEND(modernize-use-designated-initializers)

// (de)serialization metadata, defined in Settings.cpp
struct FieldInfo;
struct StructInfo;
{{metadataExterns}}
`;

const settingsStructsCpp = `// !!!!! This file is auto-generated by cmd/gen-settings.ts

/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING) */

#include "base/Base.h"
#include "base/SettingsUtil.h"

#include "Settings.h"

// NOLINTBEGIN(modernize-use-designated-initializers)

{{structMetadata}}

// NOLINTEND(modernize-use-designated-initializers)
`;

// returns [Settings.h, Settings.cpp]
function genSettingsStruct(): [string, string] {
  const builtDef: Record<string, number> = {};
  const builtMeta: Record<string, number> = {};
  metadataExterns.length = 0;
  let structDef = buildStruct(globalPrefsStruct, builtDef);
  let structMetaData = buildMetaData(globalPrefsStruct, builtMeta);

  structDef += buildStruct(themesStruct, builtDef);
  structMetaData += buildMetaData(themesStruct, builtMeta);

  if (metadataExterns.length !== exportedMetadata.length) {
    throw new Error(`exportedMetadata names tables that weren't generated: ${exportedMetadata.join(", ")}`);
  }
  let header = settingsStructsHeader;
  header = header.replaceAll("{{structDef}}", structDef);
  header = header.replaceAll("{{metadataExterns}}", metadataExterns.join("\n"));
  const cpp = settingsStructsCpp.replaceAll("{{structMetadata}}", structMetaData);
  return [header, cpp];
}

// ---------------------------------------------------------------------------
// HTML generation
// ---------------------------------------------------------------------------

const indentStr = "    ";

function escapeHTML(s: string): string {
  return s
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;")
    .replace(/'/g, "&#39;");
}

function extractURL(s: string): string[] {
  if (!s.endsWith(")")) return [s];
  const wordEnd = s.indexOf("]");
  if (wordEnd === -1) throw new Error("extractURL: missing ]");
  const word = s.slice(0, wordEnd);
  if (s[wordEnd + 1] !== "(") throw new Error("extractURL: missing (");
  const url = s.slice(wordEnd + 2, s.length - 1);
  return [word, url];
}

function rstrip(s: string): string {
  return s.replace(/[\s]+$/, "");
}

function lstrip(s: string): string {
  return s.replace(/^[\s]+/, "");
}

function genCommentHTML(comment: string, fieldID: string, start: string, first: boolean): string {
  const lineLen = 100;
  let s = first ? "" : "\n";
  s = s + start + `<span class="cm" id="${fieldID}">`;
  let left = lineLen - start.length;
  let hrefText = "";
  comment = escapeHTML(comment);
  const words = comment.split(" ");
  for (let word of words) {
    if (word[0] === "[") {
      const wordURL = extractURL(word.slice(1));
      if (wordURL.length === 2) {
        s += `<a href="${wordURL[1]}">${wordURL[0]}</a>`;
        continue;
      }
      hrefText = wordURL[0];
      continue;
    } else if (hrefText !== "") {
      const wordURL = extractURL(word);
      hrefText = hrefText + " " + wordURL[0];
      if (wordURL.length === 2) {
        s += `<a href="${wordURL[1]}">${hrefText}</a> `;
        hrefText = "";
      }
      continue;
    }
    if (left < word.length) {
      s = rstrip(s) + "\n" + start;
      left = lineLen - start.length;
    }
    word += " ";
    left -= word.length;
    if (word === "color ") {
      word = `<a href="#color">color</a> `;
    } else if (word === "colors ") {
      word = `<a href="#color">colors</a> `;
    }
    s += word;
  }
  s = rstrip(s);
  s += `</span>`;
  return s;
}

function genStructHTML(struc: Field, indent: string): string {
  const lines: string[] = [];
  let first = true;

  const fields = struc.Default as Field[];
  for (const field of fields) {
    if (field.NotSaved || field.OmitFromDocs || isComment(field)) continue;
    let comment = docWithEnum(field);
    if (field.Version !== "2.3") {
      comment += ` (introduced in version ${field.Version})`;
    }
    let fieldID = field.Name;
    if (indent !== "") {
      fieldID = struc.Name + "_" + field.Name;
    }
    lines.push(genCommentHTML(comment, fieldID, indent, first));

    if (field.Type.name === "Array") {
      const indent2 = indent + indentStr.slice(0, indentStr.length / 2);
      const start = `${indent}${field.Name} [\n${indent2}[`;
      const end = `${indent2}]\n${indent}]`;
      const inside = genStructHTML(field, indent + indentStr);
      lines.push(start, inside, end);
    } else if (field.Type.name === "Struct" || field.Type.name === "StructPtr") {
      const start = `${indent}${field.Name} [`;
      const end = `${indent}]`;
      const inside = genStructHTML(field, indent + indentStr);
      lines.push(start, inside, end);
    } else {
      let s = initDefault(field);
      s = lstrip(s);
      lines.push(indent + s);
    }
    first = false;
  }
  return lines.join("\n");
}

// ---------------------------------------------------------------------------
// Markdown generation
// ---------------------------------------------------------------------------

function genCommentMarkdown(comment: string, indent: string, first: boolean): string {
  const lineLen = 80;
  let s = first ? "" : "\n";
  const prefix = indent + "; ";
  s = s + prefix;
  let left = lineLen - prefix.length;
  let hrefText = "";
  const words = comment.split(" ");
  for (let word of words) {
    if (word[0] === "[") {
      const wordURL = extractURL(word.slice(1));
      if (wordURL.length === 2) {
        s += `${wordURL[0]} (${wordURL[1]})`;
        continue;
      }
      hrefText = wordURL[0];
      continue;
    } else if (hrefText !== "") {
      const wordURL = extractURL(word);
      hrefText = hrefText + " " + wordURL[0];
      if (wordURL.length === 2) {
        s += `${hrefText} (${wordURL[1]}) `;
        hrefText = "";
      }
      continue;
    }
    if (left < word.length) {
      s = rstrip(s) + "\n" + prefix;
      left = lineLen - prefix.length;
    }
    word += " ";
    left -= word.length;
    s += word;
  }
  s = rstrip(s);
  return s;
}

function genStructMarkdown(struc: Field, indent: string): string {
  const lines: string[] = [];
  let first = true;

  const fields = struc.Default as Field[];
  for (const field of fields) {
    if (field.NotSaved || field.OmitFromDocs || isComment(field)) continue;
    let comment = docWithEnum(field);
    if (field.Version !== "2.3") {
      comment += ` (introduced in version ${field.Version})`;
    }
    lines.push(genCommentMarkdown(comment, indent, first));

    if (field.Type.name === "Array") {
      const indent2 = indent + indentStr.slice(0, indentStr.length / 2);
      const start = `${indent}${field.Name} [\n${indent2}[`;
      const end = `${indent2}]\n${indent}]`;
      const inside = genStructMarkdown(field, indent + indentStr);
      lines.push(start, inside, end);
    } else if (field.Type.name === "Struct" || field.Type.name === "StructPtr") {
      const start = `${indent}${field.Name} [`;
      const end = `${indent}]`;
      const inside = genStructMarkdown(field, indent + indentStr);
      lines.push(start, inside, end);
    } else {
      let s = initDefault(field);
      s = lstrip(s);
      lines.push(indent + s);
    }
    first = false;
  }
  return lines.join("\n");
}

// ---------------------------------------------------------------------------
// Templates
// ---------------------------------------------------------------------------

const tmplHTML = `<!doctype html>

<html>
<head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<title>Customizing SumatraPDF %VER%</title>
<style type="text/css">
body {
    font-size: 90%;
    background-color: #f5f5f5;
}

.desc {
    padding: 0px 10px 0px 10px;
}

.txt1 {
    /* bold doesn't look good in the fonts above */
    font-family: Monaco, 'DejaVu Sans Mono', 'Bitstream Vera Sans Mono', 'Lucida Console', monospace;
    font-size: 88%;
    color: #800; /* this is brown */
}

.txt2 {
    font-family: Verdana, Arial, sans-serif;
    font-family: serif;
    font-size: 90%;
    font-weight: bold;
    color: #800; /* this is brown */
}

.txt {
    font-family: serif;
    font-size: 95%;
    font-weight: bold;
    color: #800; /* this is brown */
    color: #000;
    background-color: #ececec;
    border: 1px solid #fff;
    border-radius: 10px;
    -webkit-border-radius: 10px;
    box-shadow: rgba(0, 0, 0, .15) 3px 3px 4px;
    -webkit-box-shadow: rgba(0, 0, 0, .15) 3px 3px 4px;
    padding: 10px 10px 10px 20px;
}

.cm {
    color: #800;   /* this is brown, a bit aggressive */
    color: #8c8c8c; /* this is gray */
    color: #555; /* this is darker gray */
    font-weight: normal;
}

</style>
</head>

<body>

<div class="desc">

<h2>Customizing SumatraPDF %VER%</h2>

<p>You can change the look and behavior of
<a href="https://www.sumatrapdfreader.org/">SumatraPDF</a>
by editing the file <code>SumatraPDF-settings.txt</code>. The file is stored in
<code>%LOCALAPPDATA%\\SumatraPDF</code> directory for the installed version or in the
same directory as <code>SumatraPDF.exe</code> executable for the portable version.</p>

<p>Use the menu item <code>Settings -> Advanced Settings...</code> to open the settings file
with your default text editor.</p>

<p>The file is in a simple text format. Below is an explanation of
what the different settings mean and what their default values are.</p>

<p>Highlighted settings can't be changed from the UI. Modifying other settings
directly in this file is not recommended.</p>

<p>If you add or remove lines with square brackets, <b>always add or remove the
brackets in pairs</b>. Otherwise you risk losing all the data that follows them.</p>

</div>

<pre class="txt">
%INSIDE%
</pre>

<div class="desc">
<h3 id="color">Syntax for color values</h3>

<p>
The syntax for colors is: <code>#rrggbb</code> or <code>#rrggbbaa</code>.</p>
<p>The components are hex values (ranging from 00 to FF) and stand for:
<ul>
  <li><code>rr</code> : red component</li>
  <li><code>gg</code> : green component</li>
  <li><code>bb</code> : blue component</li>
  <li><code>aa</code> : alpha (transparency) component</li>
  </ul>
For example #ff0000 means red color. You can use <a href="https://colorsphere.app/">Sphere</a> to pick a color.
</p>
</div>

</body>
</html>
`;

const tmplLangsHTML = `<!doctype html>

<html>
<head>
<meta http-equiv="Content-Type" content="text/html; charset=utf-8" />
<title>Languages supported by SumatraPDF %VER%</title>
<style type="text/css">
body {
    font-size: 90%;
    background-color: #f5f5f5;
}

.txt1 {
    /* bold doesn't look good in the fonts above */
    font-family: Monaco, 'DejaVu Sans Mono', 'Bitstream Vera Sans Mono', 'Lucida Console', monospace;
    font-size: 88%;
    color: #800; /* this is brown */
}

.txt2 {
    font-family: Verdana, Arial, sans-serif;
    font-family: serif;
    font-size: 90%;
    font-weight: bold;
    color: #800; /* this is brown */
}

.txt {
    font-family: serif;
    font-size: 95%;
    font-weight: bold;
    color: #800; /* this is brown */
    color: #000;
    background-color: #ececec;
}

.cm {
    color: #800;   /* this is brown, a bit aggressive */
    color: #8c8c8c; /* this is gray */
    color: #555; /* this is darker gray */
    font-weight: normal;
}
</style>
</head>

<body>

<h2>Languages supported by SumatraPDF %VER%</h2>

<p>Languages supported by SumatraPDF. You can use the language code as a value
of <code>UiLanguage</code> setting in <a href="settings%VER_URL%">settings file</a>.
</p>

<p>Note: not all languages are fully translated. Help us <a href="http://www.apptranslator.org/app/SumatraPDF">translate SumatraPDF</a>.</p>

<table>
<tr><th>Language name</th><th>Language code</th></tr>
%INSIDE%
</table>

</body>
</html>
`;

const tmplMarkdown = `Below is an explanation of what the different settings mean and what their default values are.

If you add or remove lines with square brackets, always add or remove the brackets in pairs. Otherwise you risk losing all the data that follows them.

\`\`\`
%INSIDE%
\`\`\`

## Syntax for color values

The syntax for colors is: \`#rrggbb\` or \`#aarrggbb\`.

The components are hex values (ranging from 00 to FF) and stand for:
- \`aa\` : alpha (opacity). \`00\` is fully transparent, \`FF\` is fully opaque, and \`7F\` is about 50% opaque
- \`rr\` : red component
- \`gg\` : green component
- \`bb\` : blue component

For example, \`#ff0000\` is opaque red, and \`#7fff0000\` is half-transparent red. \`#rrggbb\` (6 digits) is the same as \`#FFrrggbb\`. You can use [Sphere](https://colorsphere.app/) to pick a color. The same syntax applies to annotation colors too (\`Annotations.HighlightColor\`, underline, squiggly, strike-out).

`;

// ---------------------------------------------------------------------------
// Website update
// ---------------------------------------------------------------------------

function getWebsiteDir(): string {
  return join("..", "hack", "webapps", "sumatra-website");
}

async function getCurrentBranch(dir: string): Promise<string> {
  const out = await runCapture("git", ["branch"], dir);
  if (out.includes("(HEAD detached")) return "master";
  const lines = out.split("\n").map((l) => l.trim());
  for (const l of lines) {
    if (l.startsWith("* ")) return l.slice(2);
  }
  return "";
}

async function updateSumatraWebsite(): Promise<string> {
  let dir = resolve(getWebsiteDir());
  console.log(`sumatra website dir: '${dir}'`);
  if (!existsSync(dir)) {
    throw new Error(`directory for sumatra website '${dir}' doesn't exist`);
  }
  if (!(await isGitClean(dir))) {
    throw new Error(`github repository '${dir}' must be clean`);
  }
  const branch = await getCurrentBranch(dir);
  if (branch !== "master") {
    throw new Error(`github repository '${dir}' must be on master branch`);
  }
  await runLogged("git", ["pull"], dir);
  dir = join(dir, "www");
  if (!existsSync(dir)) {
    throw new Error(`directory for sumatra website '${dir}' doesn't exist`);
  }
  return dir;
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------

export async function main(opts?: { formatOutput?: boolean }) {
  const timeStart = performance.now();
  const updateWebsite = process.argv.includes("-website");

  const ver = extractSumatraVersion();
  const verUrlized = ver.replaceAll(".", "-");

  const settingsFileName = `settings${verUrlized}.html`;
  const langsFileName = `langs${verUrlized}.html`;

  const helpURI = `For documentation, see https://www.sumatrapdfreader.org/settings/settings${verUrlized}.html`;
  globalPrefs[0].Comment = helpURI;

  // Generate C header and its .cpp with the metadata
  const [header, cpp] = genSettingsStruct();
  const settingsPath = join("src", "Settings.h");
  const settingsCppPath = join("src", "Settings.cpp");
  const defaultsPath = join("docs", "test", "SumatraPDF-settings.txt");
  writeFileMust(defaultsPath, genDefaultSettings());
  writeFileMust(settingsPath, header.replaceAll("\t", "    "));
  writeFileMust(settingsCppPath, cpp.replaceAll("\t", "    "));
  if (opts?.formatOutput !== false) {
    const rootDir = join(import.meta.dir, "..");
    await clangFormatFiles(rootDir, [settingsPath, settingsCppPath]);
  }
  console.log(`Wrote '${settingsPath}', '${settingsCppPath}' and '${defaultsPath}'`);

  // Generate settings markdown
  const mdPath = join(websiteDocsDir, "Advanced-options-settings.md");
  if (!existsSync(mdPath)) {
    console.log(`skipping settings markdown: '${mdPath}' missing (needs sumatra-website checkout)`);
  } else {
    const inside = genStructMarkdown(globalPrefsStruct, "");
    const mdContent = tmplMarkdown.replaceAll("%INSIDE%", inside);
    const existing = readFileSync(mdPath, "utf-8");
    const marker = "## Settings";
    const idx = existing.indexOf(marker);
    if (idx === -1) throw new Error(`marker '${marker}' not found in '${mdPath}'`);
    const prefix = existing.slice(0, idx + marker.length) + "\n\n";
    writeFileMust(mdPath, prefix + mdContent);
    console.log(`Wrote '${mdPath}'`);
  }

  if (updateWebsite) {
    const websiteDir = await updateSumatraWebsite();
    const websiteSettingsDir = join(websiteDir, "settings");

    // Generate settings HTML
    {
      const inside = genStructHTML(globalPrefsStruct, "");
      let html = tmplHTML.replaceAll("%INSIDE%", inside);
      html = html.replaceAll("%VER%", ver);
      html = html.replaceAll("langs.html", langsFileName);
      const path = join(websiteSettingsDir, settingsFileName);
      writeFileMust(path, html);
      console.log(`Wrote '${path}'`);
    }

    // Generate langs HTML
    {
      const langs = gLangs.map((el) => ({ name: el[1], code: el[0] }));
      langs.sort((a, b) => a.name.localeCompare(b.name));
      const rows = langs.map((l) => `<tr><td>${l.name}</td><td>${l.code}</td></tr>`);
      const inside = rows.join("\n");
      let html = tmplLangsHTML.replaceAll("%INSIDE%", inside);
      html = html.replaceAll("%VER%", ver);
      html = html.replaceAll("%VER_URL%", verUrlized);
      html = html.replaceAll("settings.html", settingsFileName);
      html = html.replaceAll("\n", "\r\n");
      const path = join(websiteSettingsDir, langsFileName);
      writeFileMust(path, html);
    }

    console.log("!!!!!! checkin sumatra website repo!!!!");
  }

  const elapsed = ((performance.now() - timeStart) / 1000).toFixed(1);
  console.log(`gen-settings finished in ${elapsed}s`);
}

if (import.meta.main) {
  await main();
}
