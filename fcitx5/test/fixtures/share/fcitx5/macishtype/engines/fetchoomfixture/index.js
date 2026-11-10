// The ballast leaves too little of the heap for oversized.bin, which the test
// generates beside this file; it is never written, so its pages stay
// untouched. The last handler keeps it alive until the fetch settles.
const ballast = new ArrayBuffer(496 * 1024 * 1024);

fetch("./oversized.bin")
  .then((response) => response.arrayBuffer())
  .then((buffer) => console.log(`fetchoom resolved length=${buffer.byteLength}`))
  .catch((error) => console.log(`fetchoom rejected ${error.constructor.name} msg=${error.message}`))
  .finally(() => console.log(`fetchoom settled ballast=${ballast.byteLength}`));

export default class {
  handleKey() {
    return false;
  }
}
