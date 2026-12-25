// A dropped connection while downloading translations failed a release build:
// reads from apptranslator are tried again, but not when the request is wrong.
import { strict as assert } from "node:assert";
import { createServer } from "node:http";
import type { AddressInfo } from "node:net";
import { fetchTextWithRetry } from "../cmd/helper/apptranslator.ts";
import { runStandalone } from "./util.ts";

const kDelaysMs = [1, 1, 1];
const kMaxTries = kDelaysMs.length + 1;

export async function testit(): Promise<void> {
  // what the server does for each request in turn; the last one repeats
  let replies: (number | "drop" | "cut")[] = [];
  let nRequests = 0;
  const server = createServer((req, res) => {
    const reply = replies[Math.min(nRequests++, replies.length - 1)]!;
    if (reply === "drop") {
      req.socket.destroy();
    } else if (reply === "cut") {
      res.writeHead(200, { "Content-Length": "100" });
      res.write("part", () => req.socket.destroy());
    } else {
      res.writeHead(reply, { Connection: "close" }).end(`body ${reply}`);
    }
  });
  await new Promise<void>((resolve) => server.listen(0, "127.0.0.1", resolve));
  const uri = `http://127.0.0.1:${(server.address() as AddressInfo).port}/?secret=hidden`;
  const get = (...r: typeof replies) => {
    replies = r;
    nRequests = 0;
    return fetchTextWithRetry(uri, "test", kDelaysMs);
  };
  try {
    assert.equal(await get("drop", "cut", 503, 200), "body 200");
    assert.equal(nRequests, 4);

    await assert.rejects(get(403), /^Error: test HTTP 403: body 403$/);
    assert.equal(nRequests, 1, "a refused request isn't repeated");

    await assert.rejects(get("drop"), (e: Error) => !Bun.inspect(e).includes("hidden"));
    assert.equal(nRequests, kMaxTries);
  } finally {
    server.closeAllConnections();
    server.close();
  }
}

if (import.meta.main) await runStandalone(testit);
