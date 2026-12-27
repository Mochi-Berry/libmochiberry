async function boom() { throw new Error("meledak"); }
boom();
console.log("sync");
