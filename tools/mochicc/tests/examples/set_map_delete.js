const s = new Set([1, 2, 3]); console.log(s.delete(2), s.has(2), s.size);
console.log(s.delete(99)); s.add(4); console.log([...s].join(","));
const m = new Map([["a", 1], ["b", 2]]);
console.log(m.delete("a"), m.size, m.get("b"), m.has("a"));
m.set("c", 3); m.set("b", 22); console.log(m.get("b"), m.size);
for (const e of m) console.log(e[0], e[1]);
s.clear(); console.log(s.size); m.clear(); console.log(m.size);
