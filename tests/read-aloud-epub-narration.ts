// Generate an EPUB with two SMIL files and one shared PCM audio track.
// Run: bun tests/read-aloud-epub-narration.ts [--no-build] [-exe <exe>]

import { dlopen, FFIType } from "bun:ffi";
import { writeFileSync } from "node:fs";
import { ControlClient, ControlCommand, withControlledSumatra } from "./control.ts";
import { IS_WIN } from "./host.ts";
import { EXE, makeZip, runStandalone, SLOW_BUILD_FACTOR, tmpPath, writeAppdata } from "./util.ts";
import { sleep } from "./winapi.ts";

function makeWave(): Buffer {
  const rate = 16000;
  const samples = 14 * rate;
  const wave = Buffer.alloc(44 + samples * 2);
  wave.write("RIFF", 0);
  wave.writeUInt32LE(wave.length - 8, 4);
  wave.write("WAVEfmt ", 8);
  wave.writeUInt32LE(16, 16);
  wave.writeUInt16LE(1, 20);
  wave.writeUInt16LE(1, 22);
  wave.writeUInt32LE(rate, 24);
  wave.writeUInt32LE(rate * 2, 28);
  wave.writeUInt16LE(2, 32);
  wave.writeUInt16LE(16, 34);
  wave.write("data", 36);
  wave.writeUInt32LE(samples * 2, 40);
  for (let i = 0; i < samples; i++) {
    wave.writeInt16LE(Math.round(400 * Math.sin((i * 440 * 2 * Math.PI) / rate)), 44 + i * 2);
  }
  return wave;
}

function makeNarratedEpub(): Buffer {
  const xml = (name: string, value: string) => ({ name, data: Buffer.from(value) });
  const chapter = (title: string) =>
    `<html xmlns="http://www.w3.org/1999/xhtml"><head><title>${title}</title></head>
      <body><p id="start" style="break-before:page">${title} is being read aloud.</p></body></html>`;
  const smil = (name: string, begin: string, end: string) =>
    `<smil xmlns="http://www.w3.org/ns/SMIL" version="3.0"><body><seq><seq>
      <par><text src="../text/${name}.xhtml#start"/><audio src="https://invalid.example/track.wav"/></par>
      <par><text src="../text/${name}.xhtml#st%61rt"/>
        <audio src="../audio/narration%20track.wav" clipBegin="${begin}" clipEnd="${end}"/>
      </par></seq></seq></body></smil>`;
  return makeZip([
    { ...xml("mimetype", "application/epub+zip"), store: true },
    xml(
      "META-INF/container.xml",
      `<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0">
        <rootfiles><rootfile full-path="Book/book.opf" media-type="application/oebps-package+xml"/></rootfiles>
      </container>`,
    ),
    xml(
      "Book/book.opf",
      `<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="id">
        <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
          <dc:identifier id="id">read-aloud-epub-narration</dc:identifier>
          <dc:title>Recorded narration test</dc:title><dc:language>en</dc:language>
        </metadata><manifest>
          <item id="second" href="text/second.xhtml" media-type="application/xhtml+xml" media-overlay="smil2"/>
          <item id="first" href="text/first.xhtml" media-type="application/xhtml+xml" media-overlay="smil1"/>
          <item id="smil2" href="overlays/second.smil" media-type="application/smil+xml"/>
          <item id="smil1" href="overlays/first.smil" media-type="application/smil+xml"/>
          <item id="track" href="audio/narration%20track.wav" media-type="audio/wav"/>
        </manifest><spine><itemref idref="first"/><itemref idref="second"/></spine>
      </package>`,
    ),
    xml("Book/text/first.xhtml", chapter("First chapter")),
    xml("Book/text/second.xhtml", chapter("Second chapter")),
    xml("Book/overlays/first.smil", smil("first", "2000ms", "00:05.000")),
    xml("Book/overlays/second.smil", smil("second", "00:00:08.000", "13s")),
    { name: "Book/audio/narration track.wav", data: makeWave(), store: true },
  ]);
}

async function barState(client: ControlClient): Promise<string> {
  const [, out] = await client.request(ControlCommand.TestReadAloudPlaybackBar, []);
  return String(out);
}

async function invoke(client: ControlClient, command: string) {
  const [code, out] = await client.request(ControlCommand.TestInvokeCommand, [command]);
  if (code !== 0 || !String(out).startsWith("OK")) {
    throw new Error(`${command} failed. ${out}`);
  }
}

async function waitForState(client: ControlClient, description: string, matches: (state: string) => boolean) {
  const deadline = Date.now() + 18000 * SLOW_BUILD_FACTOR;
  for (;;) {
    const state = await barState(client);
    if (matches(state)) {
      return state;
    }
    if (Date.now() > deadline) {
      throw new Error(`Expected ${description}. Last state:\n${state}`);
    }
    await sleep(60);
  }
}

function hasAudioOutput(): boolean {
  const winmm = dlopen("winmm.dll", { waveOutGetNumDevs: { args: [], returns: FFIType.u32 } });
  try {
    return winmm.symbols.waveOutGetNumDevs() > 0;
  } finally {
    winmm.close();
  }
}

function hasSpeechMap(state: string): boolean {
  return /narration=0/.test(state) && /map start=1:1 end=2:1/.test(state);
}

export async function testit(): Promise<void> {
  if (!IS_WIN) {
    return;
  }
  const epub = tmpPath("read-aloud-epub-narration.epub");
  const canPlay = hasAudioOutput();
  writeFileSync(epub, makeNarratedEpub());
  const appdata = writeAppdata(
    "read-aloud-epub-narration",
    ["UiLanguage = en", "RestoreSession = false", "ReadAloudUseEpubNarration = true"].join("\n"),
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await invoke(client, "CmdReadAloudFromTopPage");
      if (!canPlay) {
        // A disconnected session can have voices but no playback endpoint.
        // Check that the clips load before Media Foundation falls back to speech.
        await waitForState(client, "both narration clips to load", (state) => /narration=2 /.test(state));
        await waitForState(client, "speech fallback without an audio device", hasSpeechMap);
        console.log("No audio output device. Verified speech fallback, skipped playback timing.");
        return;
      }
      await waitForState(client, "the first clip to start near two seconds", (state) =>
        /narration=2 clip=0 positionMs=[23]\d{3} chapter=1 rects=[1-9]/.test(state),
      );
      await invoke(client, "CmdPauseReadAloud");
      const paused = await waitForState(
        client,
        "paused narration",
        (state) => /speaking=0/.test(state) && /resume=1/.test(state),
      );
      await sleep(350);
      const stillPaused = await barState(client);
      if (paused.match(/positionMs=\d+/)?.[0] !== stillPaused.match(/positionMs=\d+/)?.[0]) {
        throw new Error(`Narration advanced while paused:\n${stillPaused}`);
      }
      await invoke(client, "CmdContinueReadAloud");
      await waitForState(client, "the next chapter's clip to skip to eight seconds", (state) =>
        /narration=2 clip=1 positionMs=[89]\d{3} chapter=2 rects=[1-9]/.test(state),
      );
      await invoke(client, "CmdStopReadAloud");
      await waitForState(
        client,
        "the narration to stop",
        (state) => /speaking=0/.test(state) && /narration=0/.test(state) && /NOTREADY no-bar/.test(state),
      );
    },
    ["-appdata", appdata, "-view", "single page", epub],
  );

  const speechAppdata = writeAppdata(
    "read-aloud-epub-narration-disabled",
    ["UiLanguage = en", "RestoreSession = false", "ReadAloudUseEpubNarration = false"].join("\n"),
  );
  await withControlledSumatra(
    EXE,
    async (client) => {
      await client.waitForRenderIdle();
      await invoke(client, "CmdReadAloudFromTopPage");
      await waitForState(client, "text-to-speech when recorded narration is disabled", hasSpeechMap);
    },
    ["-appdata", speechAppdata, "-view", "single page", epub],
  );
}

if (import.meta.main) {
  await runStandalone(testit);
}
