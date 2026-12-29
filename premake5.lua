--[[
To generate Visual Studio files (in vs2019/ or vs2022/ directory), run:
scripts\premake-regenerate-vs-projects.ps1

I'm using premake5 beta6 from https://premake.github.io/download/

Note about nasm: when providing "-I foo/bar/" flag to nasm.exe, it must be
"foo/bar/" and not just "foo/bar".

Notes about asan in msvc:
https://devblogs.microsoft.com/cppblog/addresssanitizer-asan-for-windows-with-msvc/
https://devblogs.microsoft.com/cppblog/msvc-address-sanitizer-one-dll-for-all-runtime-configurations/

Set this in debugger env properties:
PATH=%PATH%;c:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC\14.37.32822\bin\Hostx64\x64
(see https://stackoverflow.com/questions/428085/how-do-i-set-a-path-in-visual-studio)
Make sure you're targeting the righat Configuration / Platform

Reference for warnings:
 4005 - macro redefinition
 4018 - signed/unsigned mismatch
 4057 - function X differs in indirection to slightly different base types
 4090 - different 'const' qualifiers
 4091 - 'typedef ': ignored on left of 'tagGPFIDL_FLAGS' when no variable is declared
 4100 - unreferenced formal parameter
 4127 - conditional expression is constant
 4131 - uses old-style declarator
 4189 - local variable is initialized but not referenced, defer macro triggers this
 4204 - non-standard extension: non-constant aggregate initializer
 4206 - non-standard extension: translation unit is empty
 4244 - 64bit, conversion with possible loss of data
 4245 - sign/unsigned mismatch
 4267 - 64bit, conversion with possible loss of data
 4302 - 64bit, type cast truncation
 4305 - 'initializing': truncation from 'double' to 'float'
 4310 - 64bit, cast truncates constant value
 4311 - 64bit, type cast pointer truncation
 4312 - 64bit, conversion to X of greater size
 4324 - 64bit, structure was padded
 4458 - declaraion of X hides class member
 4522 - multiple assignment operators specified
 4530 - exception mismatch
 4611 - interaction between '_setjmp' and C++ object destruction is non-portable
 4702 - unreachable code
 4706 - assignment within conditional expression
 4800 - forcing value to bool (performance warning)
 4819 - The file contains a character that cannot be represented in the current code page
 4838 - conversion from X to Y requires a narrowing conversion
 4996 - POSIX name deprecated

 Linker warning
 4221 - This object file does not define any previously undefined public symbols, so it will not be used by any link operation that consumes this library

Prefast:
 28125 - function X must be called in try/except (InitializeCriticalSection)
 28252 - Inconsistent annotation
 28253 - Inconsistent annotation
--]]

-- Where premake writes the generated files, relative to the repo root.
-- Raw command strings and linkoptions below need the way back explicitly
-- (rootDir / rootDirWin), premake only rewrites real path arguments.
ninjaDir = ".work/ninja"
rootDir = ".."
rootDirWin = ".."
if _ACTION == "ninja" then
  rootDir = "../.."
  rootDirWin = "..\\.."
end

newoption {
  trigger = "with-clang",
  description = "use clang-cl.exe instead of cl.exe"
}

newoption {
  trigger = "zlib-ng",
  description = "Build a-zlib with zlib-ng in compatibility mode"
}

-- bin/premake5 --zlib-ng vs2022 selects zlib-ng. Regenerate without the flag to restore zlib.
local useZlibNg = _OPTIONS["zlib-ng"]
local zlibInclude = useZlibNg and ".work/zlib-ng" or "ext/a-zlib"

-- TODO: test this option
-- usestandardpreprocessor 'On'

-- TODO: try appmanifest
-- files { "hello.appxmanifest" }
-- https://github.com/premake/premake-core/pull/1750/files

include("premake5.files.lua")

-- MSVC runs per-file CustomBuild (our NASM .asm steps) sequentially unless the
-- item has BuildInParallel=true. With that metadata set, Microsoft.CppCommon.targets
-- uses ParallelCustomBuild (same idea as /MP for ClCompile). Harmless for projects
-- that have no CustomBuild items.
require("vstudio")
premake.override(premake.vstudio.vc2010.elements, "itemDefinitionGroup", function(base, cfg)
  local calls = base(cfg)
  table.insert(calls, function(_cfg)
    premake.push("<CustomBuild>")
    premake.w("<BuildInParallel>true</BuildInParallel>")
    premake.pop("</CustomBuild>")
  end)
  return calls
end)

-- this is meant to make the binary win7 compatible but
-- does't seem to work
function winver7_defines()
  defines {
    "WIN32",
    "_WIN32",
    -- https://docs.microsoft.com/en-us/cpp/porting/modifying-winver-and-win32-winnt?view=vs-2019
    "WINVER=0x0601", -- force not using API not available in Win7
    "_WIN32_WINNT=0x0601",
     "NTDDI_VERSION=0x06010000"
  }

  -- v143 is the last that supports windows 7
  toolset "v143"   -- this is the official way in recent Premake versions

  -- ...but only x86 / x64 need to run on Windows 7, and the v143 ARM64 tools
  -- are not on the GitHub windows-2025-vs2026 runner image (MSB8020), which is
  -- what the daily build hits. ARM64 never had a Windows 7 to support, so build
  -- it with the VS 2026 toolset that is there. That toolset is v145 -- the
  -- v180 in the MSBuild path is the targets-directory version, not a toolset
  -- name (MSBuild\Microsoft\VC\v180\Platforms\ARM64\PlatformToolsets\v145).
  filter "platforms:arm64"
  toolset "v145"
  filter {}
end

function winver_latest_defines()
  defines {
    "WIN32",
    "_WIN32",
    -- https://docs.microsoft.com/en-us/cpp/porting/modifying-winver-and-win32-winnt?view=vs-2019
    "WINVER=0x0605",
    "_WIN32_WINNT=0x0603"
  }
end

function winver_defines()
  winver7_defines()
  -- winver_latest_defines()
end

-- Build scripts pass PRE_RELEASE_VER, GIT_COMMIT_ID, BUILT_ON etc. (see
-- src/shared/Version.h) as msbuild /p:SumatraBuildDefines=A=1%3BB=2
-- Unescape turns %3B back into the ";" that splits the defines.
function build_defines()
  filter { "action:vs*" }
  defines { "$([MSBuild]::Unescape($(SumatraBuildDefines)))" }
  filter {}
end

-- WebView2 (manual viewer, SimpleBrowserWindow, BrowserDocView). gui/*.cpp is
-- included via gui_files() in premake5.files.lua.
-- ext/webview2 has the SDK headers plus our own replacement for the NuGet
-- package's WebView2LoaderStatic.lib
function webview_conf()
  includedirs { "ext/webview2" }
  files { "ext/webview2/WebView2Loader.cpp" }
end

-- to make debug builds faster, we compile stable libraries (freetype, libjpeg etc.)
-- in release mode even in debug builds
function mixed_dbg_rel_conf()
  editandcontinue "Off"

  -- same as in optimized_conf()
  runtime "Release"
  defines { "_HAS_ITERATOR_DEBUGGING=0" }

  filter "configurations:Debug"
  defines { "DEBUG" }

  filter "configurations:DebugFull"
  defines { "DEBUG" }

  filter "configurations:Release*"
  defines { "NDEBUG" }
  optimize "Size"

  -- asan builds: no ltcg
  filter { "configurations:Release*", "platforms:x86 or x64 or arm64" }
  linktimeoptimization "On"
  filter {}
end

-- config for stable libraries where debug build is done with optimization
function optimized_conf()
  editandcontinue "Off"
  optimize "Size"

  -- we mix Deubg / Release compilation between projects
  -- but all linked modules have to use the same type
  -- of c libraries, so we use release C libs
  -- and we disable C++ iterator debugging because it also
  -- must be consistent across modules
  runtime "Release"
  defines { "_HAS_ITERATOR_DEBUGGING=0" }

  filter "configurations:DebugFull"
  defines { "DEBUG" }

  filter "configurations:Debug or Release or ReleaseAnalyze or Profile"
  undefines { "DEBUG" }
  defines { "NDEBUG" }
  filter {}

  filter { "configurations:Release*", "platforms:x86 or x64 or arm64" }
  linktimeoptimization "On"
  filter {}
end

-- override the size optimization (set by optimized_conf / mixed_dbg_rel_conf)
-- with speed optimization for Release builds. Use for CPU-bound codec/render
-- libraries where decode/render speed matters more than a few KB of code size.
function favor_speed()
  filter "configurations:Release*"
  optimize "Speed"
  filter {}
end

-- /O2 for individual translation units that on the hot path.
-- This is more targeted than favor_speed() which can increase 
-- binary size more than desired.
function favor_speed_files(files)
  for _, f in ipairs(files) do
    filter { "files:" .. f, "configurations:Release", "platforms:not x64_asan" }
    optimize "Speed"
    enablepch "Off"
  end
  filter {}
end

-- per-workspace setting that differ in clang-cl.exe vs cl.exe builds
function clang_conf()
  filter "options:with-clang"
      location "vs2022-clang"
      toolset "clang"
      buildoptions { "-fms-compatibility", "-fms-extensions", "-Wno-microsoft-include", "-march=x86-64-v3", "-maes" }

      warnings "Off"
      exceptionhandling "On"
  filter {}

  filter { 'options:not with-clang' }
      warnings "Extra"
      exceptionhandling "Off"
  filter {}
end

function warnings_as_errors()
  filter { "configurations:not ReleaseAnalyze", "options:not with-clang" }
      fatalwarnings { "All" }
  filter {}
end

-- MSVC /callcap inserts _CAP_Enter_Function/_CAP_Exit_Function at every
-- function entry/exit (x86/x64), after the prologue, with the function
-- address as the argument. Hooks live in uninstrumented base (PerfLog.cpp).
function perf_log_hooks()
  filter { "configurations:Profile", "platforms:x86 or x64 or x64_asan" }
    buildoptions { "/callcap" }
  filter {}
end

-- Generate the unprefixed Windows compatibility headers from upstream's
-- templates. Keep them out of ext/ and don't invalidate objects on every run.
if useZlibNg then
  os.mkdir(zlibInclude)
  local function header(name, suffix)
    local f = assert(io.open("ext/zlib-ng/" .. name .. suffix, "rb"))
    local data = f:read("*a"):gsub("@ZLIB_SYMBOL_PREFIX@", "")
    f:close()
    local dst = zlibInclude .. "/" .. name
    f = io.open(dst, "rb")
    if f then
      local old = f:read("*a")
      f:close()
      if old == data then return end
    end
    f = assert(io.open(dst, "wb"))
    f:write(data)
    f:close()
  end
  header("gzread_mangle.h", ".in")
  header("zlib.h", ".in")
  header("zconf.h", ".in")
  header("zlib_name_mangling.h", ".empty")
end

-- add to a project that links zlib
function links_zlib()
  links { "a-zlib" }
end

function links_base_win()
  links {
    "advapi32", "kernel32", "user32", "gdi32", "comdlg32", "shell32", "windowscodecs", "comctl32", "msimg32",
    "winspool", "urlmon", "gdiplus", "ole32", "oleAut32", "shlwapi", "version", "crypt32",
  }
end

-- add to a project that needs to see zlib headers
function uses_zlib()
  includedirs { zlibInclude }
end

-- out/<cfg>/ holds only shipping binaries (*.exe, *.dll, *.pdb). Everything
-- else (.obj, .lib, .map, .exp, .ilk, static-lib .pdb, ...) lives under obj-s
-- (static SumatraPDF.exe chain) or obj (SumatraPDF-dll / libsumatrapdf chain) so the
-- two flavors never share intermediates.
local function for_each_out_config(fn)
  fn("platforms:x86", "configurations:Release", "out/rel32")
  fn("platforms:x86", "configurations:ReleaseAnalyze", "out/rel32_prefast")
  fn("platforms:x86", "configurations:Debug", "out/dbg32")
  fn("platforms:x86", "configurations:DebugFull", "out/dbgfull32")
  fn("platforms:x86", "configurations:Profile", "out/prf32")
  fn("platforms:x64", "configurations:Release", "out/rel64")
  fn("platforms:x64", "configurations:ReleaseAnalyze", "out/rel64_prefast")
  fn("platforms:x64", "configurations:Debug", "out/dbg64")
  fn("platforms:x64", "configurations:DebugFull", "out/dbgfull64")
  fn("platforms:x64", "configurations:Profile", "out/prf64")
  fn("platforms:x64_asan", "configurations:Release", "out/rel64_asan")
  fn("platforms:x64_asan", "configurations:ReleaseAnalyze", "out/rel64_prefast_asan")
  fn("platforms:x64_asan", "configurations:Debug", "out/dbg64_asan")
  fn("platforms:x64_asan", "configurations:DebugFull", "out/dbgfull64_asan")
  fn("platforms:x64_asan", "configurations:Profile", "out/prf64_asan")
  fn("platforms:arm64", "configurations:Release", "out/arm64")
  fn("platforms:arm64", "configurations:ReleaseAnalyze", "out/arm64_prefast")
  fn("platforms:arm64", "configurations:Debug", "out/dbgarm64")
  fn("platforms:arm64", "configurations:DebugFull", "out/dbgfullarm64")
  fn("platforms:arm64", "configurations:Profile", "out/prfarm64")
  filter {}
end

-- Premake normally appends %{cfg.platform}/%{cfg.buildcfg}/%{prj.name} to objdir;
-- the ! prefix disables that because out/<cfg> already encodes platform + config.
local function project_objdir(outDir, subdir)
  objdir("!" .. outDir .. "/" .. subdir .. "/%{prj.name}")
end

function static_intermediate_dirs()
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    targetdir(outDir .. "/obj-s")
    project_objdir(outDir, "obj-s")
  end)
end

function dll_intermediate_dirs()
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    targetdir(outDir .. "/obj")
    project_objdir(outDir, "obj")
  end)
end

function static_app_objdir()
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    project_objdir(outDir, "obj-s")
  end)
end

function dll_app_objdir()
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    project_objdir(outDir, "obj")
  end)
end

-- precompiled header for base/Base.h (~10% of compile time). base/Base.h is the
-- first include in almost every .cpp, so precompiling it speeds up clean builds.
-- Files that don't include it at all (external code, .c files) opt out via
-- enablepch "Off".
function setup_base_pch()
  pchheader "base/Base.h"
  pchsource "src/BasePch.cpp"
  files { "src/BasePch.cpp" }
  filter { "files:ext/**" }
    enablepch "Off"
  filter { "files:**.c" }
    enablepch "Off"
  filter { "files:src/shared/LinkFollow.cpp" }
    enablepch "Off"
  filter { "files:src/shared/OverlayScrollbarCommon.cpp" }
    enablepch "Off"
  filter { "files:src/shared/AIChatCommon.cpp" }
    enablepch "Off"
  filter { "files:src/shared/IssueReport.cpp" }
    enablepch "Off"
  filter { "files:src/shared/ReadingBar.cpp" }
    enablepch "Off"
  filter { "files:src/shared/Selection.cpp" }
    enablepch "Off"
  filter { "files:src/shared/ImageReplace.cpp" }
    enablepch "Off"
  filter { "files:src/shared/SelectionHandlers.cpp" }
    enablepch "Off"
  filter { "files:src/shared/SelectTextKeyboard.cpp" }
    enablepch "Off"
  filter {}
end

function static_linker_intermediates()
  mapfile "Off"
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    linkoptions('/IMPLIB:"' .. rootDir .. '/' .. outDir .. '/obj-s/%{prj.name}.lib"')
    linkoptions('/MAP:"' .. rootDir .. '/' .. outDir .. '/obj-s/%{prj.name}.map"')
  end)
end

function dll_linker_intermediates()
  mapfile "Off"
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    linkoptions('/IMPLIB:"' .. rootDir .. '/' .. outDir .. '/obj/%{prj.name}.lib"')
    linkoptions('/MAP:"' .. rootDir .. '/' .. outDir .. '/obj/%{prj.name}.map"')
  end)
end

-- SharedLib (.dll) projects: intermediates under obj/, but ship the .dll/.pdb
-- in out/<cfg>/.
function dll_shared_lib_dirs()
  dll_intermediate_dirs()
  mapfile "Off"
  for_each_out_config(function(platform, config, outDir)
    filter { platform, config }
    linkoptions('/OUT:"' .. rootDir .. '/' .. outDir .. '/%{prj.name}.dll"')
    linkoptions('/PDB:"' .. rootDir .. '/' .. outDir .. '/%{prj.name}.pdb"')
    linkoptions('/IMPLIB:"' .. rootDir .. '/' .. outDir .. '/obj/%{prj.name}.lib"')
    linkoptions('/MAP:"' .. rootDir .. '/' .. outDir .. '/obj/%{prj.name}.map"')
  end)
end

workspace "SumatraPDF"
  configurations { "Debug", "DebugFull", "Release", "ReleaseAnalyze", "Profile" }
  platforms { "x86", "x64", "arm64", "x64_asan" }
  startproject "SumatraPDF"
  characterset "Unicode"

  filter "platforms:x86"
    architecture "x86"
  filter {}

  filter "platforms:x64_asan"
    sanitize { "Address" }
    incrementallink("Off")
    editandcontinue "Off"
    -- disablewarnings { "4731" }
  filter {}

  filter "platforms:x64 or x64_asan"
    architecture "x86_64"
    -- strangely this is not set by default for rc.exe
    resdefines { "_WIN64" }
  filter {}

  filter "platforms:arm64"
    architecture "ARM64"
  filter {}

  -- Tracy profiling is opt-in; define it everywhere so `#if IS_TRACY` compiles
  -- without C4668 ("not defined as a preprocessor macro, replacing with 0"),
  -- which is an error under /W4 /WX. Set to 1 to build with Tracy zones.
  defines { "IS_TRACY=0" }
  filter "configurations:Profile"
    defines { "IS_PERF_LOG=1" }
  filter {}

  disablewarnings { "4127", "4189", "4324", "4458", "4522", "4611", "4702", "4800", "6319" }
  -- /utf-8 sets both source and execution charset to UTF-8
  -- fixes compilation on non-English Windows (e.g. Chinese) where
  -- default code page doesn't match source file encoding
  -- /we4840 makes passing Str/TempStr/WStr objects to printf-style varargs an error
  buildoptions { "/utf-8", "/we4840" }

  location "this_is_invalid_location"

  filter "action:vs2022"
    location "vs2022"
  filter {}

  filter "action:ninja"
    location(ninjaDir)
  filter {}

  clang_conf()

  filter { "platforms:x86", "configurations:Release" }
    targetdir "out/rel32"
  filter { "platforms:x86", "configurations:ReleaseAnalyze" }
    targetdir "out/rel32_prefast"
  filter { "platforms:x86", "configurations:Debug" }
    targetdir "out/dbg32"
  filter { "platforms:x86", "configurations:DebugFull" }
    targetdir "out/dbgfull32"
  filter { "platforms:x86", "configurations:Profile" }
    targetdir "out/prf32"

  filter { "platforms:x64", "configurations:Release" }
    targetdir "out/rel64"
  filter { "platforms:x64", "configurations:ReleaseAnalyze" }
    targetdir "out/rel64_prefast"
  filter { "platforms:x64", "configurations:Debug" }
    targetdir "out/dbg64"
  filter { "platforms:x64", "configurations:DebugFull" }
    targetdir "out/dbgfull64"
  filter { "platforms:x64", "configurations:Profile" }
    targetdir "out/prf64"
  filter {}

  filter { "platforms:x64_asan", "configurations:Release" }
    targetdir "out/rel64_asan"
  filter { "platforms:x64_asan", "configurations:ReleaseAnalyze" }
    targetdir "out/rel64_prefast_asan"
  filter { "platforms:x64_asan", "configurations:Debug" }
    targetdir "out/dbg64_asan"
  filter { "platforms:x64_asan", "configurations:DebugFull" }
    targetdir "out/dbgfull64_asan"
  filter { "platforms:x64_asan", "configurations:Profile" }
    targetdir "out/prf64_asan"
  filter {}

  filter { "platforms:arm64", "configurations:Release" }
    targetdir "out/arm64"
  filter { "platforms:arm64", "configurations:ReleaseAnalyze" }
    targetdir "out/arm64_prefast"
  filter { "platforms:arm64", "configurations:Debug" }
    targetdir "out/dbgarm64"
  filter { "platforms:arm64", "configurations:DebugFull" }
    targetdir "out/dbgfullarm64"
  filter { "platforms:arm64", "configurations:Profile" }
    targetdir "out/prfarm64"
  filter {}

  -- https://github.com/premake/premake-core/wiki/symbols
  -- https://blogs.msdn.microsoft.com/vcblog/2016/10/05/faster-c-build-cycle-in-vs-15-with-debugfastlink/
  symbols "FastLink"
  filter { "configurations:Release or Profile" }
    symbols "Full"
  filter {}

  -- enable string pooling (/GF) in all configs; optimized builds get it via
  -- optimize, but debug builds don't, which would duplicate identical string
  -- literals (e.g. StrL("...")) per use site instead of merging them
  stringpooling "On"

  staticruntime "On"
  -- https://github.com/premake/premake-core/wiki/flags
  multiprocessorcompile("On")
  mapfile("On")
  rtti "Off"

  winver_defines()

  project "a-unrar"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C++"
    optimized_conf()
    defines { "UNRAR", "RARDLL", "SILENT" }
    -- os.hpp redefines WINVER, is there a better way?
    disablewarnings { "4005", "4100", "4201", "4211", "4244", "4310", "4389", "4456", "4459", "4505", "4701", "4702", "4706", "4709", "4731", "4828", "4996" }
    exceptionhandling "On"

    includedirs { "ext/a-unrar" }
    files {
      "ext/a-unrar/unrar.cpp", "ext/a-unrar/dll.hpp",
      "ext/a-unrar/version.txt", "ext/a-unrar/license.txt",
    }

  -- chmdec: linked into libsumatrapdf.dll (and static EXE). SumatraPDF.exe /
  -- PdfFilter / PdfPreview import chm_* via libsumatrapdf.def; do not also link here.
  project "chmdec"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines { "_CRT_SECURE_NO_WARNINGS" }
    disablewarnings { "4018", "4244", "4267", "4456", "4996" }
    files { "ext/chmdec/*.c", "ext/chmdec/*.h" }

  -- msdes: d3des with GPL tables from openclit, used by LitDoc.cpp to unseal .lit DRM1.
  -- Linked into libsumatrapdf.dll (and the static EXE); dynamic consumers
  -- import the required functions through libsumatrapdf.def.
  project "msdes"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines { "_CRT_SECURE_NO_WARNINGS" }
    disablewarnings { "4131", "4244" }
    files { "ext/msdes/*.c", "ext/msdes/*.h" }

  -- cmark-gfm: linked into mupdf → libsumatrapdf.dll (md.c + MarkdownToc imports).
  -- Do not also link into SumatraPDF.exe; re-export via libsumatrapdf.def instead.
  project "cmark-gfm"
    dll_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    includedirs { "ext/cmark-gfm/src", "ext/cmark-gfm/extensions", "ext/mupdf/scripts/cmark-gfm" }
    defines { "CMARK_GFM_STATIC_DEFINE", "_CRT_SECURE_NO_WARNINGS" }
    disablewarnings { "4013", "4018", "4090", "4100", "4101", "4127", "4130", "4132", "4146", "4201", "4204", "4232", "4244", "4245", "4267", "4305", "4306", "4310", "4312", "4389", "4456", "4457", "4459", "4505", "4701", "4702", "4706", "4805", "4819", "4996" }
    cmark_gfm_files()

  project "djvudec"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    -- the DjVu decoder is CPU-bound (ZP arithmetic decoder in the JB2 inner
    -- loop), so favor speed over size here (the rest of the tree uses /O1)
    optimize "Speed"
    defines { "_CRT_SECURE_NO_WARNINGS" }
    files { "ext/djvudec/djvu.c", "ext/djvudec/djvu.h" }

  -- zopfli / zopflipng: lossless PNG recompression, used to shrink PNGs we
  -- save (e.g. screenshots) on a background thread
  project "a-zopfli"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C++"
    optimized_conf()
    -- CPU-bound compression loops, favor speed over size
    optimize "Speed"
    defines { "_CRT_SECURE_NO_WARNINGS" }
    disablewarnings { "4018", "4100", "4127", "4244", "4267", "4305", "4334", "4457", "4459", "4477", "4530", "4702", "4996" }
    includedirs { "ext/a-zopfli" }
    files {
      "ext/a-zopfli/zopfli.cpp", "ext/a-zopfli/zopflipng/zopflipng_lib.h",
      "ext/a-zopfli/zopflipng/lodepng/lodepng.h", "ext/a-zopfli/version.txt",
      "ext/a-zopfli/COPYING",
    }

  -- libarchive: linked into mupdf → libsumatrapdf.dll (and into static EXE).
  -- Do not also link into SumatraPDF.exe / PdfFilter / PdfPreview; re-export
  -- the Archive.cpp symbols via libsumatrapdf.def instead (same as cmark-gfm).
  project "a-libarchive"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines {
      "_CRT_SECURE_NO_WARNINGS",
      "LIBARCHIVE_STATIC",
      'PLATFORM_CONFIG_H="config_windows.h"',
    }
    warnings_as_errors()
    disablewarnings { "4018", "4054", "4055", "4090", "4098", "4100", "4127", "4130","4146", "4152", "4200", "4201", "4244", "4245", "4267", "4305", "4389", "4456", "4457", "4701", "4703", "4706", "4996" }
    uses_zlib()
    includedirs { "ext/a-libarchive", "ext/a-libarchive/libarchive" }
    files {
      "ext/a-libarchive/libarchive.c", "ext/a-libarchive/*.h", "ext/a-libarchive/libarchive/*.h",
      "ext/a-libarchive/version.txt", "ext/a-libarchive/COPYING",
    }
    -- bzip2 support for libarchive
    defines { "BZ_NO_STDIO" }
    includedirs { "ext/a-bzip2" }
    files { "ext/a-bzip2/bzip2.c", "ext/a-bzip2/bzlib.h", "ext/a-bzip2/version.txt", "ext/a-bzip2/LICENSE" }
    -- LzmaDec/Bra* for LzSA live in base/exe (not here): installer must extract
    -- libsumatrapdf.dll without calling into the delay-loaded DLL.
    -- liblzma for LZMA/LZMA2/XZ decompression (needed for 7zip support in libarchive)
    defines { "HAVE_CONFIG_H", "LZMA_API_STATIC" }
    includedirs { "ext/liblzma/api", "ext/liblzma/common", "ext/liblzma/check",
                  "ext/liblzma/delta", "ext/liblzma/lz", "ext/liblzma/lzma",
                  "ext/liblzma/rangecoder", "ext/liblzma/simple", "ext/liblzma" }
    files {
      "ext/liblzma/common/alone_decoder.c",
      "ext/liblzma/common/auto_decoder.c",
      "ext/liblzma/common/block_decoder.c",
      "ext/liblzma/common/block_header_decoder.c",
      "ext/liblzma/common/block_util.c",
      "ext/liblzma/common/common.c",
      "ext/liblzma/common/filter_common.c",
      "ext/liblzma/common/filter_decoder.c",
      "ext/liblzma/common/filter_flags_decoder.c",
      "ext/liblzma/common/index.c",
      "ext/liblzma/common/index_decoder.c",
      "ext/liblzma/common/index_hash.c",
      "ext/liblzma/common/stream_decoder.c",
      "ext/liblzma/common/stream_flags_common.c",
      "ext/liblzma/common/stream_flags_decoder.c",
      "ext/liblzma/common/vli_decoder.c",
      "ext/liblzma/common/vli_size.c",
      "ext/liblzma/check/check.c",
      "ext/liblzma/check/crc32_fast.c",
      "ext/liblzma/check/crc64_fast.c",
      "ext/liblzma/lz/lz_decoder.c",
      "ext/liblzma/lzma/lzma_decoder.c",
      "ext/liblzma/lzma/lzma2_decoder.c",
      "ext/liblzma/rangecoder/price_table.c",
      "ext/liblzma/delta/delta_common.c",
      "ext/liblzma/delta/delta_decoder.c",
      "ext/liblzma/simple/simple_coder.c",
      "ext/liblzma/simple/simple_decoder.c",
      "ext/liblzma/simple/x86.c",
    }

  project "a-libwebp"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    disablewarnings { "4204", "4244", "4057", "4245", "4310", "4701" }
    includedirs { "ext/a-libwebp" }
    files {
      "ext/a-libwebp/libwebp.c", "ext/a-libwebp/webp/*.h",
      "ext/a-libwebp/version.txt", "ext/a-libwebp/COPYING",
    }

    -- ARGS = "-Isrc\libdav1d_entrypoint.a.p" "-Isrc" "-I..\src" "-I." "-I.." "-Iinclude\dav1d" "-I..\include\dav1d" "-Iinclude" "-I..\include" "-I..\include\compat\msvc" "-DNDEBUG" "/MD" "/nologo" "/showIncludes" "/utf-8" "/W3" "/O2" "/Gw" "-D_POSIX_C_SOURCE=200112L" "-wd4028" "-wd4090" "-wd4996" "/Fdsrc\libdav1d_entrypoint.a.p\thread_task.c.pdb"

    -- for asm files
    -- build src/libdav1d.a.p/looprestoration_avx2.obj: CUSTOM_COMMAND_DEP ../src/x86/looprestoration_avx2.asm | C$:/Users/kjk/AppData/Local/bin/NASM/nasm.EXE
    -- COMMAND = "C:\Users\kjk\AppData\Local\bin\NASM\nasm.EXE" "-f" "win64" "-I" "C:/Users/kjk/src/dav1d/src/" "-I" "C:/Users/kjk/src/dav1d/build/" "-MQ" "src/libdav1d.a.p/looprestoration_avx2.obj" "-MF" "src/libdav1d.a.p/looprestoration_avx2.obj.ndep" "../src/x86/looprestoration_avx2.asm" "-o" "src/libdav1d.a.p/looprestoration_avx2.obj"

  -- jxldec: JPEG XL decoder amalgamation (replaces libjxl + highway + skcms).
  project "jxldec"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    -- decode is CPU-bound; favor speed over size
    optimize "Speed"
    defines { "_CRT_SECURE_NO_WARNINGS" }
    disablewarnings { "4018", "4100", "4127", "4204", "4244", "4245", "4267", "4389", "4456", "4701", "4702", "4996" }
    files { "ext/jxldec/jxl.c", "ext/jxldec/jxl.h" }

  -- HEIC/HEIF/AVIF decoder amalgamation (replaces libheif). HEVC is pure-C;
  -- AV1 uses dav1d; unci zlib/brotli compression uses a-zlib / brotli at link.
  project "heicdec"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    -- HEVC decode is CPU-bound (CABAC / transform / deblock), favor speed
    optimize "Speed"
    defines {
      "_CRT_SECURE_NO_WARNINGS",
      "HEIC_HAVE_DAV1D",
      "HEIC_HAVE_ZLIB",
      "HEIC_HAVE_BROTLI",
    }
    includedirs { "ext/heicdec", "ext/dav1d/include", zlibInclude, "ext/a-brotli" }
    files { "ext/heicdec/heic.c", "ext/heicdec/heic.h" }

  project "dav1d"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines { "_CRT_SECURE_NO_WARNINGS" }
    -- 32-bit: C only (NASM x86 asm not worth it). x64: full SSE/AVX asm via NASM.
    filter { 'platforms:x86' }
      defines { "ARCH_X86_32=1", "ARCH_X86_64=0", "__SSE2__", "HAVE_ASM=0" }
    filter { 'platforms:x64 or x64_asan' }
      defines { "ARCH_X86_32=0", "ARCH_X86_64=1", "HAVE_ASM=1" }
    filter {}
    disablewarnings { "4057", "4090", "4100", "4152", "4200", "4201", "4244", "4245", "4389", "4456", "4457", "4701", "4703", "4706", "4819", "4996", "5287" }
    includedirs { "ext/dav1d", "ext/dav1d/include" }
    buildoptions { "/std:c11", "/experimental:c11atomics" }
    filter { 'files:**.asm', 'platforms:x64 or x64_asan' }
      buildmessage '%{file.relpath}'
      buildoutputs { '%{cfg.objdir}/%{file.basename}_asm.obj' }
      buildcommands {
        rootDirWin .. '\\bin\\nasm.exe -f win64 -DARCH_X86_64=1 -DARCH_X86_32=0 -D__x86_64__ -DWIN64 -DMSVC -I ' .. rootDir .. '/ext/dav1d/src -I ' .. rootDir .. '/ext/dav1d/include -o "%{cfg.objdir}/%{file.basename}_asm.obj" "%{file.relpath}"'
      }
    filter {}
    dav1d_files()
    filter { 'platforms:x64 or x64_asan' }
      dav1d_x64_files()
    filter {}

  project "a-zlib"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    favor_speed()
    disablewarnings { "4005", "4131", "4244", "4245", "4267", "4996" }
    if useZlibNg then
      uses_zlib()
      includedirs { "ext/zlib-ng" }
      defines { "ZLIB_COMPAT", "WITH_GZFILEOP", "WITH_OPTIM", "NO_FSEEKO", "_CRT_NONSTDC_NO_DEPRECATE" }
      buildoptions { "/std:c11" }
      warnings "Off"
      files { "ext/zlib-ng/*.c", "ext/zlib-ng/arch/generic/*.c" }
      -- Keep the same flat project as a-zlib so switching back leaves no .filters file.
      vpaths { [""] = "ext/zlib-ng/**" }
      -- Runtime dispatch. Only the specialized files may use AVX instructions.
      filter "platforms:x86 or x64 or x64_asan"
        files { "ext/zlib-ng/arch/x86/*.c" }
        defines {
          "X86_FEATURES", "HAVE_CPUID_MS", "X86_HAVE_XSAVE_INTRIN", "X86_SSE2", "X86_SSSE3",
          "X86_SSE41", "X86_SSE42", "X86_PCLMULQDQ_CRC", "X86_AVX2", "X86_AVX512",
          "X86_AVX512VNNI", "X86_VPCLMULQDQ_CRC",
        }
      filter "files:**_avx2.c"
        buildoptions { "/arch:AVX2" }
      filter "files:**_avx512*.c or **_vpclmulqdq.c"
        buildoptions { "/arch:AVX512" }
      filter {}
    else
      zlib_files()
    end

  -- Used by mupdf (linked) and by bench_image.
  project "libjpeg-turbo"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines { "_CRT_SECURE_NO_WARNINGS" }
    disablewarnings { "4013", "4018", "4100", "4244", "4245", "4819" }
    includedirs { "ext/libjpeg-turbo/src" }
    filter { 'files:**.asm', 'platforms:x86' }
      buildmessage '%{file.relpath}'
      buildoutputs { '%{cfg.objdir}/%{file.basename}.obj' }
      buildcommands {
        rootDirWin .. '\\bin\\nasm.exe -f win32 -DWIN32 -I ' .. rootDir .. '/ext/libjpeg-turbo/simd/nasm/ -I ' .. rootDir .. '/ext/libjpeg-turbo/simd/i386/ -o "%{cfg.objdir}/%{file.basename}.obj" "%{file.relpath}"'
      }
    filter {}
    filter { 'files:**.asm', 'platforms:x64 or x64_asan' }
      buildmessage '%{file.relpath}'
      buildoutputs { '%{cfg.objdir}/%{file.basename}.obj' }
      buildcommands {
        rootDirWin .. '\\bin\\nasm.exe -f win64 -DWIN64 -D__x86_64__ -I ' .. rootDir .. '/ext/libjpeg-turbo/simd/nasm/ -I ' .. rootDir .. '/ext/libjpeg-turbo/simd/x86_64/ -o "%{cfg.objdir}/%{file.basename}.obj" "%{file.relpath}"'
      }
    filter {}
    libjpeg_turbo_files()

  project "a-brotli"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    disablewarnings { "4100", "4201", "4456" }
    includedirs { "ext/a-brotli" }
    files {
      "ext/a-brotli/brotli.c", "ext/a-brotli/*.h", "ext/a-brotli/brotli/*.h",
      "ext/a-brotli/version.txt", "ext/a-brotli/LICENSE",
    }

  project "a-gumbo"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    disablewarnings { "4018", "4100", "4132", "4189", "4204", "4244", "4245", "4267",
      "4305", "4306", "4389", "4456", "4701", "4702" }
    includedirs { "ext/a-gumbo" }
    a_gumbo_files()

  project "a-jbig2dec"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines { "_CRT_SECURE_NO_WARNINGS", "HAVE_STRING_H=1", "JBIG_NO_MEMENTO" }
    disablewarnings { "4018", "4100", "4146", "4244", "4267", "4456", "4701" }
    includedirs { "ext/a-jbig2dec" }
    files { "ext/a-jbig2dec/jbig2dec.c", "ext/a-jbig2dec/jbig2.h", "ext/a-jbig2dec/version.txt" }

  project "a-openjpeg"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    disablewarnings { "4005", "4100", "4127", "4244", "4310", "4389", "4456", "4702" }
    defines { "_CRT_SECURE_NO_WARNINGS", "USE_JPIP", "OPJ_STATIC", "OPJ_EXPORTS" }
    includedirs { "ext/a-openjpeg" }
    files {
      "ext/a-openjpeg/openjpeg.c", "ext/a-openjpeg/*.h",
      "ext/a-openjpeg/version.txt", "ext/a-openjpeg/LICENSE",
    }

  project "a-freetype"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines {
      "FT2_BUILD_LIBRARY",
      "FT_CONFIG_MODULES_H=\"slimftmodules.h\"",
      "FT_CONFIG_OPTIONS_H=\"slimftoptions.h\"",
    }
    disablewarnings { "4018", "4100", "4101", "4244", "4267", "4312", "4701", "4706", "4996" }
    includedirs { "ext/mupdf/scripts/freetype", "ext/a-freetype/include", "ext/a-brotli" }
    files {
      "ext/a-freetype/freetype.c", "ext/a-freetype/include/**.h",
      "ext/a-freetype/version.txt", "ext/a-freetype/LICENSE.TXT",
    }

  project "a-lcms2"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    disablewarnings { "4100", "4244", "4996" }
    includedirs { "ext/a-lcms2" }
    files {
      "ext/a-lcms2/lcms2.c", "ext/a-lcms2/*.h",
      "ext/a-lcms2/version.txt", "ext/a-lcms2/LICENSE",
    }

  project "a-harfbuzz"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C++"
    cppdialect "C++latest"
    optimized_conf()
    includedirs { "ext/a-harfbuzz", "ext/mupdf/scripts/freetype", "ext/a-freetype/include" }
    -- one translation unit of templated OpenType tables exceeds the 64k
    -- section limit of the default object file format
    buildoptions { "/bigobj" }
    defines {
      "_CRT_SECURE_NO_WARNINGS",
      "HAVE_FALLBACK=1",
      "HAVE_OT",
      "HAVE_FREETYPE",
      -- plain malloc/free wrappers (src/mupdf/mupdf_load_system_font.c) so that
      -- harfbuzz allocations don't depend on mupdf's thread-local fz_hb_secret
      -- context being set (it's NULL during atexit and when fz_hb_lock/unlock
      -- pairs nest via store scavenging)
      "hb_malloc_impl=sumatra_hb_malloc",
      "hb_calloc_impl=sumatra_hb_calloc",
      "hb_realloc_impl=sumatra_hb_realloc",
      "hb_free_impl=sumatra_hb_free"
    }
    filter "configurations:Debug or DebugFull or Profile"
      defines { "HAVE_ATEXIT" }
    filter {}
    disablewarnings { "4805", "4100", "4146", "4244", "4245", "4267", "4310", "4456", "4457", "4459", "4505", "4701", "4702", "4706", "4996" }
    files {
      "ext/a-harfbuzz/harfbuzz.cc", "ext/a-harfbuzz/*.h", "ext/a-harfbuzz/*.hh",
      "ext/a-harfbuzz/version.txt", "ext/a-harfbuzz/COPYING",
    }

  project "a-mujs"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    includedirs { "ext/a-mujs" }
    disablewarnings { "4090", "4100", "4146", "4310", "4702", "4706" }
    files {
      "ext/a-mujs/mujs.c", "ext/a-mujs/mujs.h",
      "ext/a-mujs/version.txt", "ext/a-mujs/COPYING",
    }

  project "a-extract"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    disablewarnings {
      "4005", "4100", "4127", "4130", "4201", "4245", "4310", "4389", "4456", "4457", "4701", "4996"
    }
    includedirs { "ext/a-extract" }
    uses_zlib()
    -- mupdf provides memento.obj; skip extract's amalgamated memento body so the
    -- final link of libsumatrapdf.dll / SumatraPDF-static does not LNK4006 Memento
    defines { "EXTRACT_NO_OWN_MEMENTO" }
    files {
      "ext/a-extract/extract.c", "ext/a-extract/memento.h",
      "ext/a-extract/extract/*.h", "ext/a-extract/version.txt",
    }

  -- OCR and barcodes (#5446), built the way mupdf's own win32 projects do.
  -- leptonica: no image codecs, memory through mupdf's allocator
  project "leptonica"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    optimized_conf()
    defines {
      "_CRT_SECURE_NO_WARNINGS", "HAVE_LEPTONICA", "LEPTONICA_INTERCEPT_ALLOC=1",
      "HAVE_LIBPNG=0", "HAVE_LIBTIFF=0", "HAVE_LIBJPEG=0", "HAVE_LIBZ=0", "HAVE_LIBGIF=0",
      "HAVE_LIBUNGIF=0", "HAVE_LIBWEBP=0", "HAVE_LIBWEBP_ANIM=0", "HAVE_LIBJP2K=0",
    }
    warnings "Off"
    includedirs { "ext/leptonica/src", "ext/mupdf/include", "ext/mupdf/scripts/tesseract" }
    leptonica_files()

  -- tesseract: the LSTM engine only (DISABLED_LEGACY_ENGINE), no debug UI.
  -- The SIMD kernels are picked at run time by cpuid; the x86 defines let
  -- their files compile
  project "tesseract"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C++"
    cppdialect "C++20"
    optimized_conf()
    exceptionhandling "On"
    rtti "On"
    defines {
      "_CRT_SECURE_NO_WARNINGS", "HAVE_LEPTONICA", "HAVE_TESSERACT", "TESSERACT_IMAGEDATA_AS_PIX",
      "TESSERACT_DISABLE_DEBUG_FONTS", "GRAPHICS_DISABLED", "DISABLED_LEGACY_ENGINE",
    }
    filter { "platforms:x86 or x64 or x64_asan" }
    defines { "HAVE_AVX", "HAVE_AVX2", "HAVE_SSE4_1", "HAVE_FMA", "__AVX__", "__AVX2__", "__FMA__", "__SSE4_1__" }
    filter {}
    warnings "Off"
    includedirs { "ext/tesseract/include", "ext/tesseract/src/api", "ext/tesseract/src/arch", "ext/tesseract/src/ccmain", "ext/tesseract/src/ccstruct", "ext/tesseract/src/ccutil", "ext/tesseract/src/classify", "ext/tesseract/src/dict", "ext/tesseract/src/lstm", "ext/tesseract/src/textord", "ext/tesseract/src/viewer", "ext/tesseract/src/wordrec", "ext/tesseract/src/cutil", "ext/leptonica/src", "ext/mupdf/include", "ext/mupdf/scripts/tesseract" }
    tesseract_files()

  -- zxing-cpp reads barcodes, zint writes them
  project "zxing"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C++"
    cppdialect "C++20"
    optimized_conf()
    exceptionhandling "On"
    rtti "On"
    defines {
      "_CRT_SECURE_NO_WARNINGS", "ZXING_INTERNAL", "ZXING_USE_ZINT", "ZXING_EXPERIMENTAL_API", "ZINT_NO_PNG",
      "HAVE_ZXINGCPP", "FZ_ENABLE_BARCODE=1",
    }
    warnings "Off"
    includedirs { "ext/zxing-cpp/core/src", "ext/mupdf/scripts/zxing-cpp", "ext/zint/backend", "ext/mupdf/include" }
    zxing_files()

  project "mupdf"
    cppdialect "C++latest"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C"
    mixed_dbg_rel_conf()
    favor_speed_files {
      "ext/mupdf/source/pdf/pdf-cmap.c", "ext/mupdf/source/pdf/pdf-lex.c",
      "ext/mupdf/source/fitz/document.c", "ext/mupdf/source/pdf/pdf-object.c",
      "ext/mupdf/source/fitz/stext-device.c", "ext/mupdf/source/fitz/geometry.c",
      "ext/mupdf/source/pdf/pdf-unicode.c", "ext/mupdf/source/pdf/pdf-op-run.c",
      "ext/mupdf/source/pdf/pdf-interpret.c", "ext/mupdf/source/pdf/pdf-metrics.c",
      "ext/mupdf/source/fitz/strtof.c", "ext/mupdf/source/fitz/memory.c",
    }
    -- for openjpeg, OPJ_STATIC is alrady defined in load-jpx.c
    -- so we can't double-define it
    defines { "USE_JPIP", "OPJ_EXPORTS", "HAVE_LCMS2MT=1", "HAVE_WEBP=1" }
    defines { "OPJ_STATIC", "SHARE_JPEG" }
    -- built-in fonts come from the loader (embedded pak, then cache, then
    -- fonts_map.c). Droid Sans Fallback for CJK; noto_sumatra.c adds Source Han per language
    defines { "TOFU_CJK_LANG" }
    defines { "FZ_ENABLE_PDF=1", "FZ_ENABLE_SVG=1", "FZ_ENABLE_BROTLI=1", "FZ_ENABLE_BARCODE=1", "FZ_ENABLE_JS=1", "FZ_ENABLE_HYPHEN=0", "FZ_ENABLE_MD=1" }
    defines { "HAVE_LIBARCHIVE", "LIBARCHIVE_STATIC" }
    defines { "HAVE_LEPTONICA", "HAVE_TESSERACT", "HAVE_ZXINGCPP" }

    filter { "platforms:arm64" }
    defines { "ARCH_HAS_NEON=1" }
    filter {}

    disablewarnings {
      "4005", "4013", "4018", "4057", "4100", "4115", "4130", "4132", "4146", "4200", "4204", "4206", "4210",
      "4245", "4267", "4295", "4305", "4389", "4456", "4457", "4703", "4706", "4819", "5286"
    }
    -- force including ext/mupdf/scripts/openjpeg/opj_config_private.h
    -- with our build over-rides

    uses_zlib()
    includedirs {
      "src",
      "src/mupdf",
      "src/shared/mupdf",
      "ext/mupdf/source/fitz",
      "ext/jxldec",
      "ext/mupdf/include",
      "ext/mupdf/generated",
      "ext/a-jbig2dec",
      "ext/libjpeg-turbo/src",
      "ext/a-openjpeg",
      "ext/mupdf/scripts/freetype",
      "ext/a-freetype/include",
      "ext/a-mujs",
      "ext/a-brotli",
      "ext/cmark-gfm/src",
      "ext/cmark-gfm/extensions",
      "ext/mupdf/scripts/cmark-gfm",
      "ext/a-harfbuzz",
      "ext/a-lcms2",
      "ext/a-gumbo",
      "ext/a-extract",
      "ext/a-libarchive",
      "ext/a-libwebp",
    }

    mupdf_files()
    -- Third-party code lives in its own static libs; link them so libsumatrapdf.dll
    -- / SumatraPDF-static pick them up via project references.
    links {
      "cmark-gfm", "a-mujs", "a-extract", "a-harfbuzz", "a-freetype", "a-brotli",
      "a-lcms2", "a-openjpeg", "a-jbig2dec", "libjpeg-turbo", "a-libarchive", "a-gumbo", "jxldec",
      "tesseract", "leptonica", "zxing",
    }

    -- mupdf
    -- this fixes "NAN" is not a constant in some version of msvc
    -- without this it's #define _UCRT_NAN (__ucrt_int_to_float(0x7FC00000))
    -- CMARK_GFM_STATIC_DEFINE: md.c includes cmark-gfm headers; we link the
    -- cmark-gfm static lib into this project so libsumatrapdf.dll contains cmark
    -- (and re-exports MarkdownToc's symbols via libsumatrapdf.def).
    defines { "_UCRT_NOISY_NAN", "CMARK_GFM_STATIC_DEFINE" }

  project "libsumatrapdf"
    build_defines()
    dll_shared_lib_dirs()
    kind "SharedLib"
    language "C"
    optimized_conf()
    disablewarnings { "4206", "4701", "4702" }
    defines { "FZ_ENABLE_PDF=1", "FZ_ENABLE_SVG=1", "FZ_ENABLE_BROTLI=1", "FZ_ENABLE_BARCODE=1", "FZ_ENABLE_JS=1", "FZ_ENABLE_HYPHEN=0", "FZ_ENABLE_MD=1" }

    filter { "platforms:arm64" }
    defines { "ARCH_HAS_NEON=1" }
    filter {}

    -- premake has logic in vs2010_vcxproj.lua that only sets PlatformToolset
    -- if there is a c/c++ file, so we add a no-op cpp file to force This logic
    includedirs { "src/shared" }
    files { "src/libsumatrapdf.rc", "src/libsumatrapdf.def", "src/no_op_for_premake.cpp", "src/LibsumatrapdfDll.cpp" }
    implibname "libsumatrapdf"
    linkoptions { "/DEF:" .. rootDirWin .. "\\src\\libsumatrapdf.def", "-IGNORE:4701", "-IGNORE:4702" }
    links_zlib()
    -- image codecs + their transitive deps are part of this DLL only; consumers
    -- (SumatraPDF, PdfPreview, …) import the few needed symbols via libsumatrapdf.def
    -- and must not also link libwebp/jxldec/heicdec/dav1d/brotli.
    -- brotli is required by freetype (via mupdf) and by heicdec.
    -- unrar: static lib kept as its own project; linked only into this DLL (and
    -- static EXE). Archive.cpp RAR* APIs are re-exported via libsumatrapdf.def so
    -- SumatraPDF / PdfFilter / PdfPreview do not carry a second copy.
    -- chmdec: same pattern — ChmFile / -dump-chm import chm_* via libsumatrapdf.def.
    -- msdes: LitDoc imports deskey/des through libsumatrapdf.def.
    -- unrar is C++ with exceptions; keep them enabled so the DLL can host it.
    exceptionhandling "On"
    links {
      "mupdf", "tesseract", "leptonica", "zxing", "djvudec", "a-libwebp", "dav1d", "heicdec", "jxldec", "a-brotli", "a-unrar", "chmdec", "msdes",
      "a-libarchive", "cmark-gfm", "a-gumbo",
      "a-mujs", "a-extract", "a-harfbuzz", "a-freetype", "a-lcms2", "a-openjpeg", "a-jbig2dec", "libjpeg-turbo",
    }
    links {
      "advapi32", "kernel32", "user32", "gdi32", "comdlg32",
      "shell32", "windowscodecs", "comctl32", "msimg32",
      "winspool", "urlmon", "gdiplus", "ole32",
      "oleAut32", "shlwapi", "version", "crypt32"
    }

  project "base"
    static_intermediate_dirs()
    kind "StaticLib"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    warnings_as_errors()
    filter "configurations:ReleaseAnalyze"
    -- TODO: somehow /analyze- is default which creates warning about
    -- over-ride from cl.exe. Don't know how to disable the warning
    buildoptions { "/analyze" }
    disablewarnings { "28125", "28252", "28253" }
    filter {}

    -- QITABENT in shlwapi.h has incorrect definition and causes 4838
    disablewarnings { "4100", "4457", "4838" }
    uses_zlib()
    defines { "LIBARCHIVE_STATIC" }
    includedirs { "src", "ext/lzma/C", "ext/a-libarchive" }
    base_files()
    -- LzSA decoder (LzmaDecode + x86 BCJ) for LzmaSimpleArchive. Not in
    -- libsumatrapdf/libarchive so the installer can extract without the delay-loaded DLL.
    files { "ext/lzma/C/Bra86.c", "ext/lzma/C/LzmaDec.c" }
    filter { "files:ext/lzma/C/**" }
      enablepch "Off"
    filter {}
    setup_base_pch()

    filter { "files:src/shared/PerfLog_x64.asm" }
      buildmessage '%{file.relpath}'
      buildoutputs { '%{cfg.objdir}/%{file.basename}_asm.obj' }
      buildcommands {
        rootDirWin .. '\\bin\\nasm.exe -f win64 -o "%{cfg.objdir}/%{file.basename}_asm.obj" "%{file.relpath}"'
      }
    filter {}
    filter { "configurations:Profile", "platforms:x64 or x64_asan" }
      files { "src/shared/PerfLog_x64.asm" }
    filter {}

---- executables

  project "test_engines"
    static_app_objdir()
    static_linker_intermediates()
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    -- FZ_UNUSED is a no-op outside gcc/clang, so mupdf's headers trip 4100;
    -- every other project including them disables it too
    disablewarnings { "4100", "4838" }
    includedirs { "src", "ext/djvudec", "ext/a-libarchive", "ext/a-unrar", "ext/mupdf/include" }
    includedirs { "ext/heicdec", "ext/a-libwebp", "ext/jxldec", "ext/msdes" }
    test_engines_files()
    links_zlib()
    -- static link (no libsumatrapdf.dll): same image-codec set as libsumatrapdf.dll
    links { "base", "djvudec", "a-libarchive", "a-unrar", "mupdf", "tesseract", "leptonica", "zxing" }
    links { "a-libwebp", "dav1d", "heicdec", "jxldec", "a-brotli" }
    -- LitDoc.cpp: DES decryption of DRM-free .lit sections, LZX section decompression
    links { "msdes", "chmdec" }
    links {
      "gdiplus", "gdi32", "user32", "comctl32", "shlwapi", "Version", "shcore", "wintrust", "crypt32", "shell32", "ole32", "oleAut32", "urlmon",
      "windowscodecs"
    }

  -- Image decode microbench: native lib vs WIC vs GDI+ (-jpeg / -webp / -avif / -heif / -jxl)
  project "bench_image"
    static_app_objdir()
    static_linker_intermediates()
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    disablewarnings { "4611", "4838" } -- setjmp / C++ destruction; QITABENT
    includedirs {
      "src", "ext/libjpeg-turbo/src", "ext/a-libwebp", "ext/heicdec",
      "ext/jxldec",
    }
    bench_image_files()
    setup_base_pch()
    -- heicdec needs dav1d (AV1), a-zlib / brotli (unci compressed HEIC)
    links {
      "base", "libjpeg-turbo", "a-libwebp", "heicdec", "dav1d", "a-zlib",
      "jxldec", "a-brotli",
    }
    links {
      "gdiplus", "gdi32", "user32", "comctl32", "shlwapi", "Version",
      "ole32", "oleAut32", "windowscodecs", "shcore", }

  -- small console app that loads PdfPreview.dll and saves a thumbnail as PNG
  project "preview_test"
    static_app_objdir()
    static_linker_intermediates()
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    disablewarnings { "4838" }
    includedirs { "src" }
    preview_test_files()
    setup_base_pch()
    links { "base" }
    links {
      "gdiplus", "gdi32", "user32", "ole32", "shell32", "shlwapi", "uuid",
    }

  -- minimal host for SumatraPDF -plugin mode (see src/tools/plugin-test.cpp)
  project "plugin-test"
    static_app_objdir()
    static_linker_intermediates()
    kind "WindowedApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    disablewarnings { "4838" }
    includedirs { "src" }
    plugin_test_files()
    setup_base_pch()
    links { "base" }
    links {
      "gdiplus", "gdi32", "user32", "comctl32", "shell32", "shlwapi", "Version",
      "ole32", "oleAut32",
    }

  -- native log viewer: the pipe server side of src/SumatraLog.cpp. GUI app,
  -- links the base static lib for its string / container / win helpers.
  project "logview"
    static_app_objdir()
    static_linker_intermediates()
    kind "WindowedApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    disablewarnings { "4838" }
    includedirs { "src" }
    logview_files()
    setup_base_pch()
    links { "base" }
    links {
      "gdiplus", "gdi32", "user32", "comctl32", "shlwapi", "Version", "shcore", "wintrust", "crypt32", "shell32", "ole32", "oleAut32", "uxtheme",
    }

  -- LzSA archive tool (packs installer payloads / PDBs, see LzmaSimpleArchive.cpp).
  -- Self-contained with the default zlib. Share the SIMD build of zlib-ng.
  project "MakeLZSA"
    static_app_objdir()
    static_linker_intermediates()
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    -- 4456/4457: shadowing; 4005/4131/4244/4245/4267/4996: third-party LZMA/zlib C
    disablewarnings { "4005", "4131", "4244", "4245", "4267", "4456", "4457", "4838", "4996" }
    includedirs { "src", "ext/lzma/C" }
    -- build the LZMA encoder single-threaded (avoids LzFindMt/MtCoder/Threads)
    defines { "Z7_ST" }
    makelzsa_files()
    if useZlibNg then
      links_zlib()
    else
      zlib_files()
    end
    uses_zlib()
    links { "shlwapi", "version", "comctl32", "crypt32", "wintrust" }

  -- small console app that runs SumatraPDF.exe's command line (the mupdf tools,
  -- cli, ...) from cmd.exe / PowerShell: it sends the args to SumatraPDF.exe
  -- over a named pipe and relays its stdout / stderr (src/ToolPipe.h). Plain
  -- Win32, no libsumatrapdf.dll. It's embedded in SumatraPDF.exe's
  -- IDR_EMBEDDED_PAK (see the embedded.lzsa prebuild).
  project "sumatrapdf-tool"
    build_defines()
    dll_app_objdir()
    dll_linker_intermediates()
    kind "ConsoleApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    includedirs { "src" }
    sumatrapdf_tool_files()
    links { "shell32" }

  project "PdfFilter"
    build_defines()
    dll_shared_lib_dirs()
    kind "SharedLib"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    disablewarnings { "4100", "4838" }
    defines { "HAVE_LIBARCHIVE", "LIBARCHIVE_STATIC" }
    includedirs { "src", "src/gui", "ext/mupdf/include", "ext/a-libarchive" }
    search_filter_files()
    -- libarchive + unrar live in libsumatrapdf.dll (re-exported); do not link second copies
    links { "base", "libsumatrapdf" }
    links_base_win()
    links { "comctl32", "gdiplus", "shlwapi", "version", "wintrust", "crypt32", "delayimp" }
    -- base's Http.cpp comes along with the engines; a filter never fetches anything
    linkoptions { "/DELAYLOAD:winhttp.dll" }

  project "PdfPreview"
    build_defines()
    dll_shared_lib_dirs()
    kind "SharedLib"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    disablewarnings { "4100", "4838" }
    defines { "HAVE_LIBARCHIVE", "LIBARCHIVE_STATIC" }
    -- image codecs (webp/jxl/heic/dav1d) live in libsumatrapdf.dll and are imported
    -- via libsumatrapdf.def; only headers are needed here to compile the readers.
    includedirs {
      "src", "src/gui", "ext/mupdf/include",
      "ext/djvudec", "ext/chmdec",
      "ext/a-libarchive",
      "ext/heicdec", "ext/a-libwebp", "ext/jxldec",
    }
    pdf_preview_files()
    -- djvudec / chmdec / libarchive / unrar live in libsumatrapdf.dll (re-exported);
    -- do not link second copies
    links { "base", "libsumatrapdf" }
    links_base_win()
    links { "delayimp" }
    -- base's Http.cpp comes along with the engines; a preview never fetches anything
    linkoptions { "/DELAYLOAD:winhttp.dll" }
    links { "comctl32", "gdiplus", "msimg32", "shlwapi", "version", "wintrust", "crypt32" }

  -- a single static executable
  project "SumatraPDF-static"
    build_defines()
    static_app_objdir()
    static_linker_intermediates()
    kind "WindowedApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    perf_log_hooks()
    warnings_as_errors()
    entrypoint "WinMainCRTStartup"
    manifest("Off")
    defines { "LIBARCHIVE_STATIC" }
    includedirs { "src", "ext/mupdf/include" }
    includedirs { "ext/synctex", "ext/djvudec", "ext/chmdec", "ext/a-libarchive", "ext/a-zopfli", "ext/msdes" }
    includedirs { "ext/cmark-gfm/src", "ext/cmark-gfm/extensions", "ext/mupdf/scripts/cmark-gfm" }
    includedirs { "ext/heicdec", "ext/a-libwebp", "ext/jxldec" }

    -- MSVC's dynamic asan runtime ignores __asan_default_options/suppressions(),
    -- so asan options can only come from the environment.
    -- windows_hook_legacy_allocators=0: the Windows print dialog (PrintDlgEx ->
    -- Windows.Graphics.Printing / prntvpt) LocalAllocs/LocalFrees and GlobalLocks
    -- in ways asan's legacy-allocator interceptors mishandle, causing false-
    -- positive crashes; disabling that hooking routes them to the real allocators.
    -- the suppressions path must be quoted: asan parses ':' as flag separator, so
    -- an unquoted "C:\..." drive letter breaks parsing
    debugenvs { 'ASAN_OPTIONS=windows_hook_legacy_allocators=0:suppressions="$(SolutionDir)..\\asan.supp"' }

    includedirs { "ext/darkmodelib/include" }
    defines { "_DARKMODELIB_NO_INI_CONFIG", "_DARKMODELIB_CUSTOM_MEM=0x002" }
    darkmodelib_files()

    webview_conf()

    synctex_files()
    gui_files()
    uia_files()
    engines_files()
    favor_speed_files { "src/shared/TextSearch.cpp", "src/shared/EngineMupdf.cpp" }
    sumatrapdf_files()

    setup_base_pch()

    debugdir(".")

    defines { "_CRT_SECURE_NO_WARNINGS" }
    defines { "DISABLE_DOCUMENT_RESTRICTIONS" }
    defines { "CMARK_GFM_STATIC_DEFINE" }

    filter "configurations:ReleaseAnalyze"
    -- TODO: somehow /analyze- is default which creates warning about
    -- over-ride from cl.exe. Don't know how to disable the warning
    buildoptions { "/analyze" }
    disablewarnings { "28125", "28252", "28253" }
    filter {}

    -- for synctex
    disablewarnings { "4100", "4701", "4702", "4703", "4706", "4819", "6324" }
    -- 4244 (possible loss of data) is only needed by the external synctex
    -- code; keep it fatal for our own sources so silent int64->int truncation
    -- doesn't slip through.
    filter { "files:**synctex_parser*.c" }
      disablewarnings { "4244", "4267" }
    filter {}
    uses_zlib()
    includedirs { "ext/synctex" }

    -- for uia
    disablewarnings { "4302", "4311", "4838" }

    links_zlib()
    -- Static libraries do not propagate dependencies through Ninja.
    links {
      "djvudec", "a-libwebp", "dav1d", "heicdec", "jxldec", "a-brotli",
      "mupdf", "tesseract", "leptonica", "zxing", "cmark-gfm", "a-mujs", "a-extract", "a-harfbuzz", "a-freetype", "a-lcms2", "a-openjpeg",
      "a-jbig2dec", "libjpeg-turbo", "a-libarchive", "a-gumbo", "base", "a-unrar", "chmdec", "a-zopfli", "msdes"
    }
    links {
      "comctl32", "delayimp", "gdiplus", "msimg32", "shlwapi", "urlmon",
      "version", "windowscodecs", "uiautomationcore.lib", "uxtheme", "wintrust", "crypt32"
    }
    links_base_win()
    -- this is to prevent dll hijacking
    linkoptions { "/DELAYLOAD:gdiplus.dll /DELAYLOAD:msimg32.dll /DELAYLOAD:shlwapi.dll" }
    linkoptions { "/DELAYLOAD:urlmon.dll" }
    linkoptions { "/DELAYLOAD:uiautomationcore.dll" }
    -- resolve static imports (uxtheme.dll etc.) from System32 only, so that
    -- a DLL planted next to the exe can't be side-loaded (seen in crash reports
    -- with our signed exe re-distributed alongside a fake UxTheme.dll).
    -- skip for x64_asan: ASan needs clang_rt.asan_dynamic-x86_64.dll beside the exe.
    filter "not platforms:x64_asan"
    linkoptions { "/DEPENDENTLOADFLAG:0x800" }
    filter "platforms:x64_asan"
    linkoptions { "/INFERASANLIBS" }
    filter {}
    -- stage translations + markdown-it/pele + manual under out/<cfg>/embedded-static
    -- and pack them into out/<cfg>/embedded-static.lzsa (IDR_EMBEDDED_PAK, path
    -- passed via the EMBEDDED_PAK resdefine). Uses cmd so MSBuild need not have
    -- bun on PATH.
    resdefines { "EMBEDDED_PAK=.\\%{cfg.targetdir}\\embedded-static.lzsa" }
    prebuildcommands {
      "call " .. rootDirWin .. "\\cmd\\pack-embedded-prebuild.cmd %{cfg.targetdir}\\embedded-static %{cfg.targetdir}\\embedded-static.lzsa",
    }

  -- a dll version where most functionality is in libsumatrapdf.dll
  project "SumatraPDF"
    build_defines()
    dll_app_objdir()
    dll_linker_intermediates()
    kind "WindowedApp"
    language "C++"
    cppdialect "C++latest"
    mixed_dbg_rel_conf()
    perf_log_hooks()
    warnings_as_errors()
    entrypoint "WinMainCRTStartup"
    manifest("Off")
    defines { "LIBARCHIVE_STATIC" }
    includedirs { "src", "ext/mupdf/include" }
    includedirs { "ext/synctex", "ext/djvudec", "ext/chmdec", "ext/a-libarchive", "ext/a-zopfli", "ext/msdes" }
    includedirs { "ext/darkmodelib/include" }
    -- headers only: webp/jxl/heic/chm/DES symbols come from libsumatrapdf.dll (libsumatrapdf.def)
    includedirs { "ext/heicdec", "ext/a-libwebp", "ext/jxldec" }

    -- MSVC's dynamic asan runtime ignores __asan_default_options/suppressions(),
    -- so asan options can only come from the environment.
    -- windows_hook_legacy_allocators=0: the Windows print dialog (PrintDlgEx ->
    -- Windows.Graphics.Printing / prntvpt) LocalAllocs/LocalFrees and GlobalLocks
    -- in ways asan's legacy-allocator interceptors mishandle, causing false-
    -- positive crashes; disabling that hooking routes them to the real allocators.
    -- the suppressions path must be quoted: asan parses ':' as flag separator, so
    -- an unquoted "C:\..." drive letter breaks parsing
    debugenvs { 'ASAN_OPTIONS=windows_hook_legacy_allocators=0:suppressions="$(SolutionDir)..\\asan.supp"' }

    includedirs { "ext/darkmodelib/include" }
    defines { "_DARKMODELIB_NO_INI_CONFIG", "_DARKMODELIB_CUSTOM_MEM=0x002" }
    darkmodelib_files()

    synctex_files()
    gui_files()
    uia_files()
    engines_files()
    favor_speed_files { "src/shared/TextSearch.cpp", "src/shared/EngineMupdf.cpp" }
    sumatrapdf_files()

    setup_base_pch()

    webview_conf()

    debugdir(".")

    defines { "_CRT_SECURE_NO_WARNINGS" }
    defines { "DISABLE_DOCUMENT_RESTRICTIONS" }

    filter "configurations:ReleaseAnalyze"
    -- TODO: somehow /analyze- is default which creates warning about
    -- over-ride from cl.exe. Don't know how to disable the warning
    buildoptions { "/analyze" }
    disablewarnings { "28125", "28252", "28253" }
    filter {}

    -- for synctex
    disablewarnings { "4100", "4701", "4702", "4703", "4706", "4819", "6324" }
    -- 4244/4267 are only needed by the external synctex code; keep them fatal
    -- for our own sources so silent truncation doesn't slip through.
    filter { "files:**synctex_parser*.c" }
      disablewarnings { "4244", "4267" }
    filter {}
    uses_zlib()
    includedirs { "ext/synctex" }

    -- for uia
    disablewarnings { "4302", "4311", "4838" }

    disablewarnings { "4819" }

    resdefines { "EMBEDDED_PAK=.\\%{cfg.targetdir}\\embedded.lzsa" }

    files { "src/MuPDF_Exports.cpp" }

    -- MarkdownToc / Archive.cpp / ChmFile use cmark + libarchive + unrar +
    -- chmdec via libsumatrapdf.def exports (all live in libsumatrapdf.dll; do not link
    -- second copies into the EXE).
    includedirs { "ext/cmark-gfm/src", "ext/cmark-gfm/extensions", "ext/mupdf/scripts/cmark-gfm" }
    defines { "CMARK_GFM_STATIC_DEFINE" }

    links {
      "libsumatrapdf", "base", "a-zopfli"
    }
    links {
      "comctl32", "delayimp", "gdiplus", "msimg32", "shlwapi", "urlmon",
      "version", "d2d1.lib", "uiautomationcore.lib", "uxtheme", "wintrust", "crypt32"
    }
    links_base_win()
    -- this is to prevent dll hijacking
    linkoptions { "/DELAYLOAD:libsumatrapdf.dll" }
    linkoptions { "/DELAYLOAD:gdiplus.dll /DELAYLOAD:msimg32.dll /DELAYLOAD:shlwapi.dll" }
    linkoptions { "/DELAYLOAD:urlmon.dll" }
    linkoptions { "/DELAYLOAD:uiautomationcore.dll" }
    -- resolve static imports (uxtheme.dll etc.) from System32 only, so that
    -- a DLL planted next to the exe can't be side-loaded. doesn't affect
    -- delay-loaded libsumatrapdf.dll which LoadLibsumatrapdf() loads by full path
    linkoptions { "/DEPENDENTLOADFLAG:0x800" }
    dependson { "PdfFilter", "PdfPreview", "sumatrapdf-tool" }
    -- stage translations + markdown-it/pele + manual under out/<cfg>/embedded and
    -- pack them plus the installer payload into out/<cfg>/embedded.lzsa
    -- (IDR_EMBEDDED_PAK, path passed via the EMBEDDED_PAK resdefine above).
    -- Always re-packed: MakeLZSA reuses unchanged entries, and signed release
    -- builds sign the DLLs in place before this prebuild runs (with
    -- BuildProjectReferences=false).
    prebuildcommands {
      "call " .. rootDirWin .. "\\cmd\\pack-embedded-prebuild.cmd %{cfg.targetdir}\\embedded %{cfg.targetdir}\\embedded.lzsa %{cfg.targetdir}\\libsumatrapdf.dll:libsumatrapdf.dll %{cfg.targetdir}\\PdfFilter.dll:PdfFilter.dll %{cfg.targetdir}\\PdfPreview.dll:PdfPreview.dll %{cfg.targetdir}\\sumatrapdf-tool.exe:sumatrapdf-tool.exe",
    }
    -- /INFERASANLIBS pulls in the *dynamic* ASan runtime, so
    -- clang_rt.asan_dynamic-x86_64.dll must sit next to the exe or it
    -- won't launch. Nothing copies it automatically, so do it here.
    -- $(VCToolsInstallDir) avoids hardcoding the MSVC toolset version.
    -- libsumatrapdf.dll (also asan, delay-loaded from this exe's dir) is
    -- covered too since it shares this OutDir.
    filter "platforms:x64_asan"
      postbuildcommands {
        'copy /y "$(VCToolsInstallDir)bin\\Hostx64\\x64\\clang_rt.asan_dynamic-x86_64.dll" "$(OutDir)"'
      }
    filter {}

  -- Visual Studio solution folders (NestedProjects). Assigned after project
  -- declarations so we don't have to reorder the large project blocks above.
  do
    local function set_group(g, names)
      for _, n in ipairs(names) do
        project(n).group = g
      end
    end
    -- mupdf static lib + the libraries it links / depends on
    set_group("mupdf", {
      "mupdf", "tesseract", "leptonica", "zxing", "cmark-gfm", "a-libarchive", "a-zlib", "a-brotli", "libjpeg-turbo",
      "a-extract", "a-gumbo", "a-jbig2dec", "a-mujs", "a-openjpeg",
      "a-freetype", "a-harfbuzz", "a-lcms2",
    })
    -- libsumatrapdf.dll + extra codecs / archives linked only into it (and static EXE).
    -- Folder named "libsumatrapdf.dll" so it does not collide with project "libsumatrapdf".
    set_group("libsumatrapdf.dll", {
      "libsumatrapdf", "chmdec", "djvudec", "dav1d", "heicdec", "jxldec", "a-libwebp", "a-unrar",
    })
    set_group("tools", {
      "bench_image", "logview", "MakeLZSA", "plugin-test", "preview_test",
      "test_engines",
    })
  end
