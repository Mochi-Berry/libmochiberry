/* mochimcp selftest - run from the repo root:
 *   E:/bcf/mochiberry/build_lead/mbjs.exe mochi_modules/mochimcp/selftest.js
 * Prints PASS/FAIL lines and exits 0 when everything passed. */
import * as os from "mbjs:os";
import * as std from "mbjs:std";
import { createServer, mcpFrame, parseFrames } from "./script/index.js";

let passed = 0;
let failed = 0;

function check(name, cond, detail) {
  if (cond) {
    passed++;
    print("PASS " + name);
  } else {
    failed++;
    print("FAIL " + name + (detail !== undefined ? " :: " + detail : ""));
  }
}

function sleep(ms) {
  return new Promise((resolve) => os.setTimeout(resolve, ms));
}

function memIn() {
  let handler = null;
  const queue = [];
  return {
    setHandler(cb) {
      handler = cb;
      while (queue.length) cb(queue.shift());
    },
    push(chunk) {
      if (handler) handler(chunk);
      else queue.push(chunk);
    },
    close() {
      handler = null;
    },
  };
}

function createClient(serverOpts = {}) {
  const input = memIn();
  let text = "";
  const pending = new Map();
  let nextId = 1;
  const out = {
    write(s) {
      text += s;
      for (;;) {
        const i = text.indexOf("\n");
        if (i < 0) break;
        const line = text.slice(0, i).trim();
        text = text.slice(i + 1);
        if (!line) continue;
        let msg;
        try {
          msg = JSON.parse(line);
        } catch (e) {
          continue;
        }
        const resolve = pending.get(msg.id);
        if (resolve) {
          pending.delete(msg.id);
          resolve(msg);
        }
      }
    },
  };
  const server = createServer({ ...serverOpts, in: input, out });
  server.start();
  return {
    server,
    send(method, params) {
      return new Promise((resolve) => {
        const id = nextId++;
        pending.set(id, resolve);
        input.push(JSON.stringify({ jsonrpc: "2.0", id, method, params }) + "\n");
      });
    },
    close() {
      server.stop();
    },
  };
}

function jobResult(client, jobId) {
  return client.send("jobs/result", { jobId, wait: true, timeoutMs: 30000 }).then((r) => (r && r.result) || r);
}

async function main() {
  /* ---------- framing helpers ---------- */
  {
    const f1 = mcpFrame({ jsonrpc: "2.0", id: 1, method: "ping" });
    const p1 = parseFrames(f1 + f1);
    check("framing: NDJSON parses two messages", p1.messages.length === 2 && p1.rest === "", JSON.stringify(p1));
    const f2 = mcpFrame({ jsonrpc: "2.0", id: 2, method: "ping" }, { header: true });
    const p2 = parseFrames(f2.slice(0, 10));
    check("framing: partial header waits for more", p2.messages.length === 0 && p2.rest.length > 0, JSON.stringify(p2));
    const p3 = parseFrames(f2 + f1);
    check("framing: header then line", p3.messages.length === 2 && p3.messages[0].id === 2 && p3.messages[1].id === 1, JSON.stringify(p3.messages));
    const p4 = parseFrames('{"jsonrpc":"2.0","id":3,"meth\n');
    check("framing: split line waits", p4.messages.length === 0 && p4.rest === '{"jsonrpc":"2.0","id":3,"meth\n', JSON.stringify(p4));
  }

  const client = createClient({ maxWorkers: 2 });

  /* ---------- handshake ---------- */
  const init = await client.send("initialize", { protocolVersion: "2024-11-05", clientInfo: { name: "selftest", version: "0" } });
  check("initialize: serverInfo", !!(init.result && init.result.serverInfo && init.result.serverInfo.name === "mochimcp"), JSON.stringify(init));
  check("initialize: tools capability", !!(init.result && init.result.capabilities && init.result.capabilities.tools));

  const ping = await client.send("ping");
  check("ping", ping.result && typeof ping.result === "object", JSON.stringify(ping));

  const tools = await client.send("tools/list");
  check("tools/list: eval tool", !!(tools.result && tools.result.tools && tools.result.tools.some((t) => t.name === "eval")), JSON.stringify(tools));

  const unknown = await client.send("nope/nothing");
  check("unknown method: -32601", !!(unknown.error && unknown.error.code === -32601), JSON.stringify(unknown));

  /* ---------- eval ---------- */
  const ev = await client.send("eval", { code: "1+1" });
  check("eval: returns jobId", !!(ev.result && typeof ev.result.jobId === "string"), JSON.stringify(ev));
  const evr = await jobResult(client, ev.result.jobId);
  check("eval: 1+1 == 2", evr.status === "done" && evr.value === 2, JSON.stringify(evr));

  const bad = await client.send("eval", { code: "throw new Error('boom')" });
  const badr = await jobResult(client, bad.result.jobId);
  check("eval: error reported", badr.status === "error" && /boom/.test(badr.error), JSON.stringify(badr));

  /* ---------- REPL ---------- */
  const rc = await client.send("repl/create");
  const replId = rc.result && rc.result.replId;
  check("repl/create", typeof replId === "string", JSON.stringify(rc));

  const r1 = await jobResult(client, (await client.send("repl/eval", { replId, code: "x = 10" })).result.jobId);
  check("repl: first eval", r1.status === "done" && r1.value === 10, JSON.stringify(r1));
  const r2 = await jobResult(client, (await client.send("repl/eval", { replId, code: "x + 5" })).result.jobId);
  check("repl: state persists across evals", r2.status === "done" && r2.value === 15, JSON.stringify(r2));
  await jobResult(client, (await client.send("repl/eval", { replId, code: "var v = 7;" })).result.jobId);
  const r4 = await jobResult(client, (await client.send("repl/eval", { replId, code: "v" })).result.jobId);
  check("repl: var declaration persists", r4.status === "done" && r4.value === 7, JSON.stringify(r4));

  /* ---------- .load ---------- */
  const base = (import.meta.url || "").replace(/^file:\/\//, "").replace(/[^/\\]*$/, "");
  const loadPath = base + ".selftest_load.js";
  std.writeFile(loadPath, "loadedValue = 41 + 1;\n");
  const rl = await jobResult(client, (await client.send("repl/eval", { replId, code: ".load " + loadPath })).result.jobId);
  const rl2 = await jobResult(client, (await client.send("repl/eval", { replId, code: "loadedValue" })).result.jobId);
  check(".load: file evaluated in repl scope", rl.status === "done" && rl2.status === "done" && rl2.value === 42, JSON.stringify([rl, rl2]));
  os.remove(loadPath);

  /* ---------- globals ---------- */
  await client.send("globals/set", { name: "mcpProbe", value: 7 });
  const gl = await client.send("globals/list");
  check("globals/list: sees mcpProbe", !!(gl.result && gl.result.globals && gl.result.globals.includes("mcpProbe")), JSON.stringify(gl.result && gl.result.globals));
  const ge = await jobResult(client, (await client.send("eval", { code: "mcpProbe + 1", parallel: false })).result.jobId);
  check("globals/set: visible to eval", ge.status === "done" && ge.value === 8, JSON.stringify(ge));

  /* ---------- parallel + cancel (needs os.Worker) ---------- */
  if (client.server.parallel) {
    const busyId = (await client.send("eval", { code: "const t0 = Date.now(); while (Date.now() - t0 < 500) {}; 'busy-done'" })).result.jobId;
    const quickId = (await client.send("eval", { code: "'quick-done'" })).result.jobId;
    const quick = await jobResult(client, quickId);
    const mid = await client.send("jobs/list");
    const busyMid = mid.result.jobs.find((j) => j.jobId === busyId);
    check("parallel: quick completes while busy still runs", quick.status === "done" && busyMid && busyMid.status === "running", JSON.stringify({ quick, busy: busyMid }));
    const busy = await jobResult(client, busyId);
    check("parallel: busy job completes", busy.status === "done" && busy.value === "busy-done", JSON.stringify(busy));

    const b1 = (await client.send("eval", { code: "const a0 = Date.now(); while (Date.now() - a0 < 400) {}; 'b1'" })).result.jobId;
    const b2 = (await client.send("eval", { code: "const a1 = Date.now(); while (Date.now() - a1 < 400) {}; 'b2'" })).result.jobId;
    const j3 = (await client.send("eval", { code: "'never'" })).result.jobId;
    const cancelled = await client.send("jobs/cancel", { jobId: j3 });
    check("cancel: queued job cancelled", cancelled.result && cancelled.result.status === "cancelled", JSON.stringify(cancelled));
    const j3r = await jobResult(client, j3);
    check("cancel: result reports cancelled", j3r.status === "cancelled", JSON.stringify(j3r));
    const b1r = await jobResult(client, b1);
    const b2r = await jobResult(client, b2);
    check("cancel: busy jobs still complete", b1r.status === "done" && b2r.status === "done", JSON.stringify([b1r.status, b2r.status]));
  } else {
    print("SKIP parallel/cancel checks (os.Worker unavailable)");
  }

  /* ---------- close ---------- */
  const closed = await client.send("close");
  check("close", !!(closed.result && closed.result.closed), JSON.stringify(closed));
  client.close();

  print("");
  print((failed ? "FAILED" : "OK") + " - " + passed + " passed, " + failed + " failed");
  std.exit(failed ? 1 : 0);
}

main().catch((e) => {
  print("FAIL selftest crashed :: " + ((e && e.stack) || e));
  std.exit(1);
});
