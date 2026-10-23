// Exercises the deferred-fetch pipeline: the module finishes evaluating (and
// the engine is usable) before the table's read+parse runs, so the host's
// "Engine loaded" line must precede the parsed marker below — the ordering
// flips exactly when fetch stops resolving synchronously during load.
console.log("asyncfetch eval-done");

// text() must reject invalid UTF-8 even after an embedded NUL.
fetch("./invalid.bin")
  .then((response) => response.text())
  .then(() => console.log("asyncfetch nul-text no-throw"))
  .catch((error) => console.log(`asyncfetch nul-text ${error.constructor.name} msg=${error.message}`));

// bom.txt is a UTF-8 BOM and "ok": text() drops the BOM, arrayBuffer() keeps it.
fetch("./bom.txt")
  .then((response) => response.text())
  .then((text) => console.log(`asyncfetch bom-text length=${text.length}`))
  .catch((error) => console.log(`asyncfetch bom-text failed ${error.message}`));
fetch("./bom.txt")
  .then((response) => response.arrayBuffer())
  .then((buffer) => console.log(`asyncfetch bom-bytes length=${buffer.byteLength}`))
  .catch((error) => console.log(`asyncfetch bom-bytes failed ${error.message}`));

let table = null;
fetch("./table.json")
  .then((response) => response.json())
  .then((data) => {
    table = data;
    console.log(`asyncfetch parsed entries=${Object.keys(data).length}`);
  })
  .catch((error) => console.log(`asyncfetch failed ${error.message}`));

export default class {
  handleKey(event) {
    if (event.key === "a") {
      event.commit(table ? "loaded" : "basic");
      return true;
    }
    return false;
  }
}
