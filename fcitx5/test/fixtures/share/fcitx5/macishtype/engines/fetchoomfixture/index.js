// The ballast leaves too little of the heap for oversized.bin, which the test
// generates beside this file; it is never written, so its pages stay
// untouched. Building either body must fail and unlock it: once the ballast
// is dropped, asking again succeeds.
let ballast = new ArrayBuffer(496 * 1024 * 1024);

function attempt(label, read) {
  return read().then(
    (body) => console.log(`fetchoom ${label} loaded length=${body.byteLength ?? body.length}`),
    (error) => console.log(`fetchoom ${label} rejected ${error.constructor.name} msg=${error.message}`));
}

Promise.all([fetch("./oversized.bin"), fetch("./oversized.bin")])
  .then(async ([forBytes, forText]) => {
    await attempt("bytes", () => forBytes.arrayBuffer());
    await attempt("text", () => forText.text());
    ballast = null;
    await attempt("bytes", () => forBytes.arrayBuffer());
    await attempt("text", () => forText.text());
  })
  .catch((error) => console.log(`fetchoom failed ${error.constructor.name} msg=${error.message}`));

export default class {
  handleKey() {
    return false;
  }
}
