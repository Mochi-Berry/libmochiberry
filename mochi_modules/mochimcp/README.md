# mochimcp

MCP-style (JSON-RPC 2.0) remote control for the MochiBerry engine (`mbjs`).
Pure JavaScript: eval code, drive a stateful REPL, `.load` files, list/modify
globals, and run long jobs in parallel without blocking the read loop.

Transport: stdio by default, or any in-memory stream. Framing: newline-delimited
JSON or MCP `Content-Length` headers, auto-detected per connection.

## Files

| file | purpose |
| --- | --- |
| `manifest.json` | module manifest (layer, name, version, entry point, exports) |
| `script/index.js` | server core: framing, JSON-RPC dispatch, job queue, worker pool, REPL state |
| `script/worker.js` | os.Worker bootstrap: evaluates one job, posts the result back |
| `selftest.js` | dependency-free end-to-end test |

## Run the selftest

From the repo root:

```
E:/bcf/mochiberry/build_lead/mbjs.exe mochi_modules/mochimcp/selftest.js
```

It prints one `PASS`/`FAIL` line per check and exits 0 when everything passed.

## Use it

```js
import { createServer } from "./script/index.js";

const server = createServer({ maxWorkers: 2 }); // stdio transport
server.start();
```

`createServer({ in, out, maxWorkers, worker, workerScript, jobTimeoutMs })`
returns `{ handle, start, stop, parallel, maxWorkers, repls, jobs }`.
`in` needs `setHandler(cb)` or `read()`; `out` needs `write(text)`.

## JSON-RPC methods

Requests are `{"jsonrpc":"2.0","id":1,"method":"eval","params":{...}}`; the
response is `{"jsonrpc":"2.0","id":1,"result":...}`.

```
{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2024-11-05"}}
{"jsonrpc":"2.0","id":2,"method":"ping"}
{"jsonrpc":"2.0","id":3,"method":"tools/list"}
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"eval","arguments":{"code":"1+1"}}}

{"jsonrpc":"2.0","id":5,"method":"eval","params":{"code":"1+1"}}
{"jsonrpc":"2.0","id":6,"method":"load","params":{"path":"some_file.js"}}

{"jsonrpc":"2.0","id":7,"method":"repl/create"}
{"jsonrpc":"2.0","id":8,"method":"repl/eval","params":{"replId":"repl-1","code":"x = 10"}}
{"jsonrpc":"2.0","id":9,"method":"repl/eval","params":{"replId":"repl-1","code":".load file.js"}}
{"jsonrpc":"2.0","id":10,"method":"repl/reset","params":{"replId":"repl-1"}}
{"jsonrpc":"2.0","id":11,"method":"repl/list"}

{"jsonrpc":"2.0","id":12,"method":"globals/list"}
{"jsonrpc":"2.0","id":13,"method":"globals/set","params":{"name":"answer","value":42}}

{"jsonrpc":"2.0","id":14,"method":"jobs/list"}
{"jsonrpc":"2.0","id":15,"method":"jobs/result","params":{"jobId":"job-1","wait":true}}
{"jsonrpc":"2.0","id":16,"method":"jobs/cancel","params":{"jobId":"job-2"}}

{"jsonrpc":"2.0","id":17,"method":"close"}
```

`eval`, `load` and `repl/eval` are jobs: they answer with `{jobId}` at once, and
`jobs/result` (optionally `wait:true`) returns `{jobId, status, value|error}`.
`status` is `pending`, `running`, `done`, `error` or `cancelled`.

## Limitations

- stdio transport only; no TLS/network socket yet (`std.net` transport later).
- MCP resources/prompts are not implemented; tools + initialize/ping only.
- `os.Worker` has no `terminate()` in this engine, so a *running* job cannot be
  killed: `jobs/cancel` cancels queued jobs and flags running ones. A worker is
  spawned per job; job timeouts (`jobTimeoutMs`, default 60 s) free the slot.
- REPL evals run in the main context (a Worker has its own global and cannot
  share REPL state); the queue yields between jobs via `os.setTimeout`.
- REPL persistence is a heuristic: top-level `var`/`let`/`const name = ...` and
  `function name(...)` lines are rewritten into assignments on the scope object.
  Destructuring, multi-declarator lines and declarations nested in blocks stay
  local to one eval.
- If the engine build lacks `os.Worker`, everything runs cooperatively in the
  main loop and the parallel checks in selftest print `SKIP`.
- Non-ASCII payloads work, but byte accounting relies on the module's own
  UTF-8 encoder (no `TextEncoder` in this engine).
