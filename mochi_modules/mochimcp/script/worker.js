/* mochimcp worker bootstrap: evaluates one job and reports back. */
import * as os from "mbjs:os";

const parent = os.Worker.parent;

function safeValue(v) {
  try {
    if (typeof structuredClone === "function") {
      structuredClone(v);
      return v;
    }
  } catch (e) {
    /* not cloneable, fall through */
  }
  try {
    if (typeof v === "function") return "[function " + (v.name || "anonymous") + "]";
    return JSON.parse(JSON.stringify(v));
  } catch (e2) {
    return String(v);
  }
}

parent.onmessage = (e) => {
  const m = (e && e.data) || {};
  let reply;
  try {
    const geval = eval;
    reply = { type: "result", id: m.id, ok: true, value: safeValue(geval(String(m.code))) };
  } catch (err) {
    const text = String((err && err.message) || err) + "\n" + String((err && err.stack) || "");
    reply = { type: "result", id: m.id, ok: false, error: text.trim() };
  }
  parent.postMessage(reply);
  parent.onmessage = null;
};

parent.postMessage({ type: "ready" });
