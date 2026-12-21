/* mochimcp - MCP-style (JSON-RPC 2.0) remote control for the MochiBerry engine.
 *
 * Transports: stdio (default) or any in-memory stream passed to createServer.
 * Framing: newline-delimited JSON and MCP Content-Length headers, auto-detected.
 * Jobs: eval/load run in an os.Worker when the engine provides one, otherwise
 * they are queued cooperatively through os.setTimeout. REPL evals always run in
 * the main context (a Worker has its own global and cannot share REPL state).
 */
import * as os from "mbjs:os";
import * as std from "mbjs:std";

export const VERSION = "0.1.0";
export const PROTOCOL_VERSION = "2024-11-05";

const PENDING = { __pending: true };

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

function now() {
  return Date.now();
}

function errorText(e) {
  if (e && e.stack) return String(e.stack);
  if (e && e.message) return String(e.name ? e.name + ": " + e.message : e.message);
  return String(e);
}

function rpcError(code, message, data) {
  const e = new Error(message);
  e.rpcCode = code;
  if (data !== undefined) e.rpcData = data;
  return e;
}

function stringifyValue(v) {
  try {
    if (typeof v === "undefined") return "undefined";
    if (typeof v === "function") return "[function " + (v.name || "anonymous") + "]";
    const s = JSON.stringify(v);
    return typeof s === "string" ? s : String(v);
  } catch (e) {
    return String(v);
  }
}

/* ------------------------------------------------------------------ */
/* utf-8 <-> bytes (no TextEncoder in every MochiBerry build)           */
/* ------------------------------------------------------------------ */

function utf8Encode(str) {
  const out = [];
  for (const ch of String(str)) {
    const c = ch.codePointAt(0);
    if (c < 0x80) out.push(c);
    else if (c < 0x800) out.push(0xc0 | (c >> 6), 0x80 | (c & 63));
    else if (c < 0x10000) out.push(0xe0 | (c >> 12), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
    else out.push(0xf0 | (c >> 18), 0x80 | ((c >> 12) & 63), 0x80 | ((c >> 6) & 63), 0x80 | (c & 63));
  }
  return new Uint8Array(out);
}

function utf8Decode(bytes) {
  let s = "";
  let i = 0;
  const len = bytes.length;
  while (i < len) {
    const b = bytes[i++];
    let c;
    if (b < 0x80) {
      c = b;
    } else if (b < 0xe0) {
      if (i + 1 > len) break;
      c = ((b & 31) << 6) | (bytes[i++] & 63);
    } else if (b < 0xf0) {
      if (i + 2 > len) break;
      c = ((b & 15) << 12) | ((bytes[i++] & 63) << 6) | (bytes[i++] & 63);
    } else {
      if (i + 3 > len) break;
      c = ((b & 7) << 18) | ((bytes[i++] & 63) << 12) | ((bytes[i++] & 63) << 6) | (bytes[i++] & 63);
    }
    s += String.fromCodePoint(c);
  }
  return s;
}

function byteLen(str) {
  return utf8Encode(str).length;
}

/* number of chars of str starting at start that cover exactly byteCount
 * utf-8 bytes, or -1 when the string is still too short. */
function takeCharsByBytes(str, start, byteCount) {
  let bytes = 0;
  let i = start;
  while (i < str.length && bytes < byteCount) {
    const c = str.codePointAt(i);
    bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    i += c > 0xffff ? 2 : 1;
  }
  return bytes >= byteCount ? i : -1;
}

/* ------------------------------------------------------------------ */
/* framing                                                             */
/* ------------------------------------------------------------------ */

export function mcpFrame(msg, opts = {}) {
  const json = typeof msg === "string" ? msg : JSON.stringify(msg);
  if (opts.header) return "Content-Length: " + byteLen(json) + "\r\n\r\n" + json;
  return json + "\n";
}

function parseBody(text) {
  try {
    return JSON.parse(text);
  } catch (e) {
    return { jsonrpc: "2.0", id: null, error: { code: -32700, message: "invalid JSON: " + (e && e.message || e) } };
  }
}

export function parseFrames(buffer) {
  const messages = [];
  let rest = String(buffer || "");
  let mode = null;
  for (;;) {
    rest = rest.replace(/^[\r\n]+/, "");
    if (!rest) break;
    if (/^Content-Length\s*:/i.test(rest)) {
      mode = mode || "header";
      const m = /^([\s\S]*?)\r?\n\r?\n/.exec(rest);
      if (!m) break;
      const lm = /Content-Length\s*:\s*(\d+)/i.exec(m[1]);
      const bodyStart = m[0].length;
      if (!lm) {
        messages.push({ jsonrpc: "2.0", id: null, error: { code: -32700, message: "missing Content-Length" } });
        rest = rest.slice(bodyStart);
        continue;
      }
      const end = takeCharsByBytes(rest, bodyStart, Number(lm[1]));
      if (end < 0) break;
      messages.push(parseBody(rest.slice(bodyStart, end)));
      rest = rest.slice(end);
    } else {
      mode = mode || "line";
      const nl = rest.indexOf("\n");
      if (nl < 0) break;
      const line = rest.slice(0, nl).trim();
      if (!line) {
        rest = rest.slice(nl + 1);
        continue;
      }
      try {
        messages.push(JSON.parse(line));
        rest = rest.slice(nl + 1);
      } catch (e) {
        /* possibly a split message: keep it and wait for more input */
        break;
      }
    }
  }
  return { messages, rest, mode };
}

/* ------------------------------------------------------------------ */
/* timers (os.setTimeout when the engine has it, global fallback)      */
/* ------------------------------------------------------------------ */

function setTimeoutHandle(fn, ms) {
  if (typeof os.setTimeout === "function") return os.setTimeout(fn, ms);
  if (typeof setTimeout === "function") return setTimeout(fn, ms);
  fn();
  return null;
}

function clearTimeoutHandle(h) {
  if (h === null || h === undefined) return;
  if (typeof os.clearTimeout === "function") os.clearTimeout(h);
  else if (typeof clearTimeout === "function") clearTimeout(h);
}

/* ------------------------------------------------------------------ */
/* code helpers                                                        */
/* ------------------------------------------------------------------ */

/* Expand ".load path" lines by inlining the file contents; when the argument
 * is not a file (a dotted module specifier) emit import() instead. */
function expandLoads(text, loadFile) {
  const lines = String(text).split("\n");
  const out = [];
  for (const line of lines) {
    const m = /^\s*\.load\s+(.+?)\s*$/.exec(line);
    if (!m) {
      out.push(line);
      continue;
    }
    const target = m[1];
    try {
      out.push(loadFile(target));
    } catch (e) {
      if (/^[./\\]/.test(target) || /[\\/]/.test(target) || /\.(js|mjs|cjs|json)$/.test(target)) throw e;
      out.push("import(" + JSON.stringify(target) + ")");
    }
  }
  return out.join("\n");
}

function readFile(path) {
  if (typeof std.loadFile !== "function") throw new Error("std.loadFile is not available");
  return std.loadFile(path);
}

const indirectEval = eval;

function globalEval(code) {
  return indirectEval(code);
}

/* Turn top-level declarations into assignments so the REPL scope object
 * keeps them across evals. Line-based heuristic: only column-0 lines. */
function transformDecls(code) {
  return String(code)
    .split("\n")
    .map((line) => {
      let m = /^(var|let|const)\s+([A-Za-z_$][\w$]*)\s*=\s*/.exec(line);
      if (m) return m[2] + " = " + line.slice(m[0].length);
      m = /^(var|let|const)\s+([A-Za-z_$][\w$]*)\s*;/.exec(line);
      if (m) return m[2] + " = undefined;";
      m = /^function\s+([A-Za-z_$][\w$]*)\s*\(/.exec(line);
      if (m) return m[1] + " = function " + line.slice("function ".length);
      return line;
    })
    .join("\n");
}

/* ------------------------------------------------------------------ */
/* server                                                              */
/* ------------------------------------------------------------------ */

const CREATE = {};

export function createServer(options = {}) {
  const out = options.out || stdioOut();
  const input = options.in || stdioIn();
  const workerFactory = resolveWorker(options);
  const maxWorkers = Math.max(0, options.maxWorkers === undefined ? (workerFactory ? 2 : 0) : options.maxWorkers);

  const repls = new Map();
  const jobs = new Map();
  let jobSeq = 0;
  let replSeq = 0;
  let runningWorkers = 0;
  let readBuf = "";
  let framingMode = null;
  let started = false;
  let stopped = false;
  let pumpScheduled = false;
  let workersDisabled = false;
  const pumpTimers = new Set();

  /* ---------------- transport ---------------- */

  function send(msg) {
    const header = framingMode === "header";
    let text;
    try {
      text = mcpFrame(msg, { header });
    } catch (e) {
      text = mcpFrame({ jsonrpc: "2.0", id: msg.id, error: { code: -32000, message: "unserializable result: " + String((e && e.message) || e) } }, { header });
    }
    out.write(text);
  }

  function sendResult(id, result) {
    send({ jsonrpc: "2.0", id, result });
  }

  function sendError(id, code, message, data) {
    const error = { code, message };
    if (data !== undefined) error.data = data;
    send({ jsonrpc: "2.0", id: id === undefined ? null : id, error });
  }

  function onChunk(chunk) {
    if (stopped) return;
    if (chunk === null || chunk === undefined) {
      readBuf = "";
      return;
    }
    readBuf += chunk;
    const parsed = parseFrames(readBuf);
    readBuf = parsed.rest;
    if (parsed.mode) framingMode = parsed.mode;
    for (const msg of parsed.messages) handle(msg);
  }

  /* ---------------- jobs ---------------- */

  function schedulePump(delay) {
    if (stopped || pumpScheduled) return;
    pumpScheduled = true;
    const h = setTimeoutHandle(() => {
      pumpScheduled = false;
      pumpTimers.delete(h);
      pump();
    }, delay || 0);
    if (h !== null) pumpTimers.add(h);
  }

  function pump() {
    if (stopped) return;
    const first = [...jobs.values()].find((j) => j.status === "pending" && j.executor === "main");
    if (first) runMainJob(first);
    for (const job of jobs.values()) {
      if (job.status !== "pending" || job.executor !== "worker") continue;
      if (runningWorkers >= maxWorkers) break;
      startWorkerJob(job);
    }
    if ([...jobs.values()].some((j) => j.status === "pending")) schedulePump();
  }

  function wireValue(v) {
    if (typeof v === "undefined") return null;
    if (typeof v === "function") return "[function " + (v.name || "anonymous") + "]";
    return v;
  }

  function jobResult(job) {
    const r = { jobId: job.id, status: job.status };
    if (job.status === "done") r.value = wireValue(job.value);
    if (job.status === "error") r.error = job.error;
    if (job.cancelRequested) r.cancelRequested = true;
    r.startedAt = job.startedAt;
    r.endedAt = job.endedAt;
    return r;
  }

  function finishJob(job, status, value, error) {
    if (job.status === "done" || job.status === "error" || job.status === "cancelled") return;
    job.status = status;
    job.value = value;
    job.error = error;
    job.endedAt = now();
    if (job.executor === "worker" && job.startedAt) runningWorkers = Math.max(0, runningWorkers - 1);
    const waiters = job.waiters.splice(0, job.waiters.length);
    for (const w of waiters) {
      clearTimeoutHandle(w.timer);
      w.respond(jobResult(job));
    }
    schedulePump();
  }

  function runMainJob(job) {
    job.status = "running";
    job.startedAt = now();
    try {
      let value;
      if (job.kind === "repl") {
        const repl = repls.get(job.replId);
        if (!repl) throw rpcError(-32602, "unknown repl: " + job.replId);
        value = repl.run(job.code);
      } else {
        value = globalEval(job.code);
      }
      finishJob(job, "done", value);
    } catch (e) {
      finishJob(job, "error", undefined, errorText(e));
    }
  }

  function startWorkerJob(job) {
    let worker;
    try {
      worker = workerFactory();
    } catch (e) {
      workersDisabled = true;
      job.executor = "main";
      schedulePump();
      return;
    }
    job.status = "running";
    job.startedAt = now();
    runningWorkers++;
    const watchdogMs = job.timeoutMs || options.jobTimeoutMs || 60000;
    const watchdog = setTimeoutHandle(() => {
      try { worker.onmessage = null; } catch (e) { /* ignore */ }
      finishJob(job, "error", undefined, "job timeout after " + watchdogMs + "ms");
    }, watchdogMs);
    worker.onmessage = (e) => {
      const m = (e && e.data) || {};
      if (m.type === "ready") return;
      if (m.id !== job.id) return;
      worker.onmessage = null;
      clearTimeoutHandle(watchdog);
      if (m.ok) finishJob(job, "done", m.value);
      else finishJob(job, "error", undefined, String(m.error));
    };
    worker.postMessage({ id: job.id, code: job.code });
  }

  function submit(spec) {
    if (spec.kind === "repl" && !repls.has(spec.replId)) throw rpcError(-32602, "unknown repl: " + spec.replId);
    if (typeof spec.code !== "string") throw rpcError(-32602, "code must be a string");
    const id = "job-" + ++jobSeq;
    const job = {
      id,
      kind: spec.kind,
      code: expandLoads(spec.code, readFile),
      replId: spec.replId,
      executor: spec.parallel !== false && workerFactory && !workersDisabled && maxWorkers > 0 && spec.kind !== "repl" ? "worker" : "main",
      status: "pending",
      waiters: [],
      createdAt: now(),
      timeoutMs: spec.timeoutMs,
    };
    jobs.set(id, job);
    schedulePump();
    return { jobId: id, status: job.status };
  }

  function cancelJob(jobId) {
    const job = jobs.get(jobId);
    if (!job) throw rpcError(-32602, "unknown job: " + jobId);
    if (job.status === "pending") {
      job.status = "cancelled";
      job.endedAt = now();
      const waiters = job.waiters.splice(0, job.waiters.length);
      for (const w of waiters) {
        clearTimeoutHandle(w.timer);
        w.respond(jobResult(job));
      }
      return jobResult(job);
    }
    if (job.status === "running") {
      /* os.Worker has no terminate() in this engine: flag it and let the
       * running job finish. */
      job.cancelRequested = true;
      return jobResult(job);
    }
    return jobResult(job);
  }

  /* ---------------- REPL ---------------- */

  const REPL_DENY = ["eval", "codeStr", "arguments", "scope"];

  function createRepl() {
    const id = "repl-" + ++replSeq;
    const scope = {};
    const proxy = new Proxy(scope, {
      has: (t, k) => REPL_DENY.indexOf(k) < 0,
      get: (t, k) => (k in t ? t[k] : globalThis[k]),
      set: (t, k, v) => {
        t[k] = v;
        return true;
      },
    });
    const runner = new Function("scope", "codeStr", "with (scope) { return eval(codeStr); }");
    const repl = {
      id,
      scope,
      run(code) {
        return runner(proxy, transformDecls(expandLoads(String(code), readFile)));
      },
      reset() {
        for (const k of Object.keys(scope)) delete scope[k];
      },
    };
    repls.set(id, repl);
    return repl;
  }

  /* ---------------- methods ---------------- */

  const toolMap = {
    eval: "eval",
    load: "load",
    repl_create: "repl/create",
    repl_eval: "repl/eval",
    repl_reset: "repl/reset",
    repl_list: "repl/list",
    globals_list: "globals/list",
    globals_set: "globals/set",
    jobs_list: "jobs/list",
    jobs_result: "jobs/result",
    jobs_cancel: "jobs/cancel",
  };

  function toolDefs() {
    const s = (desc, props) => ({ description: desc, inputSchema: { type: "object", properties: props, required: Object.keys(props).filter((k) => props[k].required).map((k) => k) } });
    const str = (desc) => ({ type: "string", description: desc, required: true });
    const optStr = (desc) => ({ type: "string", description: desc });
    return [
      { name: "eval", ...s("Evaluate JavaScript as a job; returns a jobId.", { code: str("source code"), parallel: { type: "boolean", description: "run in a Worker when available" } }) },
      { name: "load", ...s("Load a file or dotted module into the global scope as a job.", { path: str("file path or module specifier") }) },
      { name: "repl_create", ...s("Create a stateful REPL; returns replId.", {}) },
      { name: "repl_eval", ...s("Evaluate code in a REPL's persistent scope as a job.", { replId: str("repl id"), code: str("source code") }) },
      { name: "repl_reset", ...s("Clear a REPL's scope.", { replId: str("repl id") }) },
      { name: "repl_list", ...s("List REPLs.", {}) },
      { name: "globals_list", ...s("List global names (and REPL scope names).", {}) },
      { name: "globals_set", ...s("Set a global variable.", { name: str("global name"), value: { description: "value to set" } }) },
      { name: "jobs_list", ...s("List jobs and their status.", {}) },
      { name: "jobs_result", ...s("Get a job result; wait:true blocks (async) until done.", { jobId: str("job id"), wait: { type: "boolean", description: "wait for completion" } }) },
      { name: "jobs_cancel", ...s("Cancel a job (pending jobs cancel; running jobs only get a flag).", { jobId: str("job id") }) },
    ];
  }

  const handlers = {
    initialize(p) {
      return {
        protocolVersion: p.protocolVersion || PROTOCOL_VERSION,
        serverInfo: { name: "mochimcp", version: VERSION },
        capabilities: { tools: { listChanged: false }, logging: {} },
      };
    },

    ping() {
      return {};
    },

    "tools/list"() {
      return { tools: toolDefs() };
    },

    "tools/call"(p) {
      const method = toolMap[p.name];
      if (!method || !handlers[method]) throw rpcError(-32602, "unknown tool: " + p.name);
      const r = handlers[method](p.arguments || {}, () => {});
      if (r === PENDING) return r;
      return { content: [{ type: "text", text: stringifyValue(r) }], structuredContent: r };
    },

    eval(p) {
      return submit({ kind: "eval", code: p.code !== undefined ? p.code : p.expression, parallel: p.parallel, timeoutMs: p.timeoutMs });
    },

    load(p) {
      const path = p.path || p.file || p.module;
      if (!path) throw rpcError(-32602, "path required");
      return submit({ kind: "load", code: ".load " + path, parallel: p.parallel, timeoutMs: p.timeoutMs });
    },

    "repl/create"() {
      const repl = createRepl();
      return { replId: repl.id };
    },

    "repl/eval"(p) {
      if (!p.replId) throw rpcError(-32602, "replId required");
      return submit({ kind: "repl", replId: p.replId, code: p.code });
    },

    "repl/reset"(p) {
      const repl = repls.get(p.replId);
      if (!repl) throw rpcError(-32602, "unknown repl: " + p.replId);
      repl.reset();
      return { replId: repl.id, reset: true };
    },

    "repl/list"() {
      return { repls: [...repls.values()].map((r) => ({ replId: r.id, keys: Object.keys(r.scope) })) };
    },

    "globals/list"() {
      return {
        globals: Object.getOwnPropertyNames(globalThis),
        repls: [...repls.values()].map((r) => ({ replId: r.id, keys: Object.keys(r.scope) })),
      };
    },

    "globals/set"(p) {
      if (!p.name) throw rpcError(-32602, "name required");
      globalThis[p.name] = p.value;
      return { name: p.name, value: stringifyValue(p.value) };
    },

    "jobs/list"() {
      return {
        jobs: [...jobs.values()].map((j) => ({
          jobId: j.id,
          kind: j.kind,
          status: j.status,
          executor: j.executor,
          replId: j.replId,
          createdAt: j.createdAt,
          startedAt: j.startedAt,
          endedAt: j.endedAt,
          cancelRequested: !!j.cancelRequested,
          error: j.error,
        })),
      };
    },

    "jobs/result"(p, respond) {
      const job = jobs.get(p.jobId || p.id);
      if (!job) throw rpcError(-32602, "unknown job: " + (p.jobId || p.id));
      if (job.status !== "pending" && job.status !== "running") return jobResult(job);
      if (!p.wait) return jobResult(job);
      const waiter = { respond };
      if (p.timeoutMs) {
        waiter.timer = setTimeoutHandle(() => {
          const idx = job.waiters.indexOf(waiter);
          if (idx >= 0) job.waiters.splice(idx, 1);
          respond(jobResult(job));
        }, p.timeoutMs);
      }
      job.waiters.push(waiter);
      return PENDING;
    },

    "jobs/cancel"(p) {
      return cancelJob(p.jobId || p.id);
    },

    close() {
      stop();
      return { closed: true };
    },
  };

  function handle(msg) {
    if (!msg || typeof msg !== "object" || Array.isArray(msg)) {
      sendError(null, -32600, "invalid request");
      return;
    }
    const id = msg.id;
    const method = msg.method;
    const isNotification = id === undefined;
    if (typeof method !== "string") {
      if (!isNotification) sendError(id, -32600, "invalid request: missing method");
      return;
    }
    const h = handlers[method];
    if (!h) {
      if (!isNotification) sendError(id, -32601, "method not found: " + method);
      return;
    }
    const respond = (result) => sendResult(id, result);
    try {
      const r = h(msg.params || {}, respond);
      if (r !== PENDING && !isNotification) sendResult(id, r);
    } catch (e) {
      if (!isNotification) sendError(id, (e && e.rpcCode) || -32000, String((e && e.message) || e), e && e.rpcData);
    }
  }

  /* ---------------- lifecycle ---------------- */

  function start() {
    if (started || stopped) return;
    started = true;
    if (typeof input.setHandler === "function") {
      input.setHandler(onChunk);
    } else if (typeof input.read === "function") {
      const poll = () => {
        if (stopped) return;
        const chunk = input.read();
        if (chunk !== null && chunk !== undefined) onChunk(chunk);
        setTimeoutHandle(poll, 0);
      };
      setTimeoutHandle(poll, 0);
    } else {
      throw new Error("in stream needs setHandler(cb) or read()");
    }
  }

  function stop() {
    if (stopped) return;
    stopped = true;
    for (const h of pumpTimers) clearTimeoutHandle(h);
    pumpTimers.clear();
    if (typeof input.close === "function") input.close();
  }

  return {
    handle,
    start,
    stop,
    parallel: !!(workerFactory && maxWorkers > 0),
    maxWorkers,
    repls,
    jobs,
  };
}

/* ------------------------------------------------------------------ */
/* default stdio transport                                             */
/* ------------------------------------------------------------------ */

export function stdioOut() {
  return {
    write(text) {
      const bytes = utf8Encode(text);
      os.write(1, bytes.buffer, bytes.byteOffset, bytes.byteLength);
    },
  };
}

export function stdioIn() {
  return {
    setHandler(cb) {
      if (typeof os.setReadHandler !== "function") throw new Error("os.setReadHandler is not available in this engine build");
      os.setReadHandler(0, () => {
        const buf = new ArrayBuffer(65536);
        const n = os.read(0, buf, 0, 65536);
        if (n <= 0) {
          os.setReadHandler(0, null);
          cb(null);
          return;
        }
        cb(utf8Decode(new Uint8Array(buf, 0, n)));
      });
    },
    close() {
      if (typeof os.setReadHandler === "function") os.setReadHandler(0, null);
    },
  };
}

/* ------------------------------------------------------------------ */
/* worker bootstrap                                                   */
/* ------------------------------------------------------------------ */

function hereDir() {
  const url = typeof import.meta !== "undefined" && import.meta.url ? String(import.meta.url) : "";
  const path = url.replace(/^file:\/\//, "");
  const idx = Math.max(path.lastIndexOf("/"), path.lastIndexOf("\\"));
  return idx >= 0 ? path.slice(0, idx + 1) : "";
}

function resolveWorker(options) {
  if (options.worker === false) return null;
  if (typeof os.Worker !== "function") return null;
  const rel = options.workerScript || "./worker.js";
  try {
    readFile(hereDir() + "worker.js");
  } catch (e) {
    return null;
  }
  const Worker = os.Worker;
  return () => new Worker(rel);
}
