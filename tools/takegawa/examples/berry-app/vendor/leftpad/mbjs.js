/* left-pad — a tiny ESM package. */

export default {
  pad(s, n) {
    s = String(s);
    while (s.length < n) s += "!";
    return s;
  },
};
